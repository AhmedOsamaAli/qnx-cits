#pragma once

#include "cits/crc32c.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

#ifdef __QNX__
#include <devctl.h>
#endif

namespace cits::ipc {

inline constexpr std::uint32_t kContractMagic   = 0x43495453U; // "CITS"
inline constexpr std::uint16_t kContractVersion = 2U;

// Exact ETSI ITS EN 302 637-2 / 637-3 unavailable sentinel constants.
inline constexpr std::int32_t kEtsiLatUnavailable       = 900000001;
inline constexpr std::int32_t kEtsiLonUnavailable       = 1800000001;
inline constexpr std::int32_t kEtsiSpeedUnavailable     = 16383;
inline constexpr std::int32_t kEtsiHeadingUnavailable   = 3601;
inline constexpr std::int32_t kEtsiHeadingInvalid3600   = 3600;
inline constexpr std::int32_t kEtsiLongAccelUnavailable = 161;

// Physical/protocol validity limits after ETSI integer scaling.
inline constexpr std::int32_t  kMinLat1e7             = -900000000;
inline constexpr std::int32_t  kMaxLat1e7             =  900000000;
inline constexpr std::int32_t  kMinLon1e7             = -1800000000;
inline constexpr std::int32_t  kMaxLon1e7             =  1800000000;
inline constexpr std::int32_t  kMaxPlausibleSpeedCmps = 11000;  // 110 m/s = 396 km/h
inline constexpr std::int32_t  kMaxHeadingCdeg        = 35990;  // 359.9 deg * 10
inline constexpr std::int32_t  kMinAccelCmps2         = -1600;  // -16.0 m/s^2
inline constexpr std::int32_t  kMaxAccelCmps2         =  1600;  // +16.0 m/s^2
inline constexpr std::uint32_t kMaxDenmValiditySec    = 86400U; // ETSI EN 302 637-3 max
inline constexpr std::uint32_t kDefaultDenmValidSec   = 600U;   // ETSI default when omitted

enum class MsgKind : std::uint8_t {
    CamEvent        = 1,
    DenmEvent       = 2,
    ParserHeartbeat = 3,
};

enum class SigStatus : std::uint8_t {
    UnsignedTestProfile = 0, // Explicitly disclosed unsigned ETSI test mode
    ParserClaimedValid  = 1, // OpenSSL check inside untrusted parser (NOT advisor-authenticated)
    Invalid             = 2, // Must be dropped by parser AND rejected by advisor
    UnknownCert         = 3,
};

enum FieldValidBits : std::uint16_t {
    kValidNone        = 0U,
    kValidPosition    = 1U << 0,
    kValidSpeed       = 1U << 1,
    kValidHeading     = 1U << 2,
    kValidLongAccel   = 1U << 3,
    kValidSpecialRole = 1U << 4,
    kValidDenmAction  = 1U << 5,
    kValidAllKnown    = (1U << 6) - 1U,
};

namespace etsi_station {
inline constexpr std::uint8_t kUnknown        = 0;
inline constexpr std::uint8_t kPedestrian     = 1;
inline constexpr std::uint8_t kCyclist        = 2;
inline constexpr std::uint8_t kMoped          = 3;
inline constexpr std::uint8_t kMotorcycle     = 4;
inline constexpr std::uint8_t kPassengerCar   = 5;
inline constexpr std::uint8_t kBus            = 6;
inline constexpr std::uint8_t kLightTruck     = 7;
inline constexpr std::uint8_t kHeavyTruck     = 8;
inline constexpr std::uint8_t kTrailer        = 9;
inline constexpr std::uint8_t kSpecialVehicle = 10;
inline constexpr std::uint8_t kTram           = 11;
inline constexpr std::uint8_t kRoadSideUnit   = 15;
} // namespace etsi_station

// Derived from CAM SpecialVehicleContainer (separate from StationType).
enum class SpecialVehicleRole : std::uint8_t {
    None      = 0,
    Emergency = 1, // EmergencyContainer (ambulance / fire / police)
    RoadWorks = 2, // RoadWorksContainerBasic
    SafetyCar = 3, // SafetyCarContainer
    Rescue    = 4, // RescueContainer
};

namespace etsi_cause {
inline constexpr std::uint8_t kTrafficCondition       = 1;
inline constexpr std::uint8_t kAccident               = 2;
inline constexpr std::uint8_t kRoadworks              = 3;
inline constexpr std::uint8_t kAdverseWeather         = 19;
inline constexpr std::uint8_t kVehicleBreakdown       = 91;
inline constexpr std::uint8_t kHazardousLocation      = 94;
inline constexpr std::uint8_t kEmergencyVehicle       = 95;
inline constexpr std::uint8_t kDangerousSituation     = 99;
inline constexpr std::uint8_t kSubDangerousEebl       = 1; // emergencyElectronicBrakeEngaged
inline constexpr std::uint8_t kSubDangerousPreCrash   = 2;
inline constexpr std::uint8_t kSubDangerousEsp        = 3;
inline constexpr std::uint8_t kSubDangerousAbs        = 4;
inline constexpr std::uint8_t kSubDangerousAeb        = 5;
} // namespace etsi_cause

enum class DenmTermination : std::uint8_t {
    Active       = 0,
    Cancellation = 1,
    Negation     = 2,
};

// Exact 96-byte cache-aligned binary envelope passed over /dev/cits/ingest devctl.
struct alignas(8) CitsEventEnvelope {
    std::uint32_t magic;                  // 0..3
    std::uint16_t version;                // 4..5
    std::uint16_t valid_mask;             // 6..7
    std::uint32_t parser_epoch;           // 8..11
    std::uint32_t seq_no;                 // 12..15
    std::uint64_t rx_mono_ns;             // 16..23 QNX CLOCK_MONOTONIC at UDP recvmsg()
    std::uint64_t etsi_ref_time_ms;       // 24..31 DENM TimestampIts (ms since 2004-01-01) or 0
    std::uint32_t station_id;             // 32..35 Sending StationID
    std::uint32_t denm_origin_station_id; // 36..39 DENM ActionID.originatingStationId
    std::uint16_t denm_seq_number;        // 40..41 DENM ActionID.sequenceNumber
    std::uint16_t gen_delta_time_ms;      // 42..43 CAM GenerationDeltaTime (mod 65536 ms)
    std::uint32_t validity_duration_s;    // 44..47 DENM validity (0..86400s; 0 -> default 600s)
    std::int32_t  latitude_1e7;           // 48..51 1/10 microdegree (-90e7..+90e7)
    std::int32_t  longitude_1e7;          // 52..55 1/10 microdegree (-180e7..+180e7)
    std::int32_t  speed_cmps;             // 56..59 cm/s (0..11000)
    std::int32_t  heading_cdeg;           // 60..63 centidegrees (0..35990)
    std::int32_t  long_accel_cmps2;       // 64..67 cm/s^2 (-1600..+1600)
    std::uint32_t denm_detection_delta_ms;// 68..71 DENM age hint or 0
    std::uint8_t  kind;                   // 72     MsgKind
    std::uint8_t  sig_status;             // 73     SigStatus
    std::uint8_t  etsi_station_type;      // 74     Raw ETSI StationType
    std::uint8_t  special_vehicle_role;   // 75     SpecialVehicleRole
    std::uint8_t  denm_cause_code;        // 76     ETSI CauseCode
    std::uint8_t  denm_sub_cause;         // 77     ETSI SubCauseCode
    std::uint8_t  denm_termination;       // 78     DenmTermination
    std::uint8_t  reserved[13];           // 79..91 Must be zero
    std::uint32_t crc32c;                 // 92..95 CRC-32C over bytes [0..92)
};

static_assert(std::is_trivially_copyable_v<CitsEventEnvelope>);
static_assert(std::is_standard_layout_v<CitsEventEnvelope>);
static_assert(offsetof(CitsEventEnvelope, crc32c) == 92);
static_assert(sizeof(CitsEventEnvelope) == 96);

struct alignas(8) EgoPoseUpdate {
    std::uint32_t magic;            // 0..3
    std::uint16_t version;          // 4..5
    std::uint16_t reserved0;        // 6..7  Must be zero
    std::uint64_t ts_mono_ns;       // 8..15 QNX CLOCK_MONOTONIC
    std::int32_t  latitude_1e7;     // 16..19
    std::int32_t  longitude_1e7;    // 20..23
    std::int32_t  speed_cmps;       // 24..27
    std::int32_t  heading_cdeg;     // 28..31
    std::uint32_t reserved1;        // 32..35 Must be zero
    std::uint32_t crc32c;           // 36..39 CRC-32C over [0..36)
};

static_assert(std::is_trivially_copyable_v<EgoPoseUpdate>);
static_assert(std::is_standard_layout_v<EgoPoseUpdate>);
static_assert(offsetof(EgoPoseUpdate, crc32c) == 36);
static_assert(sizeof(EgoPoseUpdate) == 40);

enum class SupervisorCtlOp : std::uint8_t {
    SetParserStateAndEpoch = 1,
    QueryAdvisorHealth     = 2,
};

enum class SupervisorParserEvent : std::uint8_t {
    ParserStarting   = 1,
    ParserCrashed    = 2,
    ParserHungKilled = 3,
    ParserLockedOut  = 4,
};

struct alignas(8) SupervisorCtlRequest {
    std::uint32_t magic;            // 0..3
    std::uint16_t version;          // 4..5
    std::uint8_t  op;               // 6     SupervisorCtlOp
    std::uint8_t  parser_event;     // 7     SupervisorParserEvent
    std::uint32_t new_epoch;        // 8..11 Monotonic parser epoch
    std::int32_t  last_signal;      // 12..15 Signal number (e.g. SIGSEGV=11) or 0
    std::uint32_t parser_pid;       // 16..19 PID of dead or new parser
    std::uint32_t crash_count;      // 20..23 Total crashes recorded by supervisor
    std::uint64_t recovery_us;      // 24..31 Last measured recovery duration (microseconds)
    std::uint32_t reserved0;        // 32..35 Must be zero
    std::uint32_t crc32c;           // 36..39 CRC-32C over [0..36)
};

static_assert(std::is_trivially_copyable_v<SupervisorCtlRequest>);
static_assert(std::is_standard_layout_v<SupervisorCtlRequest>);
static_assert(offsetof(SupervisorCtlRequest, crc32c) == 36);
static_assert(sizeof(SupervisorCtlRequest) == 40);

struct alignas(8) SupervisorCtlReply {
    std::uint32_t magic;              // 0..3
    std::uint16_t version;            // 4..5
    std::uint8_t  health_state;       // 6  HealthState enum value
    std::uint8_t  parser_hung_flag;   // 7  1 if advisor requests supervisor SIGKILL on hung parser
    std::uint32_t active_epoch;       // 8..11
    std::uint32_t advisor_generation; // 12..15
    std::uint64_t tick_count;         // 16..23 Monotonic 50Hz tick counter
    std::uint32_t reserved0;          // 24..27
    std::uint32_t crc32c;             // 28..31
};

static_assert(std::is_trivially_copyable_v<SupervisorCtlReply>);
static_assert(std::is_standard_layout_v<SupervisorCtlReply>);
static_assert(offsetof(SupervisorCtlReply, crc32c) == 28);
static_assert(sizeof(SupervisorCtlReply) == 32);

template <typename T>
[[nodiscard]] inline std::uint32_t compute_struct_crc(const T& obj) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(sizeof(T) > sizeof(std::uint32_t));
    std::array<std::byte, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &obj, sizeof(T));
    return crc32c(std::span<const std::byte>(bytes.data(), sizeof(T) - sizeof(std::uint32_t)));
}

template <typename T>
inline void stamp_crc(T& obj) noexcept {
    obj.crc32c = compute_struct_crc(obj);
}

template <typename T>
[[nodiscard]] inline bool verify_crc(const T& obj) noexcept {
    return obj.crc32c == compute_struct_crc(obj);
}

inline constexpr int kDevctlClass = 0x51; // 'Q'
#ifdef __QNX__
inline constexpr int kDcmdIngestEvent = static_cast<int>(__DIOT(kDevctlClass, 1, CitsEventEnvelope));
inline constexpr int kDcmdSetEgoPose  = static_cast<int>(__DIOT(kDevctlClass, 2, EgoPoseUpdate));
inline constexpr int kDcmdSupervisor  = static_cast<int>(__DIOTF(kDevctlClass, 3, SupervisorCtlRequest));
#else
inline constexpr int kDcmdIngestEvent = 0x5101;
inline constexpr int kDcmdSetEgoPose  = 0x5102;
inline constexpr int kDcmdSupervisor  = 0x5103;
#endif

} // namespace cits::ipc
