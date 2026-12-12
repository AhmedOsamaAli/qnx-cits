#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"
#include "cits/vanetza_decoder.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <secpol/secpol.h>
#include <spawn.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using namespace cits;
using namespace cits::ipc;
using namespace cits::parser;
using namespace cits::qnx;

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

[[noreturn]] void trigger_controlled_sigsegv() noexcept {
    volatile int* null_ptr = nullptr;
    *null_ptr = 0xDEAD;
    ::_exit(139);
}

int run_breakout_probes() noexcept {
    std::printf("PARSER_BREAKOUT_PROBES uid=%u secpol=%d\n",
                static_cast<unsigned>(::geteuid()), is_secpol_enforced() ? 1 : 0);

    // Probe 1: attempt unauthorized write to /data/pwn_probe
    {
        const int fd = ::open("/data/pwn_probe", O_CREAT | O_WRONLY | O_TRUNC, 0600);
        const int e = (fd < 0) ? errno : 0;
        if (fd >= 0) {
            ::close(fd);
            ::unlink("/data/pwn_probe");
        }
        std::printf("  probe_write_data: rc=%d errno=%d (%s)\n", fd, e, std::strerror(e));
    }
    // Probe 2: attempt unauthorized open of supervisor control node /dev/cits/ctl
    {
        const int fd = ::open(kPathCtl, O_RDWR);
        const int e = (fd < 0) ? errno : 0;
        if (fd >= 0) {
            ::close(fd);
        }
        std::printf("  probe_open_ctl:   rc=%d errno=%d (%s)\n", fd, e, std::strerror(e));
    }
    // Probe 3: attempt unauthorized open of ego pose node /dev/cits/ego
    {
        const int fd = ::open(kPathEgo, O_WRONLY);
        const int e = (fd < 0) ? errno : 0;
        if (fd >= 0) {
            ::close(fd);
        }
        std::printf("  probe_open_ego:   rc=%d errno=%d (%s)\n", fd, e, std::strerror(e));
    }
    // Probe 4: attempt unauthorized posix_spawn("/proc/boot/ksh")
    {
        pid_t child = -1;
        char arg0[] = "ksh";
        char arg1[] = "-c";
        char arg2[] = "echo escaped";
        char* argv[] = {arg0, arg1, arg2, nullptr};
        const int rc = ::posix_spawn(&child, "/proc/boot/ksh", nullptr, nullptr, argv, nullptr);
        std::printf("  probe_spawn_ksh:  rc=%d (%s)\n", rc, std::strerror(rc));
    }
    std::fflush(stdout);
    return 0;
}

