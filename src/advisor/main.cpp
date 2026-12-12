#include "cits/advisor_fsm.hpp"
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
#include <secpol/secpol.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/netmgr.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/resmgr.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

namespace {

using namespace cits;
using namespace cits::ipc;
using namespace cits::qnx;

inline constexpr std::int8_t  kPulseTick50Hz   = _PULSE_CODE_MINAVAIL;
inline constexpr std::int64_t kTickPeriodNs    = 20'000'000LL; // 50 Hz
inline constexpr int          kAdvisorFifoPrio = 30;

enum class NodeKind : std::uint8_t {
    State = 0,
    Stations,
    Metrics,
    Ingest,
    Ctl,
    Ego,
};

struct CitsNodeAttr {
    iofunc_attr_t attr;
    NodeKind      kind;
};

struct AdvisorRuntime {
    AdvisorEngine engine{1U};
    Slog2Logger   log{};
    bool          strict_uid_check{true};
    bool          secpol_active{false};
    std::uint64_t last_tick_ns{0ULL};
    std::array<char, 2048>  state_json{};
    std::size_t             state_json_len{0U};
    std::array<char, 16384> stations_json{};
    std::size_t             stations_json_len{0U};
    std::array<char, 1024>  metrics_json{};
    std::size_t            metrics_json_len{0U};
    iofunc_mount_t         mount{};
    std::array<CitsNodeAttr, 6> nodes{};
};

AdvisorRuntime g_rt;
volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

void refresh_json_snapshots(std::uint64_t now_ns) noexcept {
    g_rt.state_json_len = g_rt.engine.format_state_json(g_rt.state_json, now_ns);
    g_rt.stations_json_len = g_rt.engine.format_stations_json(g_rt.stations_json, now_ns);
    g_rt.metrics_json_len = g_rt.engine.format_metrics_json(g_rt.metrics_json);
}

int io_read_handler(resmgr_context_t* ctp, io_read_t* msg, RESMGR_OCB_T* ocb) noexcept {
    const int status = iofunc_read_verify(ctp, msg, ocb, nullptr);
    if (status != EOK) {
        return status;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    const auto* node = reinterpret_cast<const CitsNodeAttr*>(ocb->attr);
    const char* src = nullptr;
    std::size_t total_len = 0U;
    switch (node->kind) {
        case NodeKind::State:
            src = g_rt.state_json.data();
            total_len = g_rt.state_json_len;
            break;
        case NodeKind::Stations:
            src = g_rt.stations_json.data();
            total_len = g_rt.stations_json_len;
            break;
        case NodeKind::Metrics:
            src = g_rt.metrics_json.data();
            total_len = g_rt.metrics_json_len;
            break;
        default:
            return EACCES;
    }

    const std::size_t offset = (ocb->offset >= 0) ? static_cast<std::size_t>(ocb->offset) : total_len;
    const std::size_t avail = (offset < total_len) ? (total_len - offset) : 0U;
    const std::size_t nbytes = (msg->i.nbytes < avail) ? static_cast<std::size_t>(msg->i.nbytes) : avail;

    if (nbytes > 0U) {
        SETIOV(ctp->iov, const_cast<char*>(src + offset), nbytes);
        _IO_SET_READ_NBYTES(ctp, static_cast<std::int64_t>(nbytes));
        ocb->offset += static_cast<off_t>(nbytes);
        return _RESMGR_NPARTS(1);
    }
    _IO_SET_READ_NBYTES(ctp, 0);
    return _RESMGR_NPARTS(0);
}

int check_client_uid(resmgr_context_t* ctp, uid_t expected_uid, bool allow_root) noexcept {
    // Zero-allocation stack-resident QNX kernel credential check (no heap alloc on hot path!).
    struct _client_info info{};
    if (::ConnectClientInfo(ctp->info.scoid, &info, 0) != 0) {
        return EACCES;
    }
    const uid_t euid = info.cred.euid;
    if (euid == expected_uid) {
        return EOK;
    }
    if (allow_root && euid == 0U) {
        return EOK;
    }
    return EPERM;
}

int io_ro_metadata_deny(resmgr_context_t*, io_chmod_t*, RESMGR_OCB_T*) noexcept {
    return EROFS;
}
int io_chown_deny(resmgr_context_t*, io_chown_t*, RESMGR_OCB_T*) noexcept {
    return EROFS;
}
int io_utime_deny(resmgr_context_t*, io_utime_t*, RESMGR_OCB_T*) noexcept {
    return EROFS;
}
int io_acl_deny(resmgr_context_t*, io_acl_t*, RESMGR_OCB_T*) noexcept {
    return EROFS;
}

int io_devctl_handler(resmgr_context_t* ctp, io_devctl_t* msg, RESMGR_OCB_T* ocb) noexcept {
    const int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) {
        return status;
    }

    const auto* node = reinterpret_cast<const CitsNodeAttr*>(ocb->attr);
    const int dcmd = msg->i.dcmd;
    const std::size_t nbytes = static_cast<std::size_t>(msg->i.nbytes);
    // Validate actual received IPC message size before trusting client-supplied nbytes!
    const std::size_t recv_size = (ctp->size > 0) ? static_cast<std::size_t>(ctp->size) : 0U;
    if (recv_size < sizeof(msg->i) || (recv_size - sizeof(msg->i)) < nbytes) {
        return EINVAL;
    }
    void* data_ptr = _DEVCTL_DATA(msg->i);
    const std::uint64_t now_ns = monotonic_now_ns();

    if (node->kind == NodeKind::Ingest && dcmd == kDcmdIngestEvent) {
        if ((ocb->ioflag & _IO_FLAG_WR) == 0) {
            return EACCES;
        }
        if (g_rt.strict_uid_check) {
            const int auth = check_client_uid(ctp, kUidParser, !g_rt.secpol_active);
            if (auth != EOK) {
                return auth;
            }
        }
        if (nbytes != sizeof(CitsEventEnvelope)) {
            return EINVAL;
        }
        const auto raw = std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(data_ptr), nbytes);
        const auto res = g_rt.engine.on_ingest(raw, now_ns);
        std::memset(&msg->o, 0, sizeof(msg->o));
        if (!res) {
            if (res.error() == Err::RateLimited) {
                return EBUSY;
            }
            return EINVAL;
        }
        // Only rebuild JSON snapshots on accepted ingests (flood rejects cost O(1)!).
        refresh_json_snapshots(now_ns);
        msg->o.ret_val = 0;
        return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
    }

