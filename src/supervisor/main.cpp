#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sched.h>
#include <secpol/secpol.h>
#include <spawn.h>
#include <sys/netmgr.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

namespace {

using namespace cits;
using namespace cits::ipc;
using namespace cits::qnx;

inline constexpr std::int8_t  kPulseProcDeath     = _PULSE_CODE_MINAVAIL + 1;
inline constexpr std::int8_t  kPulseWatchdog      = _PULSE_CODE_MINAVAIL + 2;
// One advisor tick: the advisor flags a hung parser at 50 Hz, so a slower poll only adds latency
// between that flag and the SIGKILL. It also bounds how late a backoff respawn can fire.
inline constexpr std::int64_t kWatchdogPeriodNs   = 20'000'000LL; // 20 ms
inline constexpr std::uint64_t kStandbyRefillDelayNs = 20'000'000ULL; // let the new parser come online first
// A standby that keeps failing (e.g. unreadable trust anchors) is retried at doubling intervals so it
// cannot churn processes or flush the 8 KiB supervisor slog2 ring; a successful activation resets it.
inline constexpr std::uint64_t kStandbyRetryMinNs = 1'000'000'000ULL;  // 1 s
inline constexpr std::uint64_t kStandbyRetryMaxNs = 64'000'000'000ULL; // 64 s
inline constexpr int          kSupervisorFifoPrio = 25;
// cits-parser handles attacker-controlled frames (and now ECDSA work per frame): keep it below its
// supervisor so a CPU-bound parser can never starve its own recovery, but above RR 15 background load.
inline constexpr int          kParserRrPrio       = 20;

inline constexpr std::size_t   kCrashWindowMax     = 5U;
inline constexpr std::uint64_t kCrashWindowNs      = 10'000'000'000ULL; // 10 s
inline constexpr std::uint64_t kLockoutCooldownNs  = 8'000'000'000ULL;  // 8 s cooldown before clean recovery
inline constexpr std::uint64_t kAdvisorHangLimitNs = 500'000'000ULL;    // 500 ms
inline constexpr std::uint64_t kDevctlTimeoutNs    = 200'000'000ULL;    // 200 ms QNX TimerTimeout

volatile sig_atomic_t g_stop = 0;
volatile sig_atomic_t g_unlock_req = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

void handle_unlock_signal(int) noexcept {
    g_unlock_req = 1;
}

struct SupervisorConfig {
    const char* bin_dir{"/data/cits/bin"};
    std::uint16_t udp_port{8947U};
    std::uint16_t http_port{9100U};
    bool allow_fault_inject{false};
    bool spawn_telemetry{true};
    bool fast_first_respawn{true};
    bool warm_standby{true};        // --no-standby: cold-restart control arm for the A/B campaign
    const char* trust_dir{nullptr}; // passed to cits-parser --trust-dir
    bool require_signed{false};     // passed to cits-parser --require-signed
};

struct CrashWindow {
    std::array<std::uint64_t, kCrashWindowMax> stamps{};
    std::size_t count{0U};

    // Records a crash timestamp; returns true if crash-loop threshold (>=5 in 10s) is breached.
    bool record_and_check_storm(std::uint64_t now_ns) noexcept {
        std::size_t write_idx = 0U;
        for (std::size_t i = 0U; i < count; ++i) {
            if (now_ns >= stamps[i] && (now_ns - stamps[i]) <= kCrashWindowNs) {
                stamps[write_idx++] = stamps[i];
            }
        }
        count = write_idx;
        if (count < kCrashWindowMax) {
            stamps[count++] = now_ns;
        }
        return count >= kCrashWindowMax;
    }

