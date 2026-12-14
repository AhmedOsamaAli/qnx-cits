#pragma once

#include "cits/ipc_contract.hpp"
#include "cits/result.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

#ifdef __QNX__
#include <devctl.h>
#include <secpol/secpol.h>
#include <sys/neutrino.h>
#include <sys/slog2.h>
#include <time.h>
#include <unistd.h>
#endif

namespace cits::qnx {

// Dedicated non-root UIDs/GIDs matching secpol/cits.secpol.
inline constexpr uid_t kUidSupervisor = 2001U;
inline constexpr uid_t kUidParser     = 2002U;
inline constexpr uid_t kUidAdvisor    = 2003U;
inline constexpr uid_t kUidTelemetry  = 2004U;
inline constexpr uid_t kUidEgoSim     = 2005U;
// Warm-standby parser identity until it is woken (then setuid 2002), so the live parser cannot
// signal it or open its /proc address space.
inline constexpr uid_t kUidParserStandby = 2006U;

inline constexpr const char* kPathState    = "/dev/cits/state";
inline constexpr const char* kPathStations = "/dev/cits/stations";
inline constexpr const char* kPathMetrics  = "/dev/cits/metrics";
inline constexpr const char* kPathIngest   = "/dev/cits/ingest";
inline constexpr const char* kPathCtl      = "/dev/cits/ctl";
inline constexpr const char* kPathEgo      = "/dev/cits/ego";

[[nodiscard]] std::uint64_t monotonic_now_ns() noexcept;

// Move-only RAII wrapper for POSIX file descriptors.
class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }
    ~UniqueFd() noexcept { reset(); }

    void reset(int new_fd = -1) noexcept;
    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] int release() noexcept {
        const int f = fd_;
        fd_ = -1;
        return f;
    }

private:
    int fd_{-1};
};

#ifdef __QNX__

class UniqueChannel {
public:
    UniqueChannel() noexcept = default;
    explicit UniqueChannel(int chid) noexcept : chid_(chid) {}
    UniqueChannel(const UniqueChannel&) = delete;
    UniqueChannel& operator=(const UniqueChannel&) = delete;
    UniqueChannel(UniqueChannel&& o) noexcept : chid_(o.chid_) { o.chid_ = -1; }
    UniqueChannel& operator=(UniqueChannel&& o) noexcept {
        if (this != &o) {
            reset();
            chid_ = o.chid_;
            o.chid_ = -1;
        }
        return *this;
    }
    ~UniqueChannel() noexcept { reset(); }

    void reset() noexcept;
    [[nodiscard]] int get() const noexcept { return chid_; }
    [[nodiscard]] bool valid() const noexcept { return chid_ >= 0; }

private:
    int chid_{-1};
};

class UniqueConnection {
public:
    UniqueConnection() noexcept = default;
    explicit UniqueConnection(int coid) noexcept : coid_(coid) {}
    UniqueConnection(const UniqueConnection&) = delete;
    UniqueConnection& operator=(const UniqueConnection&) = delete;
    UniqueConnection(UniqueConnection&& o) noexcept : coid_(o.coid_) { o.coid_ = -1; }
    UniqueConnection& operator=(UniqueConnection&& o) noexcept {
        if (this != &o) {
            reset();
            coid_ = o.coid_;
            o.coid_ = -1;
        }
        return *this;
    }
    ~UniqueConnection() noexcept { reset(); }

    void reset() noexcept;
    [[nodiscard]] int get() const noexcept { return coid_; }
    [[nodiscard]] bool valid() const noexcept { return coid_ >= 0; }

private:
    int coid_{-1};
};

class UniqueTimer {
public:
    UniqueTimer() noexcept = default;
    explicit UniqueTimer(timer_t id) noexcept : id_(id), valid_(true) {}
    UniqueTimer(const UniqueTimer&) = delete;
    UniqueTimer& operator=(const UniqueTimer&) = delete;
    UniqueTimer(UniqueTimer&& o) noexcept : id_(o.id_), valid_(o.valid_) { o.valid_ = false; }
    UniqueTimer& operator=(UniqueTimer&& o) noexcept {
        if (this != &o) {
            reset();
            id_ = o.id_;
            valid_ = o.valid_;
            o.valid_ = false;
        }
        return *this;
    }
    ~UniqueTimer() noexcept { reset(); }