    if (node->kind == NodeKind::Ego && dcmd == kDcmdSetEgoPose) {
        if ((ocb->ioflag & _IO_FLAG_WR) == 0) {
            return EACCES;
        }
        if (g_rt.strict_uid_check) {
            const int auth = check_client_uid(ctp, kUidEgoSim, true);
            if (auth != EOK) {
                return auth;
            }
        }
        if (nbytes != sizeof(EgoPoseUpdate)) {
            return EINVAL;
        }
        const auto raw = std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(data_ptr), nbytes);
        const auto res = g_rt.engine.on_ego_pose(raw, now_ns);
        if (!res) {
            return EINVAL;
        }
        refresh_json_snapshots(now_ns);
        std::memset(&msg->o, 0, sizeof(msg->o));
        msg->o.ret_val = 0;
        return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
    }

    if (node->kind == NodeKind::Ctl && dcmd == kDcmdSupervisor) {
        if ((ocb->ioflag & (_IO_FLAG_RD | _IO_FLAG_WR)) != (_IO_FLAG_RD | _IO_FLAG_WR)) {
            return EACCES;
        }
        if (g_rt.strict_uid_check) {
            const int auth = check_client_uid(ctp, kUidSupervisor, !g_rt.secpol_active);
            if (auth != EOK) {
                return auth;
            }
        }
        if (nbytes != sizeof(SupervisorCtlRequest)) {
            return EINVAL;
        }
        const auto raw = std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(data_ptr), nbytes);
        const auto res = g_rt.engine.on_supervisor_ctl(raw, now_ns);
        refresh_json_snapshots(now_ns);
        if (!res) {
            return EINVAL;
        }
        std::memset(&msg->o, 0, sizeof(msg->o));
        msg->o.ret_val = 0;
        msg->o.nbytes = sizeof(SupervisorCtlReply);
        std::memcpy(data_ptr, &res.value(), sizeof(SupervisorCtlReply));
        return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(SupervisorCtlReply));
    }

    return ENOTTY;
}

