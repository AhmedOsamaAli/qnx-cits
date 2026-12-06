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

} // namespace

int main(int argc, char** argv) {
    std::int32_t lat_1e7 = 481371540;   // Munich 48.1371540 N
    std::int32_t lon_1e7 = 115761240;   // 11.5761240 E
    std::int32_t speed_cmps = 2500;     // 25.0 m/s = 90 km/h
    std::int32_t heading_cdeg = 0;      // Due North
    bool loop = false;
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
