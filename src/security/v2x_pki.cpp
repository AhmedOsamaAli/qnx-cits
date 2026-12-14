#include "cits/v2x_security.hpp"
#include "v2x_internal.hpp"

#include <vanetza/security/ecc_point.hpp>
#include <vanetza/security/v3/asn1_conversions.hpp>
#include <vanetza/security/v3/persistence.hpp>
#include <vanetza/security/v3/secured_message.hpp>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace cits::v2x {

namespace {

namespace sec = vanetza::security;
namespace v3 = vanetza::security::v3;
using detail::chained_digest;
using detail::sha256;
using detail::tbs_encoding;
using vanetza::ByteBuffer;

constexpr std::int64_t kFullCertIntervalUs = 1'000'000;

sec::PrivateKey generic_key(const sec::ecdsa256::PrivateKey& key) {
    return sec::PrivateKey{sec::KeyType::NistP256, ByteBuffer(key.key.begin(), key.key.end())};
}

void set_common(v3::Certificate& cert, Validity validity) {
    static constexpr char kCracaId[3] = {0, 0, 0};
    cert->version = 3;
    OCTET_STRING_fromBuf(&cert->toBeSigned.cracaId, kCracaId, sizeof(kCracaId));
    cert->toBeSigned.crlSeries = 0;
    cert->toBeSigned.validityPeriod.start = validity.start_its_s;
    cert->toBeSigned.validityPeriod.duration.present = Vanetza_Security_Duration_PR_hours;
    cert->toBeSigned.validityPeriod.duration.choice.hours = validity.hours;
}

void set_name(v3::Certificate& cert, const std::string& name) {
    cert->toBeSigned.id.present = Vanetza_Security_CertificateId_PR_name;
    OCTET_STRING_fromBuf(&cert->toBeSigned.id.choice.name, name.data(), static_cast<int>(name.size()));
}

void set_issuer(v3::Certificate& cert, const v3::Certificate& issuer) {
    const auto digest = issuer.calculate_digest();
    if (!digest) {
        throw std::runtime_error("issuer certificate has no digest");
    }
    cert->issuer.present = Vanetza_Security_IssuerIdentifier_PR_sha256AndDigest;
    OCTET_STRING_fromBuf(&cert->issuer.choice.sha256AndDigest,
                         reinterpret_cast<const char*>(digest->data()), static_cast<int>(digest->size()));
}

// Compressed key keeps the certificate canonical for IEEE 1609.2 hashing.
void set_verification_key(v3::Certificate& cert, const sec::ecdsa256::PublicKey& key) {
    auto& indicator = cert->toBeSigned.verifyKeyIndicator;
    indicator.present = Vanetza_Security_VerificationKeyIndicator_PR_verificationKey;
    indicator.choice.verificationKey.present = Vanetza_Security_PublicVerificationKey_PR_ecdsaNistP256;
    indicator.choice.verificationKey.choice.ecdsaNistP256 = v3::to_asn1(sec::compress_public_key(key));
}

void add_cam_denm_issue_permission(v3::Certificate& cert) {
    auto* group = vanetza::asn1::allocate<v3::asn1::PsidGroupPermissions>();
    group->subjectPermissions.present = Vanetza_Security_SubjectPermissions_PR_explicit;
    v3::add_psid_group_permission(group, vanetza::aid::CA, {0x01, 0xff, 0xfc}, {0xff, 0x00, 0x03});
    v3::add_psid_group_permission(group, vanetza::aid::DEN, {0x01, 0xff, 0xff, 0xff}, {0xff, 0x00, 0x00, 0x00});
    cert.add_cert_issue_permission(group);
}

// r is stored x-only so the certificate stays canonical.
void sign_certificate(sec::Backend& backend, v3::Certificate& cert,
                      const sec::ecdsa256::PrivateKey& key, const ByteBuffer& issuer_hash) {
    const sec::Signature sig =
        backend.sign_digest(generic_key(key), chained_digest(backend, tbs_encoding(cert), issuer_hash));
    cert.set_signature(sec::EcdsaSignature{sec::X_Coordinate_Only{sig.r}, sig.s});
}

} // namespace

Issued issue_root(sec::Backend& backend, const std::string& name, Validity validity) {
    Issued out{v3::Certificate{}, backend.generate_key_pair()};
    out.cert->issuer.present = Vanetza_Security_IssuerIdentifier_PR_self;
    set_name(out.cert, name);
    set_common(out.cert, validity);
    add_cam_denm_issue_permission(out.cert);
    set_verification_key(out.cert, out.keys.public_key);
    sign_certificate(backend, out.cert, out.keys.private_key, sha256(backend, ByteBuffer{}));
    return out;
}

Issued issue_aa(sec::Backend& backend, const Issued& root, const std::string& name, Validity validity) {
    Issued out{v3::Certificate{}, backend.generate_key_pair()};
    set_issuer(out.cert, root.cert);
    set_name(out.cert, name);
    set_common(out.cert, validity);
    add_cam_denm_issue_permission(out.cert);
    set_verification_key(out.cert, out.keys.public_key);
    sign_certificate(backend, out.cert, root.keys.private_key, sha256(backend, root.cert.encode()));
    return out;
}