int pulse_50hz_handler(message_context_t*, int, unsigned, void*) noexcept {
    const std::uint64_t now_ns = monotonic_now_ns();
    std::uint64_t jitter_us = 0ULL;
    if (g_rt.last_tick_ns != 0ULL && now_ns >= g_rt.last_tick_ns) {
        const std::uint64_t dt_ns = now_ns - g_rt.last_tick_ns;
        const std::uint64_t target = static_cast<std::uint64_t>(kTickPeriodNs);
        const std::uint64_t diff = (dt_ns > target) ? (dt_ns - target) : (target - dt_ns);
        jitter_us = diff / 1000ULL;
    }
    g_rt.last_tick_ns = now_ns;
    g_rt.engine.on_tick_50hz(now_ns, jitter_us);
    refresh_json_snapshots(now_ns);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::uint32_t advisor_gen = 1U;
    bool self_probe_secpol = false;
    bool probe_impostor = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--gen") == 0 && i + 1 < argc) {
            advisor_gen = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--self-probe-secpol") == 0) {
            self_probe_secpol = true;
        } else if (std::strcmp(argv[i], "--probe-impostor") == 0) {
            probe_impostor = true;
        } else if (std::strcmp(argv[i], "--relaxed-uid") == 0) {
            g_rt.strict_uid_check = false;
        }
    }

    if (probe_impostor) {
        dispatch_t* dpp = ::dispatch_create();
        resmgr_connect_funcs_t cf{};
        resmgr_io_funcs_t iof{};
        iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
        iofunc_attr_t attr{};
        iofunc_attr_init(&attr, S_IFCHR | 0220, nullptr, nullptr);
        resmgr_attr_t ra{};
        const int id = (dpp != nullptr)
            ? ::resmgr_attach(dpp, &ra, kPathIngest, _FTYPE_ANY, 0, &cf, &iof, &attr)
            : -1;
        const int err = (id < 0) ? errno : 0;
        std::printf("IMPOSTOR_ATTACH_PROBE uid=%u secpol=%d path=%s rc=%d errno=%d (%s)\n",
                    static_cast<unsigned>(::geteuid()), is_secpol_enforced() ? 1 : 0,
                    kPathIngest, id, err, std::strerror(err));
        std::fflush(stdout);
        return (id < 0) ? 0 : 1;
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);

    g_rt.engine = AdvisorEngine(advisor_gen);
    (void)g_rt.log.init("cits_advisor");

    std::uint32_t policy_id = 0U;
    g_rt.secpol_active = is_secpol_enforced(&policy_id);
    g_rt.engine.set_policy_id(policy_id);
    g_rt.log.info(1, "cits-advisor starting gen=%u secpol=%d policy_id=0x%x uid=%u",
                  advisor_gen, g_rt.secpol_active ? 1 : 0, policy_id,
                  static_cast<unsigned>(::geteuid()));

    // Create channel explicitly with exact verified flags (FIXED_PRIORITY | DISCONNECT | UNBLOCK).
    const unsigned ch_flags = _NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK;
    const int chid = ::ChannelCreate(ch_flags);
    if (chid < 0) {
        std::perror("ChannelCreate");
        return 1;
    }

    dispatch_t* dpp = ::dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (dpp == nullptr) {
        std::perror("dispatch_create_channel");
        ::ChannelDestroy(chid);
        return 1;
    }

    resmgr_connect_funcs_t connect_funcs{};
    resmgr_io_funcs_t io_funcs{};
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read_handler;
    io_funcs.devctl = io_devctl_handler;
    // Block all runtime metadata/ACL mutations (prevents fchmod(0000) & iofunc_acl heap allocs!).
    io_funcs.chmod = io_ro_metadata_deny;
    io_funcs.chown = io_chown_deny;
    io_funcs.utime = io_utime_deny;
    io_funcs.acl = io_acl_deny;

    // Enable ACL support on mount so secpol_resmgr_attach() can install policy ACLs.
    std::memset(&g_rt.mount, 0, sizeof(g_rt.mount));
    g_rt.mount.conf = IOFUNC_PC_ACL;

    resmgr_attr_t rattr{};
    rattr.nparts_max = 2;
    rattr.msg_max_size = 2048;

    UniqueSecpolFile secpol_file(::secpol_open(nullptr, SECPOL_USE_AS_DEFAULT));

    struct NodeSpec {
        const char* path;
        NodeKind    kind;
        mode_t      mode;
        uid_t       owner_uid;
    };
    constexpr std::array<NodeSpec, 6> kSpecs = {{
        {kPathState,    NodeKind::State,    S_IFCHR | 0444, kUidAdvisor},
        {kPathStations, NodeKind::Stations, S_IFCHR | 0444, kUidAdvisor},
        {kPathMetrics,  NodeKind::Metrics,  S_IFCHR | 0444, kUidAdvisor},
        {kPathIngest,   NodeKind::Ingest,   S_IFCHR | 0220, kUidAdvisor},
        {kPathCtl,      NodeKind::Ctl,      S_IFCHR | 0660, kUidAdvisor},
        {kPathEgo,      NodeKind::Ego,      S_IFCHR | 0220, kUidAdvisor},
    }};

    for (std::size_t i = 0; i < kSpecs.size(); ++i) {
        iofunc_attr_init(&g_rt.nodes[i].attr, kSpecs[i].mode, nullptr, nullptr);
        g_rt.nodes[i].attr.mount = &g_rt.mount;
        g_rt.nodes[i].attr.uid = kSpecs[i].owner_uid;
        g_rt.nodes[i].attr.gid = kSpecs[i].owner_uid;
        g_rt.nodes[i].kind = kSpecs[i].kind;

        bool perms_set = false;
        const int id = ::secpol_resmgr_attach(
            secpol_file.get(), dpp, &rattr, kSpecs[i].path, _FTYPE_ANY, 0,
            &connect_funcs, &io_funcs, &g_rt.nodes[i].attr, &perms_set);
        if (id < 0) {
            std::fprintf(stderr, "secpol_resmgr_attach(%s) failed: %s\n",
                         kSpecs[i].path, std::strerror(errno));
            return 2;
        }
        g_rt.log.info(2, "attached %s id=%d perms_set=%d", kSpecs[i].path, id, perms_set ? 1 : 0);
    }
    secpol_file.reset();

    // Attach 50 Hz internal pulse BEFORE dispatch_context_alloc().
    if (::pulse_attach(dpp, 0, kPulseTick50Hz, pulse_50hz_handler, nullptr) < 0) {
        std::perror("pulse_attach");
        return 3;
    }

    // Create self-connection & periodic 50 Hz CLOCK_MONOTONIC kernel timer.
    UniqueConnection self_coid(::ConnectAttach(ND_LOCAL_NODE, 0, chid, _NTO_SIDE_CHANNEL, 0));
    if (!self_coid.valid()) {
        std::perror("ConnectAttach");
        return 4;
    }

    struct sigevent sev{};
    SIGEV_PULSE_INIT(&sev, self_coid.get(), kAdvisorFifoPrio, kPulseTick50Hz, 0);
    timer_t tid{};
    if (::timer_create(CLOCK_MONOTONIC, &sev, &tid) != 0) {
        std::perror("timer_create");
        return 5;
    }
    UniqueTimer tick_timer(tid);

    struct itimerspec its{};
    its.it_value.tv_nsec = kTickPeriodNs;
    its.it_interval.tv_nsec = kTickPeriodNs;
    if (::timer_settime(tick_timer.get(), 0, &its, nullptr) != 0) {
        std::perror("timer_settime");
        return 6;
    }

    // Raise to SCHED_FIFO 30, drop root to UID 2003, and transition to locked runtime secpol type
    // cits_advisor_t__run (permanently shedding pathspace, public_channel, prot_exec, map_fixed!).
    (void)set_realtime_fifo(kAdvisorFifoPrio);
    (void)lock_out_pathspace();
    constexpr std::array<unsigned, 1> kKeepAdvisor = {{PROCMGR_AID_PRIORITY}};
    if (!drop_privileges_and_lock(kUidAdvisor, kUidAdvisor, kKeepAdvisor) &&
        ::geteuid() != kUidAdvisor) {
        g_rt.log.crit(3, "fatal: failed to drop privileges to uid=%u", static_cast<unsigned>(kUidAdvisor));
        return 8;
    }
    if (g_rt.secpol_active && ::secpol_transition_type(nullptr, "run", 0) != 0) {
        g_rt.log.crit(5, "fatal: secpol run-type transition failed: %s", std::strerror(errno));
        return 9;
    }

    refresh_json_snapshots(monotonic_now_ns());

    if (self_probe_secpol) {
        const int sfd = ::socket(AF_INET, SOCK_DGRAM, 0);
        const int err = (sfd < 0) ? errno : 0;
        if (sfd >= 0) {
            ::close(sfd);
        }
        std::printf("ADVISOR_SECPOL_PROBE uid=%u secpol=%d socket_rc=%d errno=%d (%s)\n",
                    static_cast<unsigned>(::geteuid()), g_rt.secpol_active ? 1 : 0,
                    sfd, err, std::strerror(err));
        std::fflush(stdout);
        return 0;
    }

    dispatch_context_t* ctp = ::dispatch_context_alloc(dpp);
    if (ctp == nullptr) {
        std::perror("dispatch_context_alloc");
        return 7;
    }

    g_rt.log.info(4, "cits-advisor entering 50Hz dispatch reactor uid=%u",
                  static_cast<unsigned>(::geteuid()));

    while (!g_stop) {
        dispatch_context_t* next = ::dispatch_block(ctp);
        if (next == nullptr) {
            if (errno == EINTR) {
                continue; // Keep original ctp intact on EINTR!
            }
            break;
        }
        ctp = next;
        (void)::dispatch_handler(ctp);
    }

    ::dispatch_context_free(ctp);
    return 0;
}
