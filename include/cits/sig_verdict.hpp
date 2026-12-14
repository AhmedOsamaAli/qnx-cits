#pragma once

#include <cstdint>

namespace cits::v2x {

enum class SigVerdict : std::uint8_t {
    NotChecked = 0,    // frame carried no TS 103 097 security header
    Verified,
    Malformed,         // not a canonical, signed, SHA-256/P-256 IEEE 1609.2 v3 message
    UnsupportedAid,    // signed for an ITS-AID other than CAM (36) or DENM (37)
    UnknownSigner,     // digest-only signer whose certificate has not been seen yet
    UntrustedIssuer,   // signer certificate is not an AT issued by the trusted AA
    BadChain,          // the AA signature over the AT does not verify (forged certificate)
    CertNotValidNow,   // AT, AA or root outside its validity period
    AidNotPermitted,   // AT has no application permission for the message ITS-AID
    BadSignature,      // message signature does not verify (payload or header tampered)
    Stale,             // generation time older than the freshness window
    FromFuture,        // generation time ahead of the local clock beyond the skew tolerance
    Replay,            // this signer + generation time was already accepted
    AidPortMismatch,   // signed as CAM but sent to the DENM port, or the reverse
    NoTrustConfigured, // secured frame received but no trust anchors are loaded
};

inline constexpr std::uint8_t kSigVerdictCount = 15;

[[nodiscard]] const char* to_string(SigVerdict v) noexcept;

} // namespace cits::v2x
