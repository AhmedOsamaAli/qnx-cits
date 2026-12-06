#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace {

using namespace cits::ipc;
using namespace cits::qnx;

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

} // namespace

int main(int argc, char** argv) {
    std::int32_t lat_1e7 = 481371540;   // Munich 48.1371540 N
    std::int32_t lon_1e7 = 115761240;   // 11.5761240 E
    std::int32_t speed_cmps = 2500;     // 25.0 m/s = 90 km/h
    std::int32_t heading_cdeg = 0;      // Due North
    bool loop = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--lat") == 0 && i + 1 < argc) {
            lat_1e7 = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--lon") == 0 && i + 1 < argc) {
            lon_1e7 = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--speed") == 0 && i + 1 < argc) {
            speed_cmps = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--heading") == 0 && i + 1 < argc) {
            heading_cdeg = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--loop") == 0) {
            loop = true;
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);

    constexpr std::array<unsigned, 0> kNoAbilities{};
    (void)drop_privileges_and_lock(kUidEgoSim, kUidEgoSim, kNoAbilities);

    UniqueFd fd(::open(kPathEgo, O_WRONLY));
    if (!fd.valid()) {
        std::fprintf(stderr, "cits-egosim: open(%s) as uid=%u failed: %s\n",
                     kPathEgo, static_cast<unsigned>(::geteuid()), std::strerror(errno));
        return 1;
    }

    do {
        EgoPoseUpdate p{};
        p.magic = kContractMagic;
        p.version = kContractVersion;
        p.ts_mono_ns = monotonic_now_ns();
        p.latitude_1e7 = lat_1e7;
        p.longitude_1e7 = lon_1e7;
        p.speed_cmps = speed_cmps;
        p.heading_cdeg = heading_cdeg;
        stamp_crc(p);
        if (send_devctl_in(fd.get(), kDcmdSetEgoPose, p) != 0) {
            std::fprintf(stderr, "cits-egosim: devctl failed: %s\n", std::strerror(errno));
            return 2;
        }
        if (loop) {
            ::usleep(200000); // 5 Hz keepalive
        }
    } while (loop && !g_stop);

    return 0;
}
