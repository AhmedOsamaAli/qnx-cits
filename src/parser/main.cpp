#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"
#include "cits/v2x_security.hpp"
#include "cits/vanetza_decoder.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <secpol/secpol.h>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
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

void exit_now(int sig) noexcept {
    ::_exit(128 + sig);
}

// A crash of this sandboxed parser is an expected, contained event. The default action for these
// signals hands the dying process to the dumper service, which runs below any busy application
// priority, so under load the dead parser (and its UDP port) lingered for seconds and blocked its
// replacement. Exiting at once gives it the same prompt teardown as SIGKILL; the supervisor reads
// exit status 128+N as signal N. The alternate stack covers stack-overflow faults.
void exit_on_fatal_signals() noexcept {
    alignas(16) static std::array<std::byte, 16384> alt_stack{};
    stack_t ss{};
    ss.ss_sp = alt_stack.data();
    ss.ss_size = alt_stack.size();
    (void)::sigaltstack(&ss, nullptr);
    struct sigaction sa{};
    sa.sa_handler = exit_now;
    sa.sa_flags = SA_ONSTACK | SA_RESETHAND;
    (void)::sigemptyset(&sa.sa_mask);
    for (const int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        (void)::sigaction(sig, &sa, nullptr);
    }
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

// Fault-injection builds only: count what this parser, sitting where a compromised one would,
// could tamper with. It must not open any other address space for writing or signal any other
// process, including the warm standby that will become its successor.
void log_peer_isolation(Slog2Logger& log) noexcept {
    DIR* dir = ::opendir("/proc");
    if (dir == nullptr) {
        log.warn(15, "PEER_ISOLATION scan_failed errno=%d", errno);
        return;
    }
    const pid_t self = ::getpid();
    unsigned scanned = 0U;
    unsigned standbys = 0U;
    unsigned as_rw = 0U;
    unsigned signalable = 0U;
    while (const dirent* de = ::readdir(dir)) {
        char* end = nullptr;
        const long pid = std::strtol(de->d_name, &end, 10);
        if (end == de->d_name || *end != '\0' || pid <= 0 || pid == self) {
            continue;
        }
        ++scanned;
        std::array<char, 32> path{};
        std::snprintf(path.data(), path.size(), "/proc/%ld", pid);
        struct stat st{};
        if (::stat(path.data(), &st) == 0 && st.st_uid == kUidParserStandby) {
            ++standbys;
        }
        std::snprintf(path.data(), path.size(), "/proc/%ld/as", pid);
        const int fd = ::open(path.data(), O_RDWR);
        if (fd >= 0) {
            ++as_rw;
            ::close(fd);
        }
        if (::kill(static_cast<pid_t>(pid), 0) == 0) {
            ++signalable;
        }
    }
    ::closedir(dir);
    log.info(15, "PEER_ISOLATION uid=%u scanned=%u standbys=%u as_rw_open=%u signalable=%u",
             static_cast<unsigned>(::geteuid()), scanned, standbys, as_rw, signalable);
}

} // namespace

