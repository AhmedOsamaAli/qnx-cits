#include "cits/v2x_security.hpp"
#include "cits/vanetza_decoder.hpp"

#include <catch2/catch_test_macros.hpp>

#include "etsi_test_frames.hpp"

#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/security/v3/certificate_validator.hpp>
#include <vanetza/security/v3/issuer_memory_lookup.hpp>
#include <vanetza/security/v3/secured_message.hpp>
#include <vanetza/security/v3/trust_store.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace cits;
using namespace cits::parser;
using namespace cits::test;
using namespace cits::v2x;
namespace sec = vanetza::security;
using vanetza::ByteBuffer;
using SignerId = V2xSigner::SignerId;

constexpr std::int64_t kSecond = 1'000'000;

struct TestPki {
    std::unique_ptr<sec::Backend> backend{sec::create_backend("OpenSSL")};
    std::uint32_t now_s{static_cast<std::uint32_t>(its_now_us() / kSecond)};
    Validity ca{now_s - 3600U, 24U * 365U};
    Validity ticket{now_s - 3600U, 24U * 7U};
    std::vector<vanetza::ItsAid> cam_denm{vanetza::aid::CA, vanetza::aid::DEN};

    Issued root{issue_root(*backend, "Test Root", ca)};
    Issued aa{issue_aa(*backend, root, "Test AA", ca)};
    Issued at{issue_at(*backend, aa.cert, aa.keys.private_key, ticket, cam_denm)};
    Issued rogue_root{issue_root(*backend, "Rogue Root", ca)};
    Issued rogue_aa{issue_aa(*backend, rogue_root, "Rogue AA", ca)};
    Issued rogue_at{issue_at(*backend, rogue_aa.cert, rogue_aa.keys.private_key, ticket, cam_denm)};
    // Names the trusted AA as issuer but is signed with the rogue AA key.
    Issued forged_at{issue_at(*backend, aa.cert, rogue_aa.keys.private_key, ticket, cam_denm)};
    Issued expired_at{issue_at(*backend, aa.cert, aa.keys.private_key, {now_s - 48U * 3600U, 24U}, cam_denm)};
    Issued cam_only_at{issue_at(*backend, aa.cert, aa.keys.private_key, ticket, {vanetza::aid::CA})};
};

const TestPki& pki() {
    static const TestPki instance;
    return instance;
}

std::unique_ptr<V2xVerifier> make_verifier() {
    std::string error;
    auto v = V2xVerifier::from_certs(pki().root.cert, pki().aa.cert, error);
    INFO(error);
    REQUIRE(v);
    return v;
}

V2xSigner signer_for(const Issued& issued) {
    return V2xSigner(issued.cert, issued.keys.private_key);
}

ByteBuffer cam_frame() {
    return build_cam(481377540, 115761240, 500, 0, -65);
}

ByteBuffer denm_frame() {
    return build_denm(481376940, 115761240, 99U, 1U);
}

ByteBuffer sign(V2xSigner& signer, const ByteBuffer& plain, vanetza::ItsAid aid,
                std::int64_t gen_us, SignerId id = SignerId::Auto) {
    const ByteBuffer gn(plain.begin() + kEthGnBasicBytes, plain.end());
    return secured_frame(plain, signer.sign_at(gn, aid, gen_us, id));
}

DecodeResult decode(const ByteBuffer& frame, V2xVerifier* verifier, bool require_signed = false) {
    return decode_udp_frame(as_byte_span(frame), 1U, 1U, 1'000U, false, SecurityPolicy{verifier, require_signed});
}

// P-256 group order n; (r, n - s) is a second valid signature for the same message.
ByteBuffer negate_s(const ByteBuffer& s) {
    static constexpr std::uint8_t kOrder[32] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xBC, 0xE6, 0xFA, 0xAD, 0xA7, 0x17, 0x9E, 0x84, 0xF3, 0xB9, 0xCA, 0xC2, 0xFC, 0x63, 0x25, 0x51};
    ByteBuffer out(32);
    int borrow = 0;
    for (int i = 31; i >= 0; --i) {
        int d = static_cast<int>(kOrder[i]) - static_cast<int>(s[static_cast<std::size_t>(i)]) - borrow;
        borrow = d < 0 ? 1 : 0;
        out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(d + (borrow << 8));
    }
    return out;
}

} // namespace

