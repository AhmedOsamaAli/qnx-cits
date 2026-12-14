#include "cits/v2x_security.hpp"
#include "v2x_internal.hpp"

#include <vanetza/security/v3/persistence.hpp>
#include <vanetza/security/v3/secured_message.hpp>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <limits>
#include <utility>

namespace cits::v2x {

namespace {

namespace sec = vanetza::security;
namespace v3 = vanetza::security::v3;
using detail::chained_digest;
using detail::sha256;
using detail::tbs_encoding;
using vanetza::ByteBuffer;

constexpr std::int64_t kUsPerSecond = 1'000'000;
constexpr std::int64_t kItsEpochUnixUs = 1'072'915'200LL * kUsPerSecond;
// Larger than any GeoNetworking frame the parser accepts (2 KiB receive buffer).
constexpr std::size_t kMaxSecuredBytes = 2048;

struct Window {
    std::int64_t start_us{0};
    std::int64_t end_us{0};
    [[nodiscard]] bool contains(std::int64_t t) const noexcept { return t >= start_us && t < end_us; }
};

Window validity_of(const v3::CertificateView& view) {
    const auto v = view.get_start_and_end_validity();
    return {static_cast<std::int64_t>(v.start_validity) * kUsPerSecond,
            static_cast<std::int64_t>(v.end_validity) * kUsPerSecond};
}

struct EvpCtxFree {
    void operator()(EVP_PKEY_CTX* ctx) const noexcept { EVP_PKEY_CTX_free(ctx); }
};
struct EvpKeyFree {
    void operator()(EVP_PKEY* key) const noexcept { EVP_PKEY_free(key); }
};
using VerifyCtx = std::unique_ptr<EVP_PKEY_CTX, EvpCtxFree>;

// Vanetza's OpenSSL backend rebuilds and re-validates the EC key on every verify (curve setup,
// point decompression, EC_KEY_check_key). Here each key is validated once and kept ready.
VerifyCtx make_verify_ctx(const sec::PublicKey& key) {
    if (key.type != sec::KeyType::NistP256 || key.x.size() != 32U) {
        return nullptr;
    }
    std::array<unsigned char, 65> point{};
    std::size_t len = 33U;
    switch (key.compression) {
        case sec::KeyCompression::Y0:
            point[0] = 0x02U;
            break;
        case sec::KeyCompression::Y1:
            point[0] = 0x03U;
            break;
        case sec::KeyCompression::NoCompression:
            if (key.y.size() != 32U) {
                return nullptr;
            }
            point[0] = 0x04U;
            std::copy(key.y.begin(), key.y.end(), point.begin() + 33);
            len = 65U;
            break;
    }
    std::copy(key.x.begin(), key.x.end(), point.begin() + 1);

    char group[] = "prime256v1";
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, group, 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, point.data(), len),
        OSSL_PARAM_construct_end(),
    };
    const VerifyCtx from(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr));
    EVP_PKEY* raw = nullptr;
    if (!from || EVP_PKEY_fromdata_init(from.get()) <= 0 ||
        EVP_PKEY_fromdata(from.get(), &raw, EVP_PKEY_PUBLIC_KEY, params) <= 0) {
        return nullptr;
    }
    const std::unique_ptr<EVP_PKEY, EvpKeyFree> pkey(raw);
    VerifyCtx ctx(EVP_PKEY_CTX_new(pkey.get(), nullptr));
    if (!ctx || EVP_PKEY_public_check(ctx.get()) != 1 || EVP_PKEY_verify_init(ctx.get()) <= 0) {
        return nullptr;
    }
    return ctx;
}

bool ecdsa_verify(EVP_PKEY_CTX* ctx, const ByteBuffer& digest, const sec::Signature& sig) {
    if (ctx == nullptr || sig.type != sec::KeyType::NistP256 || sig.r.size() != 32U || sig.s.size() != 32U) {
        return false;
    }
    ECDSA_SIG* es = ECDSA_SIG_new();
    BIGNUM* r = BN_bin2bn(sig.r.data(), 32, nullptr);
    BIGNUM* s = BN_bin2bn(sig.s.data(), 32, nullptr);
    if (es == nullptr || r == nullptr || s == nullptr || ECDSA_SIG_set0(es, r, s) != 1) {
        BN_free(r);
        BN_free(s);
        ECDSA_SIG_free(es);
        return false;
    }
    unsigned char* der = nullptr;
    const int der_len = i2d_ECDSA_SIG(es, &der);
    ECDSA_SIG_free(es);
    if (der_len <= 0) {
        return false;
    }
    const int rc = EVP_PKEY_verify(ctx, der, static_cast<std::size_t>(der_len), digest.data(), digest.size());
    OPENSSL_free(der);
    return rc == 1;
}

