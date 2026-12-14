// cits-sigbench: measures the receive-side cost of TS 103 097 verification on the target.
// Each case is signed just before it is timed (so it sits inside the 10 s freshness window);
// only decode_udp_frame() is timed, and every frame must produce the expected verdict.

#include "cits/v2x_security.hpp"
#include "cits/vanetza_decoder.hpp"

#include "etsi_test_frames.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace {

using namespace cits;
using namespace cits::parser;
using namespace cits::v2x;
using vanetza::ByteBuffer;
using Clock = std::chrono::steady_clock;

bool g_all_matched = true;

void run(const char* name, const std::vector<ByteBuffer>& frames, const SecurityPolicy& policy,
         DecodeOutcome want, SigVerdict want_sig) {
    std::vector<double> us;
    us.reserve(frames.size());
    std::size_t matched = 0U;
    std::uint32_t seq = 1U;
    for (const auto& f : frames) {
        const auto t0 = Clock::now();
        const DecodeResult r = decode_udp_frame(cits::test::as_byte_span(f), 1U, seq++, 0U, false, policy);
        const auto t1 = Clock::now();
        us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        matched += (r.outcome == want && r.sig == want_sig) ? 1U : 0U;
    }
    std::sort(us.begin(), us.end());
    g_all_matched = g_all_matched && matched == frames.size();
    std::printf("SIGBENCH %-32s n=%zu matched=%zu min_us=%.1f p50_us=%.1f p99_us=%.1f max_us=%.1f\n",
                name, us.size(), matched, us.front(), us[us.size() / 2U], us[(us.size() * 99U) / 100U],
                us.back());
}

} // namespace

int main(int argc, char** argv) {
    const std::size_t n = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 2000U;
    if (n == 0U || n > 5000U) {
        std::fprintf(stderr, "usage: %s [frames per case, 1..5000]\n", argv[0]);
        return 2;
    }
    namespace sec = vanetza::security;
    auto backend = sec::create_backend("OpenSSL");
    const auto now_s = static_cast<std::uint32_t>(its_now_us() / 1'000'000);
    const Validity ca{now_s - 3600U, 24U * 365U};
    const Validity ticket{now_s - 3600U, 24U * 7U};
    const std::vector<vanetza::ItsAid> aids{vanetza::aid::CA, vanetza::aid::DEN};
    const Issued root = issue_root(*backend, "Bench Root", ca);
    const Issued aa = issue_aa(*backend, root, "Bench AA", ca);
    const Issued at = issue_at(*backend, aa.cert, aa.keys.private_key, ticket, aids);
    const Issued rogue_root = issue_root(*backend, "Bench Rogue Root", ca);
    const Issued rogue_aa = issue_aa(*backend, rogue_root, "Bench Rogue AA", ca);
    const Issued forged = issue_at(*backend, aa.cert, rogue_aa.keys.private_key, ticket, aids);

    std::string error;
    auto verifier = V2xVerifier::from_certs(root.cert, aa.cert, error);
    if (!verifier) {
        std::fprintf(stderr, "cits-sigbench: %s\n", error.c_str());
        return 1;
    }
    const SecurityPolicy policy{verifier.get(), true};
    const ByteBuffer cam = cits::test::build_cam(481377540, 115761240, 500, 0, -65);
    const ByteBuffer gn(cam.begin() + kEthGnBasicBytes, cam.end());
    V2xSigner signer(at.cert, at.keys.private_key);
    V2xSigner forger(forged.cert, forged.keys.private_key);
    using Id = V2xSigner::SignerId;

    std::int64_t gen = its_now_us();
    auto batch = [&](V2xSigner& s, Id id, const std::function<void(ByteBuffer&)>& edit) {
        std::vector<ByteBuffer> out;
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            gen = std::max(gen + 1, its_now_us());
            out.push_back(secured_frame(cam, s.sign_at(gn, vanetza::aid::CA, gen, id)));
            if (edit) {
                edit(out.back());
            }
        }
        return out;
    };

    // Reference: stock Vanetza backend, which rebuilds and re-checks the EC key on every call.
    {
        const auto pub = sec::v3::get_public_key(*at.cert.content());
        const ByteBuffer digest = backend->calculate_hash(sec::HashAlgorithm::SHA256, gn);
        const sec::PrivateKey key{sec::KeyType::NistP256,
                                  ByteBuffer(at.keys.private_key.key.begin(), at.keys.private_key.key.end())};
        const sec::Signature sig = backend->sign_digest(key, digest);
        std::vector<double> us;
        std::size_t ok = 0U;
        for (std::size_t i = 0; i < n; ++i) {
            const auto t0 = Clock::now();
            ok += backend->verify_digest(*pub, digest, sig) ? 1U : 0U;
            us.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
        }
        std::sort(us.begin(), us.end());
        std::printf("SIGBENCH %-32s n=%zu matched=%zu min_us=%.1f p50_us=%.1f p99_us=%.1f max_us=%.1f\n",
                    "vanetza_backend_verify_only", n, ok, us.front(), us[n / 2U], us[(n * 99U) / 100U], us.back());
        g_all_matched = g_all_matched && ok == n;
    }

    const auto s0 = Clock::now();
    const auto with_cert = batch(signer, Id::Certificate, {});
    const double sign_us =
        std::chrono::duration<double, std::micro>(Clock::now() - s0).count() / static_cast<double>(n);
    std::printf("SIGBENCH %-32s n=%zu mean_us=%.1f (sender side, for reference)\n", "sign_cam", n, sign_us);

    run("unsigned_cam_decode", std::vector<ByteBuffer>(n, cam), SecurityPolicy{}, DecodeOutcome::DecodedCam,
        SigVerdict::NotChecked);
    run("signed_cam_cert_verify_decode", with_cert, policy, DecodeOutcome::DecodedCam, SigVerdict::Verified);
    const auto with_digest = batch(signer, Id::Digest, {});
    run("signed_cam_digest_verify_decode", with_digest, policy, DecodeOutcome::DecodedCam, SigVerdict::Verified);
    run("replayed_cam_rejected", with_digest, policy, DecodeOutcome::DroppedSignature, SigVerdict::Replay);
    run("tampered_cam_rejected", batch(signer, Id::Digest, [](ByteBuffer& f) { f.back() ^= 0x01U; }), policy,
        DecodeOutcome::DroppedSignature, SigVerdict::BadSignature);
    run("forged_at_cam_rejected", batch(forger, Id::Certificate, {}), policy, DecodeOutcome::DroppedSignature,
        SigVerdict::BadChain);
    run("unsigned_cam_rejected", std::vector<ByteBuffer>(n, cam), policy, DecodeOutcome::DroppedUnsigned,
        SigVerdict::NotChecked);
    std::printf("SIGBENCH_%s\n", g_all_matched ? "ALL_MATCHED" : "MISMATCH");
    return g_all_matched ? 0 : 1;
}