    // Respawn delay by fault number inside the 10 s window: 1st 0 ms (fast_first), 2nd 100 ms,
    // 3rd 250 ms, 4th 500 ms; the 5th fault locks out instead (see record_and_check_storm).
    std::uint64_t backoff_ns(bool fast_first) const noexcept {
        constexpr std::array<std::uint64_t, 5> kLadderMs = {{0ULL, 50ULL, 100ULL, 250ULL, 500ULL}};
        if (count <= 1U && fast_first) {
            return 0ULL;
        }
        const std::size_t idx = (count < kLadderMs.size()) ? count : (kLadderMs.size() - 1U);
        return kLadderMs[idx] * 1'000'000ULL;
    }
};

pid_t spawn_with_secpol(secpol_file_t* secpol,
                        const char* secpol_type,
                        uid_t child_uid,
                        gid_t child_gid,
                        const char* path,
                        char* const argv[],
                        int rr_priority = 0,
                        const sigset_t* blocked = nullptr) noexcept {
    posix_spawnattr_t attr{};
    if (::posix_spawnattr_init(&attr) != 0) {
        return -1;
    }

    // Without explicit scheduling a child inherits this thread's SCHED_FIFO 25.
    short flags = 0;
    if (rr_priority > 0) {
        sched_param sp{};
        sp.sched_priority = rr_priority;
        if (::posix_spawnattr_setschedpolicy(&attr, SCHED_RR) != 0 ||
            ::posix_spawnattr_setschedparam(&attr, &sp) != 0) {
            (void)::posix_spawnattr_destroy(&attr);
            std::fprintf(stderr, "cits-supervisor: cannot set child scheduling; refusing spawn\n");
            return -1;
        }
        flags = static_cast<short>(flags | POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM);
    }
    if (blocked != nullptr) {
        if (::posix_spawnattr_setsigmask(&attr, blocked) != 0) {
            (void)::posix_spawnattr_destroy(&attr);
            std::fprintf(stderr, "cits-supervisor: cannot set child signal mask; refusing spawn\n");
            return -1;
        }
        flags = static_cast<short>(flags | POSIX_SPAWN_SETSIGMASK);
    }
    if (flags != 0 && ::posix_spawnattr_setflags(&attr, flags) != 0) {
        (void)::posix_spawnattr_destroy(&attr);
        std::fprintf(stderr, "cits-supervisor: cannot set spawn flags; refusing spawn\n");
        return -1;
    }

    // Fail closed under secpol: NEVER fall through to spawning an untrusted child inside cits_supervisor_t!
    if (is_secpol_enforced()) {
        if (secpol == nullptr || secpol_type == nullptr) {
            (void)::posix_spawnattr_destroy(&attr);
            std::fprintf(stderr, "cits-supervisor: secpol handle missing; refusing fail-open spawn\n");
            return -1;
        }
        const int trc = ::secpol_posix_spawnattr_settypeid(
            secpol, &attr, secpol_type, SECPOL_TYPE_NAME);
        if (trc != 0) {
            (void)::posix_spawnattr_destroy(&attr);
            std::fprintf(stderr, "cits-supervisor: secpol type %s failed (%s); refusing spawn\n",
                         secpol_type, std::strerror(trc));
            return -1;
        }
        // Assign target child UID/GID directly at spawn so children NEVER execute as supervisor UID 2001!
        if (child_uid != 0U) {
            if (::posix_spawnattr_setcred(&attr, child_uid, child_gid) != 0) {
                (void)::posix_spawnattr_destroy(&attr);
                std::fprintf(stderr, "cits-supervisor: posix_spawnattr_setcred(%u) failed\n",
                             static_cast<unsigned>(child_uid));
                return -1;
            }
            std::uint32_t xflags = 0U;
            (void)::posix_spawnattr_getxflags(&attr, &xflags);
            (void)::posix_spawnattr_setxflags(&attr, xflags | POSIX_SPAWN_SETCRED);
        }
    }

    pid_t pid = -1;
    const int rc = ::posix_spawn(&pid, path, nullptr, &attr, argv, environ);
    (void)::posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        std::fprintf(stderr, "cits-supervisor: posix_spawn(%s) failed: %s\n",
                     path, std::strerror(rc));
        return -1;
    }
    return pid;
}