// Verifies `cert` was signed by `issuer`; `issuer_hash` is Hash(COER(issuer cert)), or
// Hash("") for a self-signed root.
bool cert_signed_by(sec::Backend& backend, const v3::Certificate& cert,
                    EVP_PKEY_CTX* issuer, const ByteBuffer& issuer_hash) {
    const auto sig = v3::get_signature(*cert.content());
    return sig && ecdsa_verify(issuer, chained_digest(backend, tbs_encoding(cert), issuer_hash), *sig);
}

struct SignerEntry {
    sec::HashedId8 digest{};
    VerifyCtx verify;
    ByteBuffer cert_hash; // Hash(COER(AT)) for message digests
    Window validity;
    bool allows_cam{false};
    bool allows_denm{false};
};

struct ReplayEntry {
    sec::HashedId8 digest{};
    std::int64_t gen_us{std::numeric_limits<std::int64_t>::min()};
};

} // namespace

const char* to_string(SigVerdict v) noexcept {
    switch (v) {
        case SigVerdict::NotChecked: return "not_checked";
        case SigVerdict::Verified: return "verified";
        case SigVerdict::Malformed: return "malformed";
        case SigVerdict::UnsupportedAid: return "unsupported_aid";
        case SigVerdict::UnknownSigner: return "unknown_signer";
        case SigVerdict::UntrustedIssuer: return "untrusted_issuer";
        case SigVerdict::BadChain: return "bad_chain";
        case SigVerdict::CertNotValidNow: return "cert_not_valid_now";
        case SigVerdict::AidNotPermitted: return "aid_not_permitted";
        case SigVerdict::BadSignature: return "bad_signature";
        case SigVerdict::Stale: return "stale";
        case SigVerdict::FromFuture: return "from_future";
        case SigVerdict::Replay: return "replay";
        case SigVerdict::AidPortMismatch: return "aid_port_mismatch";
        case SigVerdict::NoTrustConfigured: return "no_trust_configured";
    }
    return "unknown";
}

std::int64_t its_now_us() noexcept {
    using namespace std::chrono;
    const auto unix_us = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    return static_cast<std::int64_t>(unix_us) - kItsEpochUnixUs;
}

struct V2xVerifier::Impl {
    VerifierConfig cfg;
    std::unique_ptr<sec::Backend> backend;
    Window root_validity;
    Window aa_validity;
    sec::HashedId8 aa_digest{};
    VerifyCtx aa_verify;
    ByteBuffer aa_hash;
    bool aa_issues_cam{false};
    bool aa_issues_denm{false};

    std::vector<SignerEntry> signers; // up to kSignerCapacity, replaced round-robin
    std::size_t signer_cursor{0};

    std::array<ReplayEntry, kReplayCapacity> replay{};
    std::size_t replay_cursor{0};
    // Highest generation time ever evicted from `replay`. Anything at or below it may be a
    // replay we no longer remember, so it is rejected: the window shrinks, it never leaks.
    std::int64_t replay_low_water_us{std::numeric_limits<std::int64_t>::min()};

    const SignerEntry* find(const sec::HashedId8& digest) const {
        for (const auto& s : signers) {
            if (s.digest == digest) {
                return &s;
            }
        }
        return nullptr;
    }

