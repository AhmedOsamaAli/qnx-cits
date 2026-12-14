#pragma once

#include <vanetza/asn1/asn1c_wrapper.hpp>
#include <vanetza/common/byte_buffer.hpp>
#include <vanetza/security/backend.hpp>
#include <vanetza/security/v3/certificate.hpp>

namespace cits::v2x::detail {

inline vanetza::ByteBuffer sha256(vanetza::security::Backend& backend, const vanetza::ByteBuffer& data) {
    return backend.calculate_hash(vanetza::security::HashAlgorithm::SHA256, data);
}

// IEEE 1609.2 clause 5.3.1.2.2: Hash(Hash(to-be-signed) || Hash(signer input)). The signer
// input is the issuer's COER certificate, or the empty string for a self-signed root.
inline vanetza::ByteBuffer chained_digest(vanetza::security::Backend& backend,
                                          const vanetza::ByteBuffer& tbs,
                                          const vanetza::ByteBuffer& signer_hash) {
    vanetza::ByteBuffer cat = sha256(backend, tbs);
    cat.insert(cat.end(), signer_hash.begin(), signer_hash.end());
    return sha256(backend, cat);
}

inline vanetza::ByteBuffer tbs_encoding(const vanetza::security::v3::Certificate& cert) {
    return vanetza::asn1::encode_oer(asn_DEF_Vanetza_Security_ToBeSignedCertificate, &cert->toBeSigned);
}

} // namespace cits::v2x::detail