bool send_ctl(int ctl_fd,
              SupervisorCtlOp op,
              SupervisorParserEvent ev,
              std::uint32_t epoch,
              std::int32_t last_sig,
              std::uint32_t parser_pid,
              std::uint32_t crash_count,
              std::uint64_t recovery_us,
              SupervisorCtlReply& reply_out) noexcept {
    if (ctl_fd < 0) {
        return false;
    }
    SupervisorCtlRequest req{};
    req.magic = kContractMagic;
    req.version = kContractVersion;
    req.op = static_cast<std::uint8_t>(op);
    req.parser_event = static_cast<std::uint8_t>(ev);
    req.new_epoch = epoch;
    req.last_signal = last_sig;
    req.parser_pid = parser_pid;
    req.crash_count = crash_count;
    req.recovery_us = recovery_us;
    req.reserved0 = 0U;
    stamp_crc(req);

    // Bound synchronous devctl() with QNX kernel TimerTimeout so a wedged advisor can NEVER
    // wedge cits-supervisor!
    std::uint64_t tmo_ns = kDevctlTimeoutNs;
    (void)::TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                         nullptr, &tmo_ns, nullptr);
    const int rc = send_devctl_inout(ctl_fd, kDcmdSupervisor, req, reply_out);
    if (rc != 0) {
        return false;
    }
    return reply_out.magic == kContractMagic &&
           reply_out.version == kContractVersion &&
           verify_crc(reply_out);
}

void kill_and_reap(pid_t& pid) noexcept {
    if (pid <= 0) {
        return;
    }
    (void)::kill(pid, SIGKILL);
    // SIGKILL teardown normally finishes within a millisecond: poll at 1 ms, give up after 400 ms.
    for (int i = 0; i < 400; ++i) {
        int st = 0;
        const pid_t r = ::waitpid(pid, &st, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) {
            pid = -1;
            return;
        }
        ::usleep(1000);
    }
    pid = -1;
}

} // namespace