int run_malformed_ipc_probes() noexcept {
    std::printf("PARSER_MALFORMED_IPC_PROBES uid=%u secpol=%d\n",
                static_cast<unsigned>(::geteuid()), is_secpol_enforced() ? 1 : 0);
    UniqueFd fd(::open(kPathIngest, O_WRONLY));
    if (!fd.valid()) {
        std::printf("  open_ingest_failed: errno=%d (%s)\n", errno, std::strerror(errno));
        return 1;
    }

    const std::uint64_t now_ns = monotonic_now_ns();
    auto make_base = [&]() {
        CitsEventEnvelope env{};
        env.magic = kContractMagic;
        env.version = kContractVersion;
        env.parser_epoch = 1U;
        env.seq_no = 999901U;
        env.rx_mono_ns = now_ns;
        env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
        env.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
        env.station_id = 88001U;
        env.latitude_1e7 = 481371540;
        env.longitude_1e7 = 115761240;
        env.speed_cmps = 2000;
        env.heading_cdeg = 0;
        env.valid_mask = kValidPosition | kValidSpeed | kValidHeading;
        stamp_crc(env);
        return env;
    };

    // 1) Corrupted CRC-32C -> MUST be rejected by live cits-advisor
    {
        auto bad_crc = make_base();
        bad_crc.crc32c ^= 0xDEADBEEFU;
        const int rc = send_devctl_in(fd.get(), kDcmdIngestEvent, bad_crc);
        std::printf("  probe_bad_crc:      rc=%d (%s)\n", rc, std::strerror(rc));
    }
    // 2) Stale / invalid epoch 0 -> MUST be rejected
    {
        auto bad_ep = make_base();
        bad_ep.parser_epoch = 0U;
        stamp_crc(bad_ep);
        const int rc = send_devctl_in(fd.get(), kDcmdIngestEvent, bad_ep);
        std::printf("  probe_bad_epoch:    rc=%d (%s)\n", rc, std::strerror(rc));
    }
    // 3) Truncated 16-byte struct -> MUST be rejected
    {
        std::array<std::uint8_t, 16> trunc{};
        const int rc = ::devctl(fd.get(), kDcmdIngestEvent, trunc.data(), trunc.size(), nullptr);
        std::printf("  probe_truncated:    rc=%d (%s)\n", rc, std::strerror(rc));
    }
    // 4) Out-of-bounds heading (99999 >= 36000) -> MUST be rejected
    {
        auto bad_hdg = make_base();
        bad_hdg.heading_cdeg = 99999;
        stamp_crc(bad_hdg);
        const int rc = send_devctl_in(fd.get(), kDcmdIngestEvent, bad_hdg);
        std::printf("  probe_bad_bounds:   rc=%d (%s)\n", rc, std::strerror(rc));
    }
    std::fflush(stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::uint32_t epoch = 1U;
    std::uint16_t udp_port = 8947U;
    bool allow_fault_inject = false;
    bool probe_breakout = false;
    bool probe_malformed_ipc = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--epoch") == 0 && i + 1 < argc) {
            epoch = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            udp_port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--allow-fault-inject") == 0) {
            allow_fault_inject = true;
        } else if (std::strcmp(argv[i], "--probe-breakout") == 0) {
            probe_breakout = true;
        } else if (std::strcmp(argv[i], "--probe-malformed-ipc") == 0) {
            probe_malformed_ipc = true;
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);

    Slog2Logger log;
    (void)log.init("cits_parser");

    // Switch permanently to UID/GID 2002 FIRST (fail closed if privilege drop fails!).
    constexpr std::array<unsigned, 0> kNoAbilities{};
    if (!drop_privileges_and_lock(kUidParser, kUidParser, kNoAbilities) &&
        ::geteuid() != kUidParser) {
        std::fprintf(stderr, "cits-parser: fatal privilege drop failure (uid=%u)\n",
                     static_cast<unsigned>(::geteuid()));
        return 4;
    }

    if (probe_breakout) {
        return run_breakout_probes();
    }
    if (probe_malformed_ipc) {
        return run_malformed_ipc_probes();
    }

    UniqueFd ingest_fd;
    for (int attempt = 0; attempt < 40 && !ingest_fd.valid(); ++attempt) {
        ingest_fd.reset(::open(kPathIngest, O_WRONLY));
        if (!ingest_fd.valid()) {
            ::usleep(25000);
        }
    }
    if (!ingest_fd.valid()) {
        std::fprintf(stderr, "cits-parser: cannot open %s as uid=%u: %s\n",
                     kPathIngest, static_cast<unsigned>(::geteuid()), std::strerror(errno));
        return 1;
    }

    UniqueFd udp_fd(::socket(AF_INET, SOCK_DGRAM, 0));
    if (!udp_fd.valid()) {
        std::perror("cits-parser: socket");
        return 2;
    }
    int reuse = 1;
    (void)::setsockopt(udp_fd.get(), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(udp_port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(udp_fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::perror("cits-parser: bind");
        return 3;
    }

    // Transition to locked runtime secpol type cits_parser_t__run (sheds prot_exec, map_fixed -> W^X!).
    if (is_secpol_enforced() && ::secpol_transition_type(nullptr, "run", 0) != 0) {
        std::fprintf(stderr, "cits-parser: fatal secpol run-type transition failure: %s\n",
                     std::strerror(errno));
        return 5;
    }

    log.info(10, "cits-parser online epoch=%u port=%u uid=%u fault_inject=%d",
             epoch, static_cast<unsigned>(udp_port), static_cast<unsigned>(::geteuid()),
             allow_fault_inject ? 1 : 0);

    std::uint32_t seq_no = 1U;
    std::uint64_t last_hb_ns = 0ULL;
    constexpr std::uint64_t kHeartbeatIntervalNs = 100'000'000ULL; // 100 ms

    auto send_heartbeat = [&](std::uint64_t now_ns) noexcept {
        CitsEventEnvelope hb{};
        hb.magic = kContractMagic;
        hb.version = kContractVersion;
        hb.parser_epoch = epoch;
        hb.seq_no = seq_no++;
        hb.rx_mono_ns = now_ns;
        hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
        hb.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
        stamp_crc(hb);
        if (send_devctl_in(ingest_fd.get(), kDcmdIngestEvent, hb) == 0) {
            last_hb_ns = now_ns;
        }
    };

    // Immediate startup heartbeat so advisor transitions out of INITIALIZING cleanly.
    send_heartbeat(monotonic_now_ns());

    std::array<std::byte, 2048> rx_buf{};
    while (!g_stop) {
        pollfd pfd{};
        pfd.fd = udp_fd.get();
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, 50);
        const std::uint64_t now_ns = monotonic_now_ns();

        if (prc > 0 && (pfd.revents & POLLIN) != 0) {
            iovec iov{rx_buf.data(), rx_buf.size()};
            msghdr msg{};
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            const ssize_t n = ::recvmsg(udp_fd.get(), &msg, 0);
            if (n > 0 && (msg.msg_flags & MSG_TRUNC) == 0) {
                const auto span = std::span<const std::byte>(
                    rx_buf.data(), static_cast<std::size_t>(n));
                const DecodeResult res = decode_udp_frame(
                    span, epoch, seq_no, now_ns, allow_fault_inject);
                if (res.outcome == DecodeOutcome::InjectedSigsegv) {
                    log.warn(11, "CRASH_INJECTION: triggering controlled SIGSEGV in epoch=%u", epoch);
                    trigger_controlled_sigsegv();
                } else if (res.outcome == DecodeOutcome::InjectedHang) {
                    log.warn(12, "HANG_INJECTION: entering simulated hang in epoch=%u", epoch);
                    while (!g_stop) {
                        ::pause();
                    }
                } else if (res.outcome == DecodeOutcome::DecodedCam ||
                           res.outcome == DecodeOutcome::DecodedDenm) {
                    ++seq_no;
                    // Send decoded event; heartbeat cadence stays strictly independent so
                    // rejected/rate-limited traffic can NEVER cause false 250ms hang lockouts!
                    (void)send_devctl_in(ingest_fd.get(), kDcmdIngestEvent, res.envelope);
                }
            }
        }

        if (now_ns >= last_hb_ns && (now_ns - last_hb_ns) >= kHeartbeatIntervalNs) {
            send_heartbeat(now_ns);
        }
    }

    return 0;
}