Issued issue_at(sec::Backend& backend, const v3::Certificate& issuer_cert,
                const sec::ecdsa256::PrivateKey& issuer_key, Validity validity,
                const std::vector<vanetza::ItsAid>& aids) {
    Issued out{v3::Certificate{}, backend.generate_key_pair()};
    set_issuer(out.cert, issuer_cert);
    out.cert->toBeSigned.id.present = Vanetza_Security_CertificateId_PR_none;
    set_common(out.cert, validity);
    for (const vanetza::ItsAid aid : aids) {
        if (aid == vanetza::aid::CA) {
            out.cert.add_app_permission(aid, ByteBuffer{0x01, 0xff, 0xfc});
        } else if (aid == vanetza::aid::DEN) {
            out.cert.add_app_permission(aid, ByteBuffer{0x01, 0xff, 0xff, 0xff});
        } else {
            out.cert.add_app_permission(aid, ByteBuffer{});
        }
    }
    set_verification_key(out.cert, out.keys.public_key);
    sign_certificate(backend, out.cert, issuer_key, sha256(backend, issuer_cert.encode()));
    return out;
}

void save_private_key(const std::string& path, const sec::ecdsa256::PrivateKey& key) {
    const int fd = ::open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0) {
        throw std::runtime_error("cannot create " + path + ": " + std::strerror(errno));
    }
    const ssize_t n = ::write(fd, key.key.data(), key.key.size());
    const bool closed = ::close(fd) == 0;
    if (n != static_cast<ssize_t>(key.key.size()) || !closed) {
        throw std::runtime_error("cannot write " + path);
    }
}

sec::ecdsa256::PrivateKey load_private_key(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    sec::ecdsa256::PrivateKey key{};
    if (!in.read(reinterpret_cast<char*>(key.key.data()), static_cast<std::streamsize>(key.key.size())) ||
        in.peek() != std::ifstream::traits_type::eof()) {
        throw std::runtime_error(path + " is not a 32-byte P-256 private key");
    }
    return key;
}

V2xSigner::V2xSigner(v3::Certificate at, const sec::ecdsa256::PrivateKey& key)
    : m_backend(sec::create_backend("OpenSSL")), m_at(std::move(at)), m_key(generic_key(key)) {
    if (!m_backend) {
        throw std::runtime_error("OpenSSL crypto backend unavailable");
    }
    const auto digest = m_at.calculate_digest();
    if (!digest) {
        throw std::runtime_error("signing certificate has no digest");
    }
    m_digest = *digest;
    m_at_hash = sha256(*m_backend, m_at.encode());
}

std::unique_ptr<V2xSigner> V2xSigner::load(const std::string& dir, const std::string& stem, std::string& error) {
    try {
        return std::make_unique<V2xSigner>(v3::load_certificate_from_file(dir + "/" + stem + ".cert"),
                                           load_private_key(dir + "/" + stem + ".key"));
    } catch (const std::exception& e) {
        error = std::string("cannot load signer ") + dir + "/" + stem + ": " + e.what();
    }
    return nullptr;
}

ByteBuffer V2xSigner::sign(const ByteBuffer& gn_payload, vanetza::ItsAid aid) {
    const std::int64_t gen = std::max(its_now_us(), m_last_gen_us + 1);
    m_last_gen_us = gen;
    return sign_at(gn_payload, aid, gen);
}

ByteBuffer V2xSigner::sign_at(const ByteBuffer& gn_payload, vanetza::ItsAid aid,
                              std::int64_t gen_its_us, SignerId id) {
    v3::SecuredMessage msg = v3::SecuredMessage::with_signed_data();
    msg.set_hash_id(sec::HashAlgorithm::SHA256);
    msg.set_its_aid(aid);
    msg.set_generation_time(static_cast<v3::SecuredMessage::Time64>(gen_its_us));
    msg.set_payload(gn_payload);

    bool full = id == SignerId::Certificate;
    if (id == SignerId::Auto) {
        full = aid != vanetza::aid::CA || !m_sent_full_cert ||
               gen_its_us - m_last_full_cert_us >= kFullCertIntervalUs || gen_its_us < m_last_full_cert_us;
    }
    if (full) {
        msg.set_signer_identifier(m_at);
        if (id == SignerId::Auto) {
            m_sent_full_cert = true;
            m_last_full_cert_us = gen_its_us;
        }
    } else {
        msg.set_signer_identifier(m_digest);
    }
    msg.set_signature(m_backend->sign_digest(m_key, chained_digest(*m_backend, msg.signing_payload(), m_at_hash)));
    return msg.encode();
}

ByteBuffer secured_frame(const ByteBuffer& unsigned_frame, const ByteBuffer& signed_data) {
    if (unsigned_frame.size() <= kEthGnBasicBytes) {
        throw std::invalid_argument("frame has no GeoNetworking payload to sign");
    }
    constexpr std::uint8_t kNextHeaderSecured = 2;
    // Sized once and copied into: GCC 12 misreports vector::insert here (-Wstringop-overflow).
    ByteBuffer out(kEthGnBasicBytes + signed_data.size());
    std::copy_n(unsigned_frame.begin(), kEthGnBasicBytes, out.begin());
    std::copy(signed_data.begin(), signed_data.end(), out.begin() + kEthGnBasicBytes);
    out[14] = static_cast<std::uint8_t>((out[14] & 0xF0U) | kNextHeaderSecured);
    return out;
}

ByteBuffer sign_frame(V2xSigner& signer, const ByteBuffer& unsigned_frame, vanetza::ItsAid aid) {
    if (unsigned_frame.size() <= kEthGnBasicBytes) {
        throw std::invalid_argument("frame has no GeoNetworking payload to sign");
    }
    const ByteBuffer gn(unsigned_frame.begin() + kEthGnBasicBytes, unsigned_frame.end());
    return secured_frame(unsigned_frame, signer.sign(gn, aid));
}

} // namespace cits::v2x