int main(int argc, char** argv) {
    SupervisorConfig cfg{};
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--bin-dir") == 0 && i + 1 < argc) {
            cfg.bin_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--udp-port") == 0 && i + 1 < argc) {
            cfg.udp_port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--http-port") == 0 && i + 1 < argc) {
            cfg.http_port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--allow-fault-inject") == 0) {
            cfg.allow_fault_inject = true;
        } else if (std::strcmp(argv[i], "--no-telemetry") == 0) {
            cfg.spawn_telemetry = false;
        } else if (std::strcmp(argv[i], "--trust-dir") == 0 && i + 1 < argc) {
            cfg.trust_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--require-signed") == 0) {
            cfg.require_signed = true;
        } else if (std::strcmp(argv[i], "--no-standby") == 0) {
            cfg.warm_standby = false;
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGUSR1, handle_unlock_signal);
    // Keep SIGCHLD default (NEVER SIG_IGN!) so waitpid() captures exact child crash signals.

    Slog2Logger log;
    (void)log.init("cits_supervisor");

    (void)set_realtime_fifo(kSupervisorFifoPrio);

    // Single unified QNX pulse reactor (zero blocking waitpid deadlocks!).
    UniqueChannel ch(::ChannelCreate(_NTO_CHF_FIXED_PRIORITY));
    if (!ch.valid()) {
        std::perror("cits-supervisor: ChannelCreate");
        return 1;
    }
    UniqueConnection self_coid(::ConnectAttach(ND_LOCAL_NODE, 0, ch.get(), _NTO_SIDE_CHANNEL, 0));
    if (!self_coid.valid()) {
        std::perror("cits-supervisor: ConnectAttach");
        return 2;
    }

    // Register kernel process-death notifications on our pulse channel.
    struct sigevent death_ev{};
    SIGEV_PULSE_INIT(&death_ev, self_coid.get(), kSupervisorFifoPrio, kPulseProcDeath, 0);
    if (::MsgRegisterEvent(&death_ev, SYSMGR_COID) != 0) {
        log.warn(20, "MsgRegisterEvent failed (%s); relying on watchdog reap fallback", std::strerror(errno));
    } else if (::procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH, &death_ev) < 0) {
        log.warn(21, "procmgr_event_notify_add failed (%s); relying on watchdog reap fallback", std::strerror(errno));
    }

    // Periodic 20 ms watchdog pulse timer (handles backoff spawns, hang detection, advisor health).
    struct sigevent wd_ev{};
    SIGEV_PULSE_INIT(&wd_ev, self_coid.get(), kSupervisorFifoPrio, kPulseWatchdog, 0);
    timer_t tid{};
    if (::timer_create(CLOCK_MONOTONIC, &wd_ev, &tid) != 0) {
        std::perror("cits-supervisor: timer_create");
        return 3;
    }
    UniqueTimer wd_timer(tid);
    struct itimerspec its{};
    its.it_value.tv_nsec = kWatchdogPeriodNs;
    its.it_interval.tv_nsec = kWatchdogPeriodNs;
    if (::timer_settime(wd_timer.get(), 0, &its, nullptr) != 0) {
        std::perror("cits-supervisor: timer_settime");
        return 4;
    }

    UniqueSecpolFile secpol_file(::secpol_open(nullptr, SECPOL_USE_AS_DEFAULT));

    // When secpol is enforced, drop to dedicated supervisor UID 2001 keeping required abilities.
    if (is_secpol_enforced()) {
        constexpr std::array<unsigned, 8> kSupKeep = {{
            PROCMGR_AID_SPAWN,
            PROCMGR_AID_SPAWN_SETUID,
            PROCMGR_AID_SPAWN_SETGID,
            PROCMGR_AID_SETTYPEID,
            PROCMGR_AID_WAIT,
            PROCMGR_AID_SIGNAL,
            PROCMGR_AID_EVENT,
            PROCMGR_AID_PRIORITY,
        }};
        (void)drop_privileges_and_lock(kUidSupervisor, kUidSupervisor, kSupKeep);
    }

    std::array<char, 256> advisor_path{};
    std::array<char, 256> parser_path{};
    std::array<char, 256> telemetry_path{};
    std::snprintf(advisor_path.data(), advisor_path.size(), "%s/cits-advisor", cfg.bin_dir);
    std::snprintf(parser_path.data(), parser_path.size(), "%s/cits-parser", cfg.bin_dir);
    std::snprintf(telemetry_path.data(), telemetry_path.size(), "%s/cits-telemetry", cfg.bin_dir);

    pid_t advisor_pid = -1;
    pid_t parser_pid = -1;
    pid_t standby_pid = -1;
    pid_t telemetry_pid = -1;
    UniqueFd ctl_fd;

    std::uint32_t advisor_gen = 0U;
    std::uint32_t active_epoch = 0U;
    std::uint32_t total_crashes = 0U;
    std::int32_t  last_signal = 0;
    bool          locked_out = false;
    std::uint64_t lockout_until_ns = 0ULL;
    bool          respawn_pending = false;
    std::uint64_t respawn_not_before_ns = 0ULL;
    std::uint64_t last_crash_ns = 0ULL;
    bool          telemetry_respawn_pending = false;
    std::uint64_t telemetry_not_before_ns = 0ULL;
    bool          advisor_retry_pending = false;
    bool          standby_pending = false;
    std::uint64_t standby_not_before_ns = 0ULL;
    std::uint64_t standby_retry_ns = kStandbyRetryMinNs;
    // Without secpol nothing grants the standby its later setuid(2002), so it then waits as 2002.
    const uid_t   standby_uid = is_secpol_enforced() ? kUidParserStandby : kUidParser;

    std::uint64_t last_advisor_ticks = 0ULL;
    std::uint64_t last_advisor_progress_ns = monotonic_now_ns();
    CrashWindow   crash_win{};

    auto start_advisor = [&]() noexcept -> bool {
        kill_and_reap(parser_pid);
        ctl_fd.reset();
        ++advisor_gen;
        std::array<char, 16> gen_str{};
        std::snprintf(gen_str.data(), gen_str.size(), "%u", advisor_gen);
        char arg0[] = "cits-advisor";
        char arg1[] = "--gen";
        char* av[] = {arg0, arg1, gen_str.data(), nullptr};
        advisor_pid = spawn_with_secpol(secpol_file.get(), "cits_advisor_t",
                                        kUidAdvisor, kUidAdvisor, advisor_path.data(), av);
        if (advisor_pid < 0) {
            advisor_retry_pending = true;
            return false;
        }
        // Wait for /dev/cits/ctl to mount cleanly (O_CLOEXEC prevents leaking ctl_fd into children!).
        for (int i = 0; i < 60; ++i) {
            const int fd = ::open(kPathCtl, O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                ctl_fd.reset(fd);
                last_advisor_ticks = 0ULL;
                last_advisor_progress_ns = monotonic_now_ns();
                advisor_retry_pending = false;
                log.info(22, "cits-advisor ready pid=%d gen=%u", advisor_pid, advisor_gen);
                return true;
            }
            ::usleep(25000);
        }
        // Kill & reap orphan advisor that failed to mount /dev/cits/ctl!
        kill_and_reap(advisor_pid);
        advisor_retry_pending = true;
        return false;
    };

    auto start_telemetry = [&]() noexcept {
        if (!cfg.spawn_telemetry) {
            return;
        }
        std::array<char, 16> port_str{};
        std::snprintf(port_str.data(), port_str.size(), "%u", static_cast<unsigned>(cfg.http_port));
        char arg0[] = "cits-telemetry";
        char arg1[] = "--port";
        char* av[] = {arg0, arg1, port_str.data(), nullptr};
        telemetry_pid = spawn_with_secpol(secpol_file.get(), "cits_telemetry_t",
                                          kUidTelemetry, kUidTelemetry, telemetry_path.data(), av);
    };

    // A standby parser loads OpenSSL and its trust anchors ahead of time, then waits with SIGUSR2
    // blocked from birth for sigqueue(SIGUSR2, epoch); activation skips all of that startup work.
    // It waits as uid 2006, so the live uid-2002 parser can neither signal it nor open its /proc
    // address space to plant code in its own successor; it becomes uid 2002 only once woken.
    auto spawn_parser_process = [&](const char* epoch_str) noexcept -> pid_t {
        std::array<char, 16> port_str{};
        std::snprintf(port_str.data(), port_str.size(), "%u", static_cast<unsigned>(cfg.udp_port));
        char arg0[] = "cits-parser";
        char arg_epoch[] = "--epoch";
        char arg_standby[] = "--standby";
        char arg_port[] = "--port";
        char arg_fi[] = "--allow-fault-inject";
        char arg_trust[] = "--trust-dir";
        char arg_req[] = "--require-signed";
        std::array<char*, 11> av{};
        std::size_t ac = 0U;
        av[ac++] = arg0;
        if (epoch_str != nullptr) {
            av[ac++] = arg_epoch;
            av[ac++] = const_cast<char*>(epoch_str);
        } else {
            av[ac++] = arg_standby;
        }
        av[ac++] = arg_port;
        av[ac++] = port_str.data();
        if (cfg.allow_fault_inject) {
            av[ac++] = arg_fi;
        }
        if (cfg.trust_dir != nullptr) {
            av[ac++] = arg_trust;
            av[ac++] = const_cast<char*>(cfg.trust_dir);
        }
        if (cfg.require_signed) {
            av[ac++] = arg_req;
        }
        av[ac] = nullptr;
        sigset_t wake{};
        (void)::sigemptyset(&wake);
        (void)::sigaddset(&wake, SIGUSR2);
        const uid_t uid = (epoch_str == nullptr) ? standby_uid : kUidParser;
        return spawn_with_secpol(secpol_file.get(), "cits_parser_t", uid, uid,
                                 parser_path.data(), av.data(), kParserRrPrio,
                                 epoch_str == nullptr ? &wake : nullptr);
    };

    // Race-free spawn: synchronously ACK epoch=N+1 at advisor BEFORE posix_spawn(cits-parser)!
    auto spawn_parser_race_free = [&](std::uint64_t /*now_ns*/) noexcept -> bool {
        if (!ctl_fd.valid() || locked_out) {
            return false;
        }
        const std::uint32_t next_epoch = active_epoch + 1U;

        SupervisorCtlReply rep{};
        if (!send_ctl(ctl_fd.get(),
                      SupervisorCtlOp::SetParserStateAndEpoch,
                      SupervisorParserEvent::ParserStarting,
                      next_epoch, last_signal, 0U, total_crashes, 0ULL, rep)) {
            log.error(23, "advisor refused epoch %u ACK; staying degraded", next_epoch);
            return false;
        }
        active_epoch = next_epoch;

        std::array<char, 16> ep_str{};
        std::snprintf(ep_str.data(), ep_str.size(), "%u", active_epoch);

        bool activated = false;
        if (standby_pid > 0) {
            sigval wake{};
            wake.sival_int = static_cast<int>(active_epoch);
            if (::sigqueue(standby_pid, SIGUSR2, wake) == 0) {
                parser_pid = standby_pid;
                standby_pid = -1;
                standby_retry_ns = kStandbyRetryMinNs;
                activated = true;
            } else {
                kill_and_reap(standby_pid);
            }
        }
        if (!activated) {
            parser_pid = spawn_parser_process(ep_str.data());
            if (parser_pid < 0) {
                return false;
            }
        }
        // Refill the standby off the recovery path, on a later watchdog tick (unless a failing
        // standby is already waiting out its retry delay).
        if (cfg.warm_standby && !standby_pending) {
            standby_pending = true;
            standby_not_before_ns = monotonic_now_ns() + kStandbyRefillDelayNs;
        }

        // Measure post-spawn dispatch latency; true end-to-end crash-to-online latency
        // is measured by cits-advisor when the respawned parser sends its first epoch frame.
        const std::uint64_t spawned_ns = monotonic_now_ns();
        std::uint64_t spawn_dispatch_us = 0ULL;
        if (last_crash_ns != 0ULL && spawned_ns >= last_crash_ns) {
            spawn_dispatch_us = (spawned_ns - last_crash_ns) / 1000ULL;
        }

        // Update PID in advisor (same epoch, non-destructive; pass recovery_us=0 so
        // AdvisorEngine's fault-to-first-frame timer records true end-to-end online time).
        (void)send_ctl(ctl_fd.get(),
                       SupervisorCtlOp::SetParserStateAndEpoch,
                       SupervisorParserEvent::ParserStarting,
                       active_epoch, last_signal, static_cast<std::uint32_t>(parser_pid),
                       total_crashes, 0ULL, rep);

        log.info(24, "%s cits-parser pid=%d epoch=%u crashes=%u spawn_dispatch_us=%llu",
                 activated ? "activated standby" : "spawned", parser_pid, active_epoch, total_crashes,
                 static_cast<unsigned long long>(spawn_dispatch_us));
        respawn_pending = false;
        return true;
    };

    auto retry_standby_later = [&](std::uint64_t now_ns) noexcept {
        standby_pending = true;
        standby_not_before_ns = now_ns + standby_retry_ns;
        standby_retry_ns = std::min(standby_retry_ns * 2U, kStandbyRetryMaxNs);
    };

    auto handle_parser_death = [&](int status, bool was_hung_kill, std::uint64_t now_ns) noexcept {
        ++total_crashes;
        last_crash_ns = now_ns;
        // The parser exits with 128+N from its fatal-signal handler (see cits-parser main).
        last_signal = WIFSIGNALED(status) ? WTERMSIG(status)
                    : (WIFEXITED(status) && WEXITSTATUS(status) > 128) ? WEXITSTATUS(status) - 128
                    : (was_hung_kill ? SIGKILL : 0);
        const bool storm = crash_win.record_and_check_storm(now_ns);

        // Immediately advance epoch so any stray message from dead parser is rejected!
        const std::uint32_t fence_epoch = active_epoch + 1U;
        active_epoch = fence_epoch;
        SupervisorCtlReply rep{};

        if (storm) {
            locked_out = true;
            lockout_until_ns = now_ns + kLockoutCooldownNs;
            respawn_pending = false;
            (void)send_ctl(ctl_fd.get(),
                           SupervisorCtlOp::SetParserStateAndEpoch,
                           SupervisorParserEvent::ParserLockedOut,
                           fence_epoch, last_signal, 0U, total_crashes, 0ULL, rep);
            log.crit(25, "CRASH_STORM: >=5 parser faults in 10s; LOCKED_OUT epoch=%u (8s cooldown)", fence_epoch);
            return;
        }

        const auto ev = was_hung_kill ? SupervisorParserEvent::ParserHungKilled
                                      : SupervisorParserEvent::ParserCrashed;
        (void)send_ctl(ctl_fd.get(),
                       SupervisorCtlOp::SetParserStateAndEpoch,
                       ev, fence_epoch, last_signal, 0U, total_crashes, 0ULL, rep);

        const std::uint64_t delay_ns = crash_win.backoff_ns(cfg.fast_first_respawn);
        log.warn(26, "parser exited sig=%d total_crashes=%u fence_epoch=%u backoff_ms=%llu",
                 last_signal, total_crashes, fence_epoch,
                 static_cast<unsigned long long>(delay_ns / 1'000'000ULL));

        if (delay_ns == 0ULL) {
            if (!spawn_parser_race_free(monotonic_now_ns())) {
                respawn_pending = true;
                respawn_not_before_ns = now_ns + 250'000'000ULL;
            }
        } else {
            respawn_pending = true;
            respawn_not_before_ns = now_ns + delay_ns;
        }
    };

    auto reap_children = [&](std::uint64_t now_ns) noexcept {
        int st = 0;
        pid_t dead = 0;
        while ((dead = ::waitpid(-1, &st, WNOHANG)) > 0) {
            if (dead == parser_pid) {
                parser_pid = -1;
                handle_parser_death(st, false, now_ns);
            } else if (dead == standby_pid) {
                standby_pid = -1;
                log.warn(32, "standby cits-parser exited (status=0x%x); next standby in %llu ms", st,
                         static_cast<unsigned long long>(standby_retry_ns / 1'000'000ULL));
                retry_standby_later(now_ns);
            } else if (dead == advisor_pid) {
                advisor_pid = -1;
                log.crit(27, "cits-advisor exited (status=0x%x); restarting advisor + parser", st);
                if (start_advisor() && !locked_out) {
                    if (!spawn_parser_race_free(monotonic_now_ns())) {
                        respawn_pending = true;
                        respawn_not_before_ns = now_ns + 250'000'000ULL;
                    }
                }
            } else if (dead == telemetry_pid) {
                telemetry_pid = -1;
                log.warn(28, "cits-telemetry exited; scheduling 1s backoff respawn");
                telemetry_respawn_pending = true;
                telemetry_not_before_ns = now_ns + 1'000'000'000ULL;
            }
        }
    };

    if (!start_advisor()) {
        std::fprintf(stderr, "cits-supervisor: failed to start cits-advisor\n");
        return 5;
    }
    start_telemetry();
    if (!spawn_parser_race_free(monotonic_now_ns())) {
        std::fprintf(stderr, "cits-supervisor: failed to start cits-parser\n");
        kill_and_reap(advisor_pid);
        kill_and_reap(telemetry_pid);
        return 6;
    }

    std::printf("CITS_SUPERVISOR_READY advisor_pid=%d parser_pid=%d telemetry_pid=%d epoch=%u warm_standby=%d standby_uid=%u\n",
                advisor_pid, parser_pid, telemetry_pid, active_epoch, cfg.warm_standby ? 1 : 0,
                static_cast<unsigned>(standby_uid));
    std::fflush(stdout);

    struct _pulse pulse{};
    while (!g_stop) {
        const rcvid_t rcvid = ::MsgReceivePulse(ch.get(), &pulse, sizeof(pulse), nullptr);
        if (rcvid < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        const std::uint64_t now_ns = monotonic_now_ns();

        if (pulse.code == kPulseProcDeath) {
            reap_children(now_ns);
        } else if (pulse.code == kPulseWatchdog) {
            reap_children(now_ns);

            if (advisor_retry_pending && advisor_pid < 0) {
                if (start_advisor() && !locked_out) {
                    (void)spawn_parser_race_free(now_ns);
                }
            }

            if (telemetry_respawn_pending && now_ns >= telemetry_not_before_ns) {
                telemetry_respawn_pending = false;
                start_telemetry();
            }

            // Cooldown auto-unlock or explicit SIGUSR1 recovery after crash-storm lockout
            if (locked_out && (g_unlock_req != 0 || now_ns >= lockout_until_ns)) {
                g_unlock_req = 0;
                locked_out = false;
                crash_win.count = 0U;
                log.info(31, "lockout cooldown expired / reset; respawning cits-parser cleanly");
                if (!spawn_parser_race_free(now_ns)) {
                    respawn_pending = true;
                    respawn_not_before_ns = now_ns + 250'000'000ULL;
                }
            }

            if (respawn_pending && !locked_out && now_ns >= respawn_not_before_ns) {
                if (!spawn_parser_race_free(now_ns)) {
                    respawn_not_before_ns = now_ns + 250'000'000ULL;
                }
            }

            if (standby_pending && standby_pid < 0 && !locked_out && now_ns >= standby_not_before_ns) {
                standby_pending = false;
                standby_pid = spawn_parser_process(nullptr);
                if (standby_pid < 0) {
                    retry_standby_later(now_ns);
                } else {
                    log.info(33, "spawned standby cits-parser pid=%d", standby_pid);
                }
            }

            // Bounded-timeout poll of advisor health & tick progress.
            SupervisorCtlReply rep{};
            if (ctl_fd.valid()) {
                const bool ctl_ok = send_ctl(ctl_fd.get(), SupervisorCtlOp::QueryAdvisorHealth,
                                             SupervisorParserEvent::ParserStarting, 0U, 0, 0U,
                                             total_crashes, 0ULL, rep);
                if (ctl_ok && rep.tick_count != last_advisor_ticks) {
                    last_advisor_ticks = rep.tick_count;
                    last_advisor_progress_ns = now_ns;
                } else if (now_ns >= last_advisor_progress_ns &&
                           (now_ns - last_advisor_progress_ns) > kAdvisorHangLimitNs) {
                    log.crit(29, "cits-advisor stalled/unresponsive (ticks=%llu); restarting",
                             static_cast<unsigned long long>(last_advisor_ticks));
                    kill_and_reap(advisor_pid);
                    if (start_advisor() && !locked_out) {
                        (void)spawn_parser_race_free(monotonic_now_ns());
                    }
                    continue;
                }

                // If advisor's 250ms heartbeat watchdog flagged parser hung -> SIGKILL & recover!
                if (ctl_ok && rep.parser_hung_flag != 0U && parser_pid > 0 && !locked_out) {
                    const pid_t hung_pid = parser_pid;
                    const std::uint64_t kill_ns = monotonic_now_ns();
                    kill_and_reap(parser_pid);
                    const std::uint64_t reaped_ns = monotonic_now_ns();
                    log.warn(30, "advisor flagged hung parser pid=%d; SIGKILL reaped in %llu us", hung_pid,
                             static_cast<unsigned long long>((reaped_ns - kill_ns) / 1000ULL));
                    handle_parser_death(SIGKILL, true, reaped_ns);
                }
            }
        }
    }

    kill_and_reap(standby_pid);
    kill_and_reap(parser_pid);
    kill_and_reap(telemetry_pid);
    kill_and_reap(advisor_pid);
    return 0;
}
