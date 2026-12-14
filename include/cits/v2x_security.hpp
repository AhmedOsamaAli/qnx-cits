#pragma once

// ETSI TS 103 097 (IEEE 1609.2 v3) signing and verification for QNX-CITS, built on Vanetza's
// OpenSSL crypto backend and ASN.1 types. Vanetza's stock StraightVerifyService does not check
// certificate-chain signatures, generation-time freshness or replays, and its "known station"
// set grows without bound; this module closes those gaps with fixed-size state.

#include "cits/sig_verdict.hpp"

#include <vanetza/common/byte_buffer.hpp>
#include <vanetza/common/its_aid.hpp>
#include <vanetza/security/backend.hpp>
#include <vanetza/security/v3/certificate.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace cits::v2x {

// Microseconds since 2004-01-01T00:00:00Z (the ITS epoch), from the system clock.
[[nodiscard]] std::int64_t its_now_us() noexcept;

struct VerifierConfig {
    std::int64_t max_age_us{10'000'000};   // older than 10 s is stale
    std::int64_t max_future_us{2'000'000}; // tolerate 2 s of clock skew between stations
};

struct VerifyResult {
    SigVerdict verdict{SigVerdict::Malformed};
    vanetza::ItsAid its_aid{0};
    vanetza::ByteBuffer plaintext; // GeoNetworking Common header onwards, only when Verified
};

// Not thread-safe; one instance per receiving process.
class V2xVerifier {
public:
    static constexpr std::size_t kSignerCapacity = 64;   // verified AT certificates kept
    static constexpr std::size_t kReplayCapacity = 2048; // accepted (signer, time) pairs kept

    // Loads root.cert and aa.cert from trust_dir, checks the root self-signature and the root
    // signature over the AA. Returns nullptr with a reason in `error` on any failure.
    [[nodiscard]] static std::unique_ptr<V2xVerifier> load(const std::string& trust_dir,
                                                           std::string& error,
                                                           VerifierConfig cfg = {});
    [[nodiscard]] static std::unique_ptr<V2xVerifier> from_certs(
        const vanetza::security::v3::Certificate& root,
        const vanetza::security::v3::Certificate& aa,
        std::string& error,
        VerifierConfig cfg = {});

    ~V2xVerifier();
    V2xVerifier(const V2xVerifier&) = delete;
    V2xVerifier& operator=(const V2xVerifier&) = delete;

    // `secured` is the bytes after the GeoNetworking Basic header. Never throws.
    [[nodiscard]] VerifyResult verify(std::span<const std::uint8_t> secured,
                                      std::int64_t now_its_us) noexcept;

private:
    struct Impl;
    explicit V2xVerifier(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

// ---- Test PKI and signing (host senders, tests and the QNX benchmark) ----

struct Issued {
    vanetza::security::v3::Certificate cert;
    vanetza::security::ecdsa256::KeyPair keys;
};

struct Validity {
    std::uint32_t start_its_s; // seconds since the ITS epoch
    std::uint16_t hours;
};

[[nodiscard]] Issued issue_root(vanetza::security::Backend& backend, const std::string& name,
                                Validity validity);
[[nodiscard]] Issued issue_aa(vanetza::security::Backend& backend, const Issued& root,
                              const std::string& name, Validity validity);
// `issuer_cert` names the issuer; `issuer_key` signs. Passing a key that does not belong to
// `issuer_cert` produces a forged AT for negative tests.
[[nodiscard]] Issued issue_at(vanetza::security::Backend& backend,
                              const vanetza::security::v3::Certificate& issuer_cert,
                              const vanetza::security::ecdsa256::PrivateKey& issuer_key,
                              Validity validity,
                              const std::vector<vanetza::ItsAid>& aids);

void save_private_key(const std::string& path, const vanetza::security::ecdsa256::PrivateKey& key);
[[nodiscard]] vanetza::security::ecdsa256::PrivateKey load_private_key(const std::string& path);

// Signs GeoNetworking payloads (Common header onwards) as TS 103 097 SignedData. With
// SignerId::Auto, CAMs carry the full AT once per second and its digest otherwise, and DENMs
// always carry the full AT. Not thread-safe.
class V2xSigner {
public:
    enum class SignerId : std::uint8_t { Auto, Certificate, Digest };

    V2xSigner(vanetza::security::v3::Certificate at, const vanetza::security::ecdsa256::PrivateKey& key);
    // Loads <stem>.cert and <stem>.key from a PKI directory written by cits-pki.
    [[nodiscard]] static std::unique_ptr<V2xSigner> load(const std::string& dir,
                                                         const std::string& stem,
                                                         std::string& error);

    // Signs with the current time, kept strictly increasing for this signer.
    [[nodiscard]] vanetza::ByteBuffer sign(const vanetza::ByteBuffer& gn_payload, vanetza::ItsAid aid);
    // Signs with exactly `gen_its_us` (tests and attack probes use past or future times).
    [[nodiscard]] vanetza::ByteBuffer sign_at(const vanetza::ByteBuffer& gn_payload,
                                              vanetza::ItsAid aid,
                                              std::int64_t gen_its_us,
                                              SignerId id = SignerId::Auto);

private:
    std::unique_ptr<vanetza::security::Backend> m_backend;
    vanetza::security::v3::Certificate m_at;
    vanetza::security::HashedId8 m_digest{};
    vanetza::ByteBuffer m_at_hash;
    vanetza::security::PrivateKey m_key;
    std::int64_t m_last_gen_us{0};
    std::int64_t m_last_full_cert_us{0};
    bool m_sent_full_cert{false};
};

inline constexpr std::size_t kEthGnBasicBytes = 18; // 14 B Ethernet II + 4 B GeoNet Basic header

// Re-frames `signed_data` behind the Ethernet and Basic header of `unsigned_frame`, with the
// Basic header's next-header nibble set to Secured (EN 302 636-4-1 clause 9.6.2).
[[nodiscard]] vanetza::ByteBuffer secured_frame(const vanetza::ByteBuffer& unsigned_frame,
                                                const vanetza::ByteBuffer& signed_data);
// Signs everything after the Basic header of an unsigned frame with the current time.
[[nodiscard]] vanetza::ByteBuffer sign_frame(V2xSigner& signer,
                                             const vanetza::ByteBuffer& unsigned_frame,
                                             vanetza::ItsAid aid);

} // namespace cits::v2x
