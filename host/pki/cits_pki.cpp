// cits_pki: writes a throwaway ETSI TS 103 097 test PKI for QNX-CITS.
//
//   root.cert, aa.cert           trust anchors (public; baked into the QNX image)
//   at.cert, at.key              valid CAM + DENM authorization ticket for the host senders
//   neg/forged-at.*              names the real AA as issuer but is signed by a rogue key
//   neg/rogue-at.*               complete chain under an untrusted root
//   neg/expired-at.*             valid chain, validity ended 24 h ago
//   neg/cam-only-at.*            valid chain, CAM permission only
//
// Private keys are raw 32-byte P-256 scalars written 0600. They are test material: regenerate
// them for every image and never commit them.

#include "cits/v2x_security.hpp"

#include <vanetza/security/v3/persistence.hpp>

#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>

namespace {

namespace sec = vanetza::security;
using cits::v2x::Issued;
using cits::v2x::Validity;

void make_dir(const std::string& path) {
    if (::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) {
        throw std::runtime_error("cannot create " + path + ": " + std::strerror(errno));
    }
}

void write_issued(const std::string& stem, const Issued& issued, bool with_key) {
    sec::v3::save_certificate_to_file(stem + ".cert", issued.cert);
    if (with_key) {
        cits::v2x::save_private_key(stem + ".key", issued.keys.private_key);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <out-dir>\n", argv[0]);
        return 2;
    }
    try {
        const std::string dir = argv[1];
        make_dir(dir);
        make_dir(dir + "/neg");

        auto backend = sec::create_backend("OpenSSL");
        if (!backend) {
            std::fprintf(stderr, "cits_pki: OpenSSL backend unavailable\n");
            return 1;
        }
        const auto now_s = static_cast<std::uint32_t>(cits::v2x::its_now_us() / 1'000'000);
        const Validity ca{now_s - 3600U, 24U * 365U};
        const Validity ticket{now_s - 3600U, 24U * 7U};
        const std::vector<vanetza::ItsAid> cam_denm{vanetza::aid::CA, vanetza::aid::DEN};

        const Issued root = cits::v2x::issue_root(*backend, "QNX-CITS Test Root CA", ca);
        const Issued aa = cits::v2x::issue_aa(*backend, root, "QNX-CITS Test AA", ca);
        write_issued(dir + "/root", root, false);
        write_issued(dir + "/aa", aa, false);
        write_issued(dir + "/at", cits::v2x::issue_at(*backend, aa.cert, aa.keys.private_key, ticket, cam_denm), true);

        const Issued rogue_root = cits::v2x::issue_root(*backend, "Rogue Root CA", ca);
        const Issued rogue_aa = cits::v2x::issue_aa(*backend, rogue_root, "Rogue AA", ca);
        write_issued(dir + "/neg/rogue-root", rogue_root, false);
        write_issued(dir + "/neg/rogue-aa", rogue_aa, false);
        write_issued(dir + "/neg/rogue-at",
                     cits::v2x::issue_at(*backend, rogue_aa.cert, rogue_aa.keys.private_key, ticket, cam_denm), true);
        write_issued(dir + "/neg/forged-at",
                     cits::v2x::issue_at(*backend, aa.cert, rogue_aa.keys.private_key, ticket, cam_denm), true);
        write_issued(dir + "/neg/expired-at",
                     cits::v2x::issue_at(*backend, aa.cert, aa.keys.private_key, {now_s - 48U * 3600U, 24U}, cam_denm),
                     true);
        write_issued(dir + "/neg/cam-only-at",
                     cits::v2x::issue_at(*backend, aa.cert, aa.keys.private_key, ticket, {vanetza::aid::CA}), true);

        // Fail here, not on the QNX target, if anything above is inconsistent.
        std::string error;
        if (!cits::v2x::V2xVerifier::load(dir, error)) {
            std::fprintf(stderr, "cits_pki: generated trust anchors do not verify: %s\n", error.c_str());
            return 1;
        }
        std::printf("CITS_PKI_OK dir=%s\n", dir.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "cits_pki: %s\n", e.what());
        return 1;
    }
}