    // Verifies an AT carried in a message against the trusted AA and caches it on success.
    const SignerEntry* learn(const v3::asn1::Certificate& asn, SigVerdict& verdict) {
        const v3::CertificateView view(&asn);
        if (!view.is_canonical() || view.get_verification_key_type() != sec::KeyType::NistP256) {
            verdict = SigVerdict::Malformed;
            return nullptr;
        }
        const auto digest = view.calculate_digest();
        if (!digest) {
            verdict = SigVerdict::Malformed;
            return nullptr;
        }
        if (const SignerEntry* known = find(*digest)) {
            return known;
        }
        const auto issuer = view.issuer_digest();
        if (!view.is_at_certificate() || !issuer || *issuer != aa_digest) {
            verdict = SigVerdict::UntrustedIssuer;
            return nullptr;
        }
        const v3::Certificate cert(asn);
        // Vanetza's DefaultCertificateValidator only matches issuer digests; without this check
        // a forged AT naming the real AA would be accepted.
        if (!cert_signed_by(*backend, cert, aa_verify.get(), aa_hash)) {
            verdict = SigVerdict::BadChain;
            return nullptr;
        }
        const auto key = v3::get_public_key(asn);
        SignerEntry entry;
        entry.verify = key ? make_verify_ctx(*key) : nullptr;
        if (!entry.verify) {
            verdict = SigVerdict::Malformed; // the AA signed a key that is not a valid P-256 point
            return nullptr;
        }
        entry.digest = *digest;
        entry.cert_hash = sha256(*backend, cert.encode());
        entry.validity = validity_of(view);
        entry.allows_cam = aa_issues_cam && view.valid_for_application(vanetza::aid::CA);
        entry.allows_denm = aa_issues_denm && view.valid_for_application(vanetza::aid::DEN);
        if (signers.size() < kSignerCapacity) {
            signers.push_back(std::move(entry));
            return &signers.back();
        }
        SignerEntry& slot = signers[signer_cursor];
        signer_cursor = (signer_cursor + 1U) % kSignerCapacity;
        slot = std::move(entry);
        return &slot;
    }

    bool seen(const sec::HashedId8& digest, std::int64_t gen_us) const {
        if (gen_us <= replay_low_water_us) {
            return true;
        }
        return std::any_of(replay.begin(), replay.end(), [&](const ReplayEntry& e) {
            return e.gen_us == gen_us && e.digest == digest;
        });
    }

    void remember(const sec::HashedId8& digest, std::int64_t gen_us) {
        ReplayEntry& slot = replay[replay_cursor];
        replay_low_water_us = std::max(replay_low_water_us, slot.gen_us);
        slot = {digest, gen_us};
        replay_cursor = (replay_cursor + 1U) % kReplayCapacity;
    }

    VerifyResult verify(std::span<const std::uint8_t> bytes, std::int64_t now_us) {
        VerifyResult r;
        // IEEE 1609.2 data always starts with protocolVersion 3.
        if (bytes.empty() || bytes.size() > kMaxSecuredBytes || bytes[0] != 3U) {
            return r;
        }
        const ByteBuffer raw(bytes.begin(), bytes.end());
        v3::SecuredMessage msg;
        // Re-encoding must reproduce the input exactly: rejects trailing bytes and any
        // non-canonical OER encoding (Vanetza's decode alone accepts both).
        if (!msg.decode(raw) || msg.encode() != raw) {
            return r;
        }
        if (!msg.is_signed() || msg.protocol_version() != 3U ||
            msg.hash_id() != sec::HashAlgorithm::SHA256) {
            return r;
        }
        r.its_aid = msg.its_aid();
        if (r.its_aid != vanetza::aid::CA && r.its_aid != vanetza::aid::DEN) {
            r.verdict = SigVerdict::UnsupportedAid;
            return r;
        }
        const auto gen = msg.generation_time();
        const auto sig = msg.signature();
        if (!gen || *gen > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
            !sig || sig->type != sec::KeyType::NistP256) {
            return r;
        }
        const auto gen_us = static_cast<std::int64_t>(*gen);
        if (gen_us > now_us + cfg.max_future_us) {
            r.verdict = SigVerdict::FromFuture;
            return r;
        }
        if (gen_us < now_us - cfg.max_age_us) {
            r.verdict = SigVerdict::Stale;
            return r;
        }

        const auto signer_id = msg.signer_identifier();
        const SignerEntry* signer = nullptr;
        if (const auto* included = v3::get_certificate(signer_id)) {
            SigVerdict why = SigVerdict::Malformed;
            signer = learn(*included, why);
            if (signer == nullptr) {
                r.verdict = why;
                return r;
            }
        } else {
            const auto digest = v3::get_certificate_id(signer_id);
            if (!digest) {
                return r; // self-signed or not exactly one certificate
            }
            signer = find(*digest);
            if (signer == nullptr) {
                r.verdict = SigVerdict::UnknownSigner;
                return r;
            }
        }

        if (!signer->validity.contains(now_us) || !aa_validity.contains(now_us) ||
            !root_validity.contains(now_us)) {
            r.verdict = SigVerdict::CertNotValidNow;
            return r;
        }
        if ((r.its_aid == vanetza::aid::CA && !signer->allows_cam) ||
            (r.its_aid == vanetza::aid::DEN && !signer->allows_denm)) {
            r.verdict = SigVerdict::AidNotPermitted;
            return r;
        }
        if (!ecdsa_verify(signer->verify.get(),
                          chained_digest(*backend, msg.signing_payload(), signer->cert_hash), *sig)) {
            r.verdict = SigVerdict::BadSignature;
            return r;
        }
        // Keyed on signer and generation time, not bytes: re-encoded or (r, n-s) malleated
        // copies of an accepted message are still replays.
        if (seen(signer->digest, gen_us)) {
            r.verdict = SigVerdict::Replay;
            return r;
        }
        remember(signer->digest, gen_us);
        r.plaintext = v3::get_payload(msg->content->choice.signedData);
        r.verdict = SigVerdict::Verified;
        return r;
    }
};