int main(int argc, char** argv) {
    const std::uint64_t t_main_ns = monotonic_now_ns();
    std::uint32_t epoch = 1U;
    std::uint16_t udp_port = 8947U;
    bool allow_fault_inject = false;
    bool probe_breakout = false;
    bool probe_malformed_ipc = false;
    const char* trust_dir = nullptr;
    bool require_signed = false;
    bool standby = false;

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
        } else if (std::strcmp(argv[i], "--trust-dir") == 0 && i + 1 < argc) {
            trust_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--require-signed") == 0) {
            require_signed = true;
        } else if (std::strcmp(argv[i], "--standby") == 0) {
            standby = true;
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);
    exit_on_fatal_signals();

    Slog2Logger log;
    (void)log.init("cits_parser");

    // Switch permanently to UID/GID 2002 FIRST (fail closed if privilege drop fails!). A warm
    // standby spawned as uid 2006 defers this until it is woken, so the live parser cannot reach it.
    constexpr std::array<unsigned, 0> kNoAbilities{};
    auto become_parser_uid = [&]() noexcept {
        if (drop_privileges_and_lock(kUidParser, kUidParser, kNoAbilities) || ::geteuid() == kUidParser) {
            return true;
        }
        std::fprintf(stderr, "cits-parser: fatal privilege drop failure (uid=%u)\n",
                     static_cast<unsigned>(::geteuid()));
        return false;
    };
    const bool defer_uid_switch = standby && ::geteuid() == kUidParserStandby;
    if (!defer_uid_switch && !become_parser_uid()) {
        return 4;
    }

    if (probe_breakout) {
        return run_breakout_probes();
    }
    if (probe_malformed_ipc) {
        return run_malformed_ipc_probes();
    }

    // Load and check trust anchors (and warm up OpenSSL) before the W^X run-type transition.
    std::unique_ptr<v2x::V2xVerifier> verifier;
    if (trust_dir != nullptr) {
        std::string error;
        verifier = v2x::V2xVerifier::load(trust_dir, error);
        if (!verifier) {
            std::fprintf(stderr, "cits-parser: fatal: %s\n", error.c_str());
            log.error(14, "trust anchors rejected: %s", error.c_str());
            return 6;
        }
    }
    if (require_signed && !verifier) {
        std::fprintf(stderr, "cits-parser: fatal: --require-signed needs --trust-dir\n");
        return 6;
    }
    const SecurityPolicy security{verifier.get(), require_signed};
    const std::uint64_t t_trust_ns = monotonic_now_ns();

    // Warm standby: loading, OpenSSL and the trust anchors are done. Wait for the supervisor's
    // sigqueue(SIGUSR2, epoch); SIGUSR2 is blocked from birth by the supervisor's spawn attributes.
    std::uint64_t t_wake_ns = t_trust_ns;
    if (standby) {
        sigset_t wake{};
        (void)::sigemptyset(&wake);
        (void)::sigaddset(&wake, SIGUSR2);
        siginfo_t info{};
        int sig = -1;
        while (!g_stop && (sig = ::sigwaitinfo(&wake, &info)) < 0 && errno == EINTR) {
        }
        if (sig != SIGUSR2) {
            return 0;
        }
        if (info.si_value.sival_int <= 0) {
            std::fprintf(stderr, "cits-parser: fatal: standby woken without an epoch\n");
            return 7;
        }
        epoch = static_cast<std::uint32_t>(info.si_value.sival_int);
        t_wake_ns = monotonic_now_ns();
        if (defer_uid_switch && !become_parser_uid()) {
            return 4;
        }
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
    const std::uint64_t t_ingest_ns = monotonic_now_ns();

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
    // The predecessor's socket is released by io-sock after the supervisor reaps it, which can lag
    // under load: retry briefly, well inside the advisor's 500 ms startup grace, instead of dying
    // as a new fault. A port that stays taken still fails with a logged cause.
    constexpr std::uint64_t kBindRetryNs = 300'000'000ULL;
    const std::uint64_t bind_deadline_ns = monotonic_now_ns() + kBindRetryNs;
    int bind_rc = ::bind(udp_fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (bind_rc != 0 && errno == EADDRINUSE) {
        log.warn(16, "udp port %u still in use; retrying bind for up to 300 ms", static_cast<unsigned>(udp_port));
        while (bind_rc != 0 && errno == EADDRINUSE && g_stop == 0 && monotonic_now_ns() < bind_deadline_ns) {
            ::usleep(2000);
            bind_rc = ::bind(udp_fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        }
    }
    if (bind_rc != 0) {
        std::perror("cits-parser: bind");
        return 3;
    }

    // Transition to locked runtime secpol type cits_parser_t__run (sheds prot_exec, map_fixed -> W^X!).
    if (is_secpol_enforced() && ::secpol_transition_type(nullptr, "run", 0) != 0) {
        std::fprintf(stderr, "cits-parser: fatal secpol run-type transition failure: %s\n",
                     std::strerror(errno));
        return 5;
    }

    sched_param sp{};
    const int policy = ::sched_getscheduler(0);
    (void)::sched_getparam(0, &sp);
    const std::uint64_t t_online_ns = monotonic_now_ns();
    auto ms = [](std::uint64_t a, std::uint64_t b) noexcept { return static_cast<double>(b - a) / 1e6; };
    log.info(10, "cits-parser online epoch=%u port=%u uid=%u fault_inject=%d trust=%s require_signed=%d sched=%s/%d "
             "standby=%d trust_ms=%.2f ready_ms=%.2f (ingest=%.2f bind+run=%.2f)",
             epoch, static_cast<unsigned>(udp_port), static_cast<unsigned>(::geteuid()),
             allow_fault_inject ? 1 : 0, trust_dir != nullptr ? trust_dir : "none",
             require_signed ? 1 : 0,
             policy == SCHED_FIFO ? "fifo" : (policy == SCHED_RR ? "rr" : "other"), sp.sched_priority,
             standby ? 1 : 0, ms(t_main_ns, t_trust_ns), ms(t_wake_ns, t_online_ns),
             ms(t_wake_ns, t_ingest_ns), ms(t_ingest_ns, t_online_ns));

    std::uint32_t seq_no = 1U;
    std::uint64_t last_hb_ns = 0ULL;
    constexpr std::uint64_t kHeartbeatIntervalNs = 100'000'000ULL; // 100 ms
    // By then the supervisor has refilled its warm standby, so the probe sees a successor to attack.
    constexpr std::uint64_t kIsolationProbeDelayNs = 1'000'000'000ULL;
    bool isolation_probed = !allow_fault_inject;

    // Per-verdict counters, summarised to slog2 at most every 5 s and only when they change.
    std::array<std::uint32_t, v2x::kSigVerdictCount> sig_counts{};
    std::uint32_t unsigned_dropped = 0U;
    bool sig_counts_dirty = false;
    std::uint64_t last_sig_log_ns = 0ULL;
    constexpr std::uint64_t kSigLogIntervalNs = 5'000'000'000ULL;
    auto count = [&](v2x::SigVerdict v) noexcept { return sig_counts[static_cast<std::size_t>(v)]; };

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
                    span, epoch, seq_no, now_ns, allow_fault_inject, security);
                if (res.sig != v2x::SigVerdict::NotChecked) {
                    ++sig_counts[static_cast<std::size_t>(res.sig)];
                    sig_counts_dirty = true;
                } else if (res.outcome == DecodeOutcome::DroppedUnsigned) {
                    ++unsigned_dropped;
                    sig_counts_dirty = true;
                }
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

        if (!isolation_probed && now_ns - t_online_ns >= kIsolationProbeDelayNs) {
            log_peer_isolation(log);
            isolation_probed = true;
        }

        if (sig_counts_dirty && now_ns - last_sig_log_ns >= kSigLogIntervalNs) {
            using v2x::SigVerdict;
            log.info(13,
                     "SIG_STATS verified=%u bad_signature=%u bad_chain=%u untrusted_issuer=%u "
                     "unknown_signer=%u cert_not_valid=%u aid_not_permitted=%u aid_port_mismatch=%u "
                     "stale=%u future=%u replay=%u malformed=%u no_trust=%u unsigned_dropped=%u",
                     count(SigVerdict::Verified), count(SigVerdict::BadSignature),
                     count(SigVerdict::BadChain), count(SigVerdict::UntrustedIssuer),
                     count(SigVerdict::UnknownSigner), count(SigVerdict::CertNotValidNow),
                     count(SigVerdict::AidNotPermitted), count(SigVerdict::AidPortMismatch),
                     count(SigVerdict::Stale), count(SigVerdict::FromFuture), count(SigVerdict::Replay),
                     count(SigVerdict::Malformed) + count(SigVerdict::UnsupportedAid),
                     count(SigVerdict::NoTrustConfigured), unsigned_dropped);
            sig_counts_dirty = false;
            last_sig_log_ns = now_ns;
        }
    }

    return 0;
}