    void reset() noexcept;
    [[nodiscard]] timer_t get() const noexcept { return id_; }
    [[nodiscard]] bool valid() const noexcept { return valid_; }

private:
    timer_t id_{};
    bool valid_{false};
};

class UniqueSecpolFile {
public:
    UniqueSecpolFile() noexcept = default;
    explicit UniqueSecpolFile(secpol_file_t* h) noexcept : h_(h) {}
    UniqueSecpolFile(const UniqueSecpolFile&) = delete;
    UniqueSecpolFile& operator=(const UniqueSecpolFile&) = delete;
    UniqueSecpolFile(UniqueSecpolFile&& o) noexcept : h_(o.h_) { o.h_ = nullptr; }
    UniqueSecpolFile& operator=(UniqueSecpolFile&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            o.h_ = nullptr;
        }
        return *this;
    }
    ~UniqueSecpolFile() noexcept { reset(); }

    void reset() noexcept;
    [[nodiscard]] secpol_file_t* get() const noexcept { return h_; }
    [[nodiscard]] bool valid() const noexcept { return h_ != nullptr; }

private:
    secpol_file_t* h_{nullptr};
};

class Slog2Logger {
public:
    bool init(const char* buffer_set_name, std::uint16_t buffer_id = 100U) noexcept;
    void info(std::uint16_t code, const char* fmt, ...) const noexcept __attribute__((format(printf, 3, 4)));
    void warn(std::uint16_t code, const char* fmt, ...) const noexcept __attribute__((format(printf, 3, 4)));
    void error(std::uint16_t code, const char* fmt, ...) const noexcept __attribute__((format(printf, 3, 4)));
    void crit(std::uint16_t code, const char* fmt, ...) const noexcept __attribute__((format(printf, 3, 4)));

private:
    slog2_buffer_t handle_{nullptr};
};

// Strict privilege-drop sequence:
// 1. Grant only listed abilities in PROCMGR_ADN_NONROOT and lock out everything else.
// 2. Call setgid() then setuid() when currently root.
[[nodiscard]] bool drop_privileges_and_lock(uid_t uid, gid_t gid,
                                            std::span<const unsigned> keep_nonroot_abilities) noexcept;

// Permanently denies and locks PROCMGR_AID_PATHSPACE after all resmgr nodes are attached.
[[nodiscard]] bool lock_out_pathspace() noexcept;

// Sets SCHED_FIFO priority (requires PROCMGR_AID_PRIORITY if above default).
[[nodiscard]] bool set_realtime_fifo(int priority) noexcept;

// Queries whether a compiled kernel security policy is active on procnto.
[[nodiscard]] bool is_secpol_enforced(std::uint32_t* policy_id_out = nullptr) noexcept;

// Type-safe QNX devctl helpers.
template <typename Req>
[[nodiscard]] int send_devctl_in(int fd, int dcmd, const Req& req, int* dev_info = nullptr) noexcept {
    Req copy = req;
    return ::devctl(fd, dcmd, &copy, sizeof(copy), dev_info);
}

template <typename Req, typename Rep>
[[nodiscard]] int send_devctl_inout(int fd, int dcmd, const Req& req, Rep& rep, int* dev_info = nullptr) noexcept {
    static_assert(sizeof(Req) >= sizeof(Rep), "devctl inout buffer uses larger of Req/Rep");
    alignas(8) unsigned char buf[sizeof(Req)]{};
    std::memcpy(buf, &req, sizeof(Req));
    const int rc = ::devctl(fd, dcmd, buf, sizeof(buf), dev_info);
    if (rc == 0) {
        std::memcpy(&rep, buf, sizeof(Rep));
    }
    return rc;
}

#endif // __QNX__

} // namespace cits::qnx