TEST_CASE("Signed CAM and DENM from the trusted chain decode as ParserClaimedValid", "[v2x][sig]") {
    auto verifier = make_verifier();
    auto signer = signer_for(pki().at);
    const std::int64_t now = its_now_us();

    const auto cam = decode(sign(signer, cam_frame(), vanetza::aid::CA, now), verifier.get());
    REQUIRE(cam.outcome == DecodeOutcome::DecodedCam);
    REQUIRE(cam.sig == SigVerdict::Verified);
    REQUIRE(cam.envelope.sig_status == static_cast<std::uint8_t>(ipc::SigStatus::ParserClaimedValid));
    const auto plain = decode(cam_frame(), verifier.get());
    REQUIRE(plain.envelope.sig_status == static_cast<std::uint8_t>(ipc::SigStatus::UnsignedTestProfile));
    REQUIRE(cam.envelope.station_id == plain.envelope.station_id);
    REQUIRE(cam.envelope.latitude_1e7 == plain.envelope.latitude_1e7);
    REQUIRE(cam.envelope.speed_cmps == plain.envelope.speed_cmps);

    const auto denm = decode(sign(signer, denm_frame(), vanetza::aid::DEN, now + 1), verifier.get());
    REQUIRE(denm.outcome == DecodeOutcome::DecodedDenm);
    REQUIRE(denm.sig == SigVerdict::Verified);
    REQUIRE(denm.envelope.denm_cause_code == 99U);
}

TEST_CASE("Unsigned frames are a test profile that --require-signed turns off", "[v2x][sig]") {
    auto verifier = make_verifier();
    auto signer = signer_for(pki().at);

    REQUIRE(decode(cam_frame(), verifier.get()).outcome == DecodeOutcome::DecodedCam);
    REQUIRE(decode(cam_frame(), verifier.get(), true).outcome == DecodeOutcome::DroppedUnsigned);
    REQUIRE(decode(denm_frame(), nullptr, true).outcome == DecodeOutcome::DroppedUnsigned);

    const auto no_trust = decode(sign(signer, cam_frame(), vanetza::aid::CA, its_now_us()), nullptr);
    REQUIRE(no_trust.outcome == DecodeOutcome::DroppedSignature);
    REQUIRE(no_trust.sig == SigVerdict::NoTrustConfigured);
}

TEST_CASE("Forged, untrusted, expired and under-permitted certificates are rejected", "[v2x][sig][adversarial]") {
    auto verifier = make_verifier();
    const std::int64_t now = its_now_us();

    SECTION("Forged AT naming the real AA but signed by another key") {
        auto forger = signer_for(pki().forged_at);
        const auto r = decode(sign(forger, cam_frame(), vanetza::aid::CA, now), verifier.get());
        REQUIRE(r.outcome == DecodeOutcome::DroppedSignature);
        REQUIRE(r.sig == SigVerdict::BadChain);
    }
    SECTION("Complete chain under an untrusted root") {
        auto rogue = signer_for(pki().rogue_at);
        REQUIRE(decode(sign(rogue, cam_frame(), vanetza::aid::CA, now), verifier.get()).sig ==
                SigVerdict::UntrustedIssuer);
    }
    SECTION("Expired AT") {
        auto expired = signer_for(pki().expired_at);
        REQUIRE(decode(sign(expired, cam_frame(), vanetza::aid::CA, now), verifier.get()).sig ==
                SigVerdict::CertNotValidNow);
    }
    SECTION("AT without DENM permission") {
        auto cam_only = signer_for(pki().cam_only_at);
        REQUIRE(decode(sign(cam_only, denm_frame(), vanetza::aid::DEN, now), verifier.get()).sig ==
                SigVerdict::AidNotPermitted);
        REQUIRE(decode(sign(cam_only, cam_frame(), vanetza::aid::CA, now + 1), verifier.get()).sig ==
                SigVerdict::Verified);
    }
    SECTION("CAM payload signed under the DENM ITS-AID") {
        auto signer = signer_for(pki().at);
        const auto r = decode(sign(signer, cam_frame(), vanetza::aid::DEN, now), verifier.get());
        REQUIRE(r.outcome == DecodeOutcome::DroppedSignature);
        REQUIRE(r.sig == SigVerdict::AidPortMismatch);
    }
    SECTION("Signed for an ITS-AID other than CAM or DENM") {
        auto signer = signer_for(pki().at);
        REQUIRE(decode(sign(signer, cam_frame(), 141U, now), verifier.get()).sig == SigVerdict::UnsupportedAid);
    }
}

