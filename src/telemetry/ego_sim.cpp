#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using namespace cits::ipc;
using namespace cits::qnx;

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

struct HogArgs {
    std::uint64_t end_ns;
    std::atomic<std::uint64_t>* total_iters;
};

void* cpu_hog_worker(void* arg) noexcept {
    const auto* ha = static_cast<const HogArgs*>(arg);
    struct sched_param sp{};
    sp.sched_priority = 15; // Strictly lower than cits-advisor SCHED_FIFO 30
    (void)::pthread_setschedparam(::pthread_self(), SCHED_RR, &sp);

    std::uint64_t acc = 0x123456789ABCDEF0ULL;
    std::uint64_t iters = 0ULL;
    while (!g_stop && monotonic_now_ns() < ha->end_ns) {
        for (int k = 0; k < 2048; ++k) {
            acc = (acc * 6364136223846793005ULL) + 1442695040888963407ULL;
        }
        ++iters;
    }
    if (acc == 0ULL) {
        std::putchar(' ');
    }
    ha->total_iters->fetch_add(iters, std::memory_order_relaxed);
    return nullptr;
}

int run_cpu_hog(int num_threads, int secs) noexcept {
    if (num_threads < 1) num_threads = 1;
    if (num_threads > 8) num_threads = 8;
    if (secs < 1) secs = 1;
    if (secs > 120) secs = 120;

    std::atomic<std::uint64_t> total_iters{0ULL};
    HogArgs ha{};
    constexpr std::uint64_t kNsPerSec = 1'000'000'000U;
    ha.end_ns = monotonic_now_ns() + static_cast<std::uint64_t>(secs) * kNsPerSec;
    ha.total_iters = &total_iters;

    std::array<pthread_t, 8> tids{};
    int started = 0;
    for (int i = 0; i < num_threads; ++i) {
        if (::pthread_create(&tids[static_cast<std::size_t>(i)], nullptr, cpu_hog_worker, &ha) == 0) {
            ++started;
        }
    }
    for (int i = 0; i < started; ++i) {
        (void)::pthread_join(tids[static_cast<std::size_t>(i)], nullptr);
    }
    std::printf("CPU_HOG_DONE threads=%d secs=%d prio=15_RR iters=%llu\n",
                started, secs, static_cast<unsigned long long>(total_iters.load()));
    std::fflush(stdout);
    return 0;
}

int run_egosim_breakout_probes() noexcept {
    std::printf("EGOSIM_BREAKOUT_PROBES uid=%u secpol=%d\n",
                static_cast<unsigned>(::geteuid()), is_secpol_enforced() ? 1 : 0);
    {
        const int sfd = ::socket(AF_INET, SOCK_DGRAM, 0);
        const int e = (sfd < 0) ? errno : 0;
        if (sfd >= 0) ::close(sfd);
        std::printf("  probe_socket_udp:   rc=%d errno=%d (%s)\n", sfd, e, std::strerror(e));
    }
    const auto probe_open = [](const char* label, const char* path, int flags) {
        const int fd = ::open(path, flags, 0600);
        const int e = (fd < 0) ? errno : 0;
        if (fd >= 0) {
            ::close(fd);
            if ((flags & O_CREAT) != 0) ::unlink(path);
        }
        std::printf("  %-20s rc=%d errno=%d (%s)\n", label, fd, e, std::strerror(e));
    };
    probe_open("probe_write_ingest:", kPathIngest, O_WRONLY);
    probe_open("probe_open_ctl:",     kPathCtl,    O_RDWR);
    probe_open("probe_write_data:",   "/data/pwn_ego", O_CREAT | O_WRONLY | O_TRUNC);
    std::fflush(stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::int32_t lat_1e7 = 481371540;   // Munich 48.1371540 N
    std::int32_t lon_1e7 = 115761240;   // 11.5761240 E
    std::int32_t speed_cmps = 2500;     // 25.0 m/s = 90 km/h
    std::int32_t heading_cdeg = 0;      // Due North
    bool loop = false;
    bool stdin_mode = false;
    bool probe_breakout = false;
    int hog_threads = 0;
    int hog_secs = 0;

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
        } else if (std::strcmp(argv[i], "--stdin") == 0) {
            stdin_mode = true;
        } else if (std::strcmp(argv[i], "--probe-breakout") == 0) {
            probe_breakout = true;
        } else if (std::strcmp(argv[i], "--cpu-hog") == 0 && i + 2 < argc) {
            hog_threads = std::atoi(argv[++i]);
            hog_secs = std::atoi(argv[++i]);
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);

    if (hog_threads > 0) {
        return run_cpu_hog(hog_threads, hog_secs);
    }

    constexpr std::array<unsigned, 0> kNoAbilities{};
    (void)drop_privileges_and_lock(kUidEgoSim, kUidEgoSim, kNoAbilities);

    if (probe_breakout) {
        return run_egosim_breakout_probes();
    }

    UniqueFd fd(::open(kPathEgo, O_WRONLY));
    if (!fd.valid() && !stdin_mode) {
        std::fprintf(stderr, "cits-egosim: open(%s) as uid=%u failed: %s\n",
                     kPathEgo, static_cast<unsigned>(::geteuid()), std::strerror(errno));
        return 1;
    }

    if (stdin_mode) {
        // Persistent live ego-pose streamer with automatic self-healing reconnect if cits-advisor
        // ever restarts and invalidates the old /dev/cits/ego channel connection!
        std::array<char, 128> line{};
        while (!g_stop && std::fgets(line.data(), static_cast<int>(line.size()), stdin) != nullptr) {
            long la = lat_1e7;
            long lo = lon_1e7;
            long sp = speed_cmps;
            long hd = heading_cdeg;
            if (std::sscanf(line.data(), "%ld %ld %ld %ld", &la, &lo, &sp, &hd) >= 3) {
                EgoPoseUpdate p{};
                p.magic = kContractMagic;
                p.version = kContractVersion;
                p.ts_mono_ns = monotonic_now_ns();
                p.latitude_1e7 = static_cast<std::int32_t>(la);
                p.longitude_1e7 = static_cast<std::int32_t>(lo);
                p.speed_cmps = static_cast<std::int32_t>(sp);
                p.heading_cdeg = static_cast<std::int32_t>(hd);
                stamp_crc(p);
                if (!fd.valid() || send_devctl_in(fd.get(), kDcmdSetEgoPose, p) != 0) {
                    fd.reset(::open(kPathEgo, O_WRONLY));
                    if (fd.valid()) {
                        (void)send_devctl_in(fd.get(), kDcmdSetEgoPose, p);
                    }
                }
            }
        }
        return 0;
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
