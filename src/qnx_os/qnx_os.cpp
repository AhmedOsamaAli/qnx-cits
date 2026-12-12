#include "cits/qnx_os.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <time.h>
#include <unistd.h>

#ifdef __QNX__
#include <pthread.h>
#include <sched.h>
#include <sys/procmgr.h>
#endif

namespace cits::qnx {

std::uint64_t monotonic_now_ns() noexcept {
    struct timespec ts{};
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0ULL;
    }
    return (static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL) +
           static_cast<std::uint64_t>(ts.tv_nsec);
}

void UniqueFd::reset(int new_fd) noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
    }
    fd_ = new_fd;
}

#ifdef __QNX__

void UniqueChannel::reset() noexcept {
    if (chid_ >= 0) {
        ::ChannelDestroy(chid_);
        chid_ = -1;
    }
}

void UniqueConnection::reset() noexcept {
    if (coid_ >= 0) {
        ::ConnectDetach(coid_);
        coid_ = -1;
    }
}

void UniqueTimer::reset() noexcept {
    if (valid_) {
        ::timer_delete(id_);
        valid_ = false;
    }
}

void UniqueSecpolFile::reset() noexcept {
    if (h_ != nullptr) {
        ::secpol_close(h_);
        h_ = nullptr;
    }
}

bool Slog2Logger::init(const char* buffer_set_name, std::uint16_t buffer_id) noexcept {
    slog2_buffer_set_config_t cfg{};
    cfg.num_buffers = 1;
    cfg.buffer_set_name = buffer_set_name;
    cfg.verbosity_level = SLOG2_INFO;
    cfg.buffer_config[0].buffer_name = "main";
    cfg.buffer_config[0].num_pages = 2; // 8 KiB
    const int rc = ::slog2_register(&cfg, &handle_, SLOG2_LIMIT_RETRIES);
    (void)buffer_id;
    return rc == 0;
}

void Slog2Logger::info(std::uint16_t code, const char* fmt, ...) const noexcept {
    if (handle_ == nullptr) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    ::vslog2f(handle_, code, SLOG2_INFO, fmt, ap);
    va_end(ap);
}

void Slog2Logger::warn(std::uint16_t code, const char* fmt, ...) const noexcept {
    if (handle_ == nullptr) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    ::vslog2f(handle_, code, SLOG2_WARNING, fmt, ap);
    va_end(ap);
}

void Slog2Logger::error(std::uint16_t code, const char* fmt, ...) const noexcept {
    if (handle_ == nullptr) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    ::vslog2f(handle_, code, SLOG2_ERROR, fmt, ap);
    va_end(ap);
}

void Slog2Logger::crit(std::uint16_t code, const char* fmt, ...) const noexcept {
    if (handle_ == nullptr) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    ::vslog2f(handle_, code, SLOG2_CRITICAL, fmt, ap);
    va_end(ap);
}

bool drop_privileges_and_lock(uid_t uid, gid_t gid,
                              std::span<const unsigned> keep_nonroot_abilities) noexcept {
    auto is_kept = [&](unsigned aid) noexcept {
        for (const unsigned k : keep_nonroot_abilities) {
            if (k == aid) {
                return true;
            }
        }
        return false;
    };

    // 1. Configure minimal non-root abilities BEFORE changing UID/GID!
    if (::geteuid() == 0U) {
        for (const unsigned aid : keep_nonroot_abilities) {
            if (::procmgr_ability(0,
                    PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | aid,
                    PROCMGR_AID_EOL) != 0 && errno != EPERM) {
                return false;
            }
        }

        // Deny & lock dangerous abilities unless explicitly required by this role.
        constexpr unsigned kDenyList[] = {
            PROCMGR_AID_SPAWN,
            PROCMGR_AID_FORK,
            PROCMGR_AID_REBOOT,
            PROCMGR_AID_POWER,
            PROCMGR_AID_XPROCESS_DEBUG,
            PROCMGR_AID_XPROCESS_MEM_READ,
            PROCMGR_AID_SETTYPEID,
            PROCMGR_AID_CONNECTION,
        };
        for (const unsigned aid : kDenyList) {
            if (!is_kept(aid)) {
                (void)::procmgr_ability(0,
                    PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | aid,
                    PROCMGR_AID_EOL);
            }
        }
    }

    // 2. Clear inherited supplementary groups when dropping from root, then switch GID -> UID.
    if (::geteuid() == 0U) {
        (void)::setgroups(0, nullptr);
    }
    if (::getegid() != gid) {
        if (::setgid(gid) != 0) {
            return false;
        }
    }
    if (::geteuid() != uid) {
        if (::setuid(uid) != 0) {
            return false;
        }
    }
    return ::geteuid() == uid && ::getegid() == gid;
}

bool lock_out_pathspace() noexcept {
    const int rc = ::procmgr_ability(0,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PATHSPACE,
        PROCMGR_AID_EOL);
    return (rc == 0) || (errno == EPERM);
}

bool set_realtime_fifo(int priority) noexcept {
    struct sched_param sp{};
    sp.sched_priority = priority;
    return ::pthread_setschedparam(::pthread_self(), SCHED_FIFO, &sp) == 0;
}

bool is_secpol_enforced(std::uint32_t* policy_id_out) noexcept {
    std::uint32_t id = 0U;
    const int rc = ::secpol_get_policy_id(&id);
    if (policy_id_out != nullptr) {
        *policy_id_out = (rc == 0) ? id : 0U;
    }
    // The call succeeds without a policy too; secpol.h defines policy ID 0 as "no policy".
    return (rc == 0) && (id != 0U);
}

#endif // __QNX__

} // namespace cits::qnx