TEST_CASE("Vanetza's stock validator cannot tell the forged AT from the real one; QNX-CITS can",
          "[v2x][sig][adversarial]") {
    // vanetza 12eb84d DefaultCertificateValidator (certificate_validator.cpp:69) anchors the chain
    // by issuer digests and never checks a certificate signature.
    namespace v3 = sec::v3;
    v3::TrustStore trust;
    trust.insert(pki().root.cert);
    v3::IssuerMemoryLookup issuers;
    REQUIRE(issuers.insert(pki().root.cert));
    REQUIRE(issuers.insert(pki().aa.cert));
    vanetza::ManualRuntime runtime(vanetza::Clock::time_point{vanetza::Clock::duration{its_now_us()}});
    v3::DefaultCertificateValidator stock;
    stock.use_runtime(&runtime);
    stock.use_trust_store(&trust);
    stock.use_issuer_lookup(&issuers);
    stock.disable_location_checks(true);
    using Verdict = v3::CertificateValidator::Verdict;
    REQUIRE(stock.valid_for_signing(pki().at.cert, vanetza::aid::CA) == Verdict::Valid);
    REQUIRE(stock.valid_for_signing(pki().forged_at.cert, vanetza::aid::CA) == Verdict::Valid);

    auto verifier = make_verifier();
    auto forger = signer_for(pki().forged_at);
    REQUIRE(decode(sign(forger, cam_frame(), vanetza::aid::CA, its_now_us()), verifier.get()).sig ==
            SigVerdict::BadChain);
}

TEST_CASE("Tampering with the signed payload or the signature is detected", "[v2x][sig][adversarial]") {
    auto verifier = make_verifier();
    auto signer = signer_for(pki().at);
    const ByteBuffer plain = cam_frame();
    const ByteBuffer frame = sign(signer, plain, vanetza::aid::CA, its_now_us());

    // The GeoNetworking payload sits verbatim inside the SignedData; change its last CAM byte.
    const auto gn_begin = plain.begin() + kEthGnBasicBytes;
    const auto at = std::search(frame.begin(), frame.end(), gn_begin, plain.end());
    REQUIRE(at != frame.end());
    ByteBuffer tampered = frame;
    tampered[static_cast<std::size_t>(at - frame.begin()) + (plain.size() - kEthGnBasicBytes) - 1U] ^= 0x01U;
    const auto r = decode(tampered, verifier.get());
    REQUIRE(r.outcome == DecodeOutcome::DroppedSignature);
    REQUIRE(r.sig == SigVerdict::BadSignature);

    ByteBuffer bad_sig = frame;
    bad_sig.back() ^= 0x80U; // last byte of s
    REQUIRE(decode(bad_sig, verifier.get()).sig == SigVerdict::BadSignature);

    // The untouched original still verifies, so the rejections above came from the edits.
    REQUIRE(decode(frame, verifier.get()).sig == SigVerdict::Verified);
}

TEST_CASE("Freshness window and replay detection", "[v2x][sig][adversarial]") {
    auto signer = signer_for(pki().at);
    const std::int64_t now = its_now_us();

    SECTION("Stale and future generation times") {
        auto verifier = make_verifier();
        REQUIRE(decode(sign(signer, cam_frame(), vanetza::aid::CA, now - 30 * kSecond), verifier.get()).sig ==
                SigVerdict::Stale);
        REQUIRE(decode(sign(signer, cam_frame(), vanetza::aid::CA, now + 30 * kSecond), verifier.get()).sig ==
                SigVerdict::FromFuture);
    }
    SECTION("Exact replay") {
        auto verifier = make_verifier();
        const auto frame = sign(signer, cam_frame(), vanetza::aid::CA, now);
        REQUIRE(decode(frame, verifier.get()).sig == SigVerdict::Verified);
        const auto again = decode(frame, verifier.get());
        REQUIRE(again.outcome == DecodeOutcome::DroppedSignature);
        REQUIRE(again.sig == SigVerdict::Replay);
    }
    SECTION("Malleated copy (r, n - s) is a valid signature but still a replay") {
        const auto frame = sign(signer, cam_frame(), vanetza::aid::CA, now);
        sec::v3::SecuredMessage msg;
        REQUIRE(msg.decode(ByteBuffer(frame.begin() + kEthGnBasicBytes, frame.end())));
        auto sig = *msg.signature();
        sig.s = negate_s(sig.s);
        msg.set_signature(sig);
        const auto malleated = secured_frame(frame, msg.encode());
        REQUIRE(malleated != frame);

        auto fresh = make_verifier();
        REQUIRE(decode(malleated, fresh.get()).sig == SigVerdict::Verified);

        auto verifier = make_verifier();
        REQUIRE(decode(frame, verifier.get()).sig == SigVerdict::Verified);
        REQUIRE(decode(malleated, verifier.get()).sig == SigVerdict::Replay);
    }
    SECTION("Reordered but distinct messages are not mistaken for replays") {
        auto verifier = make_verifier();
        const auto later = sign(signer, cam_frame(), vanetza::aid::CA, now + 10);
        const auto earlier = sign(signer, cam_frame(), vanetza::aid::CA, now);
        REQUIRE(decode(later, verifier.get()).sig == SigVerdict::Verified);
        REQUIRE(decode(earlier, verifier.get()).sig == SigVerdict::Verified);
    }
    SECTION("A replay evicted from the bounded cache is still rejected") {
        auto verifier = make_verifier();
        const std::int64_t base = now - 5 * kSecond;
        const auto first = sign(signer, cam_frame(), vanetza::aid::CA, base, SignerId::Certificate);
        REQUIRE(decode(first, verifier.get()).sig == SigVerdict::Verified);
        for (std::int64_t i = 1; i <= static_cast<std::int64_t>(V2xVerifier::kReplayCapacity); ++i) {
            const auto f = sign(signer, cam_frame(), vanetza::aid::CA, base + i, SignerId::Digest);
            REQUIRE(decode(f, verifier.get()).sig == SigVerdict::Verified);
        }
        REQUIRE(decode(first, verifier.get()).sig == SigVerdict::Replay);
    }
}