V2xVerifier::V2xVerifier(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
V2xVerifier::~V2xVerifier() = default;

std::unique_ptr<V2xVerifier> V2xVerifier::from_certs(const v3::Certificate& root,
                                                     const v3::Certificate& aa,
                                                     std::string& error,
                                                     VerifierConfig cfg) {
    try {
        auto impl = std::make_unique<Impl>();
        impl->cfg = cfg;
        impl->backend = sec::create_backend("OpenSSL");
        if (!impl->backend) {
            error = "OpenSSL crypto backend unavailable";
            return nullptr;
        }
        sec::Backend& backend = *impl->backend;

        if (!root.issuer_is_self() || !root.is_ca_certificate() || !root.is_canonical()) {
            error = "root.cert is not a canonical self-signed CA certificate";
            return nullptr;
        }
        const auto root_key = v3::get_public_key(*root.content());
        const VerifyCtx root_verify = root_key ? make_verify_ctx(*root_key) : nullptr;
        if (!root_verify || !cert_signed_by(backend, root, root_verify.get(), sha256(backend, ByteBuffer{}))) {
            error = "root.cert self-signature does not verify";
            return nullptr;
        }
        const auto root_digest = root.calculate_digest();
        const auto aa_issuer = aa.issuer_digest();
        if (!aa.is_ca_certificate() || !aa.is_canonical() || !root_digest || !aa_issuer ||
            *aa_issuer != *root_digest) {
            error = "aa.cert is not a canonical CA certificate issued by root.cert";
            return nullptr;
        }
        if (!cert_signed_by(backend, aa, root_verify.get(), sha256(backend, root.encode()))) {
            error = "aa.cert is not signed by root.cert";
            return nullptr;
        }
        const auto aa_key = v3::get_public_key(*aa.content());
        const auto aa_digest = aa.calculate_digest();
        impl->aa_verify = aa_key ? make_verify_ctx(*aa_key) : nullptr;
        if (!impl->aa_verify || !aa_digest) {
            error = "aa.cert has no usable P-256 verification key";
            return nullptr;
        }
        impl->root_validity = validity_of(root);
        impl->aa_validity = validity_of(aa);
        impl->aa_digest = *aa_digest;
        impl->aa_hash = sha256(backend, aa.encode());
        impl->aa_issues_cam = aa.is_allowed_to_issue(vanetza::aid::CA);
        impl->aa_issues_denm = aa.is_allowed_to_issue(vanetza::aid::DEN);
        impl->signers.reserve(kSignerCapacity);
        return std::unique_ptr<V2xVerifier>(new V2xVerifier(std::move(impl)));
    } catch (const std::exception& e) {
        error = e.what();
    } catch (...) {
        error = "unexpected error while loading trust anchors";
    }
    return nullptr;
}

std::unique_ptr<V2xVerifier> V2xVerifier::load(const std::string& trust_dir,
                                               std::string& error,
                                               VerifierConfig cfg) {
    try {
        const v3::Certificate root = v3::load_certificate_from_file(trust_dir + "/root.cert");
        const v3::Certificate aa = v3::load_certificate_from_file(trust_dir + "/aa.cert");
        return from_certs(root, aa, error, cfg);
    } catch (const std::exception& e) {
        error = std::string("cannot read trust anchors in ") + trust_dir + ": " + e.what();
    } catch (...) {
        error = "cannot read trust anchors in " + trust_dir;
    }
    return nullptr;
}

VerifyResult V2xVerifier::verify(std::span<const std::uint8_t> secured, std::int64_t now_its_us) noexcept {
    try {
        return m_impl->verify(secured, now_its_us);
    } catch (...) {
        VerifyResult r;
        r.verdict = SigVerdict::Malformed;
        return r;
    }
}

} // namespace cits::v2x