TEST_CASE("Digest-only CAMs need the AT certificate first", "[v2x][sig]") {
    auto verifier = make_verifier();
    auto signer = signer_for(pki().at);
    const std::int64_t now = its_now_us();

    REQUIRE(decode(sign(signer, cam_frame(), vanetza::aid::CA, now, SignerId::Digest), verifier.get()).sig ==
            SigVerdict::UnknownSigner);
    REQUIRE(decode(sign(signer, cam_frame(), vanetza::aid::CA, now + 1, SignerId::Certificate), verifier.get()).sig ==
            SigVerdict::Verified);
    REQUIRE(decode(sign(signer, cam_frame(), vanetza::aid::CA, now + 2, SignerId::Digest), verifier.get()).sig ==
            SigVerdict::Verified);

    // Auto: the first CAM carries the certificate, the next ones inside a second only the digest.
    auto auto_signer = signer_for(pki().at);
    auto fresh = make_verifier();
    for (int i = 0; i < 5; ++i) {
        const ByteBuffer plain = cam_frame();
        REQUIRE(decode(sign_frame(auto_signer, plain, vanetza::aid::CA), fresh.get()).sig == SigVerdict::Verified);
    }
}

TEST_CASE("Malformed or mutated secured frames never verify and never crash", "[v2x][sig][fuzz]") {
    auto signer = signer_for(pki().at);
    const ByteBuffer frame = sign(signer, cam_frame(), vanetza::aid::CA, its_now_us(), SignerId::Certificate);

    SECTION("Every truncation") {
        auto verifier = make_verifier();
        for (std::size_t len = 0; len < frame.size(); ++len) {
            const ByteBuffer cut(frame.begin(), frame.begin() + static_cast<std::ptrdiff_t>(len));
            const auto r = decode(cut, verifier.get());
            REQUIRE(r.outcome != DecodeOutcome::DecodedCam);
            REQUIRE(r.sig != SigVerdict::Verified);
        }
    }
    SECTION("Trailing bytes after a valid message") {
        auto verifier = make_verifier();
        ByteBuffer padded = frame;
        padded.push_back(0x00);
        REQUIRE(decode(padded, verifier.get()).sig == SigVerdict::Malformed);
    }
    SECTION("2,000 single-byte mutations of the secured part, each against a fresh verifier") {
        std::mt19937 rng(0xC175U);
        std::uniform_int_distribution<std::size_t> pos(kEthGnBasicBytes, frame.size() - 1U);
        std::uniform_int_distribution<int> flip(1, 255);
        for (int i = 0; i < 2000; ++i) {
            ByteBuffer mutated = frame;
            mutated[pos(rng)] ^= static_cast<std::uint8_t>(flip(rng));
            auto verifier = make_verifier();
            const auto r = decode(mutated, verifier.get());
            REQUIRE(r.sig != SigVerdict::Verified);
            REQUIRE(r.outcome != DecodeOutcome::DecodedCam);
        }
    }
}

TEST_CASE("Trust anchors fail closed", "[v2x][sig]") {
    std::string error;
    REQUIRE_FALSE(V2xVerifier::from_certs(pki().rogue_root.cert, pki().aa.cert, error));
    REQUIRE_FALSE(error.empty());
    error.clear();
    REQUIRE_FALSE(V2xVerifier::from_certs(pki().root.cert, pki().rogue_aa.cert, error));
    REQUIRE_FALSE(error.empty());
    error.clear();
    REQUIRE_FALSE(V2xVerifier::from_certs(pki().aa.cert, pki().aa.cert, error));
    error.clear();
    REQUIRE_FALSE(V2xVerifier::load("/nonexistent-cits-trust-dir", error));
    REQUIRE_FALSE(error.empty());
}
