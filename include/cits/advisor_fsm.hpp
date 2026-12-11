#pragma once

#include "cits/fixed_containers.hpp"
#include "cits/ipc_contract.hpp"
#include "cits/kinematics.hpp"
#include "cits/result.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace cits {

enum class HealthState : std::uint8_t {
    Initializing        = 0,
    Nominal             = 1,
    DegradedNoEgoPose   = 2,
    DegradedParserFault = 3,
    DegradedParserHung  = 4,
    DegradedLockedOut   = 5,
};

[[nodiscard]] constexpr const char* health_state_name(HealthState h) noexcept {
    switch (h) {
        case HealthState::Initializing: return "INITIALIZING";
        case HealthState::Nominal: return "NOMINAL";
        case HealthState::DegradedNoEgoPose: return "DEGRADED_NO_EGO_POSE";
        case HealthState::DegradedParserFault: return "DEGRADED_PARSER_FAULT";
        case HealthState::DegradedParserHung: return "DEGRADED_PARSER_HUNG";
        case HealthState::DegradedLockedOut: return "DEGRADED_LOCKED_OUT";
    }
    return "UNKNOWN";
}

enum class AdvisoryLevel : std::uint8_t {
    UnknownDegraded  = 0,
    ClearNominal     = 1,
    Roadworks        = 2,
    Caution          = 3,
    EmergencyVehicle = 4,
    BrakeAdvisory    = 5,
};

[[nodiscard]] constexpr const char* advisory_level_name(AdvisoryLevel a) noexcept {
    switch (a) {
        case AdvisoryLevel::UnknownDegraded: return "UNKNOWN_DEGRADED";
        case AdvisoryLevel::ClearNominal: return "CLEAR_NOMINAL";
        case AdvisoryLevel::Roadworks: return "ROADWORKS";
        case AdvisoryLevel::Caution: return "CAUTION";
        case AdvisoryLevel::EmergencyVehicle: return "EMERGENCY_VEHICLE";
        case AdvisoryLevel::BrakeAdvisory: return "BRAKE_ADVISORY";
    }
    return "UNKNOWN";
}

struct TrackedStation {
    std::uint32_t station_id{0};
    std::uint8_t  etsi_station_type{0};
    std::uint8_t  special_role{0};
    std::uint16_t last_gen_delta_ms{0};
    std::uint64_t last_rx_mono_ns{0};
    std::int32_t  latitude_1e7{0};
    std::int32_t  longitude_1e7{0};
    std::int32_t  speed_cmps{0};
    std::int32_t  heading_cdeg{0};
    std::int32_t  long_accel_cmps2{0};
    std::uint16_t valid_mask{0};
    double        last_distance_m{1e9};
    double        last_ttc_s{0.0};
    bool          has_ttc{false};
};

struct TrackedHazard {
    std::uint32_t origin_station_id{0};
    std::uint16_t seq_number{0};
    std::uint8_t  cause_code{0};
    std::uint8_t  sub_cause{0};
    std::uint64_t etsi_ref_time_ms{0};
    std::uint64_t rx_mono_ns{0};
    std::uint64_t expires_mono_ns{0};
    std::int32_t  latitude_1e7{0};
    std::int32_t  longitude_1e7{0};
    std::int32_t  speed_cmps{0};
    std::int32_t  heading_cdeg{0};
    std::uint16_t valid_mask{0};
    double        last_distance_m{1e9};
    double        last_ttc_s{0.0};
    bool          has_ttc{false};
};

struct CancelledDenm {
    std::uint32_t origin_station_id{0};
    std::uint16_t seq_number{0};
    std::uint64_t cancel_ref_time_ms{0};
    std::uint64_t expires_mono_ns{0};
};

struct AdvisorMetrics {
    std::uint64_t tick_count{0};
    std::uint64_t ingest_accepted{0};
    std::uint64_t ingest_rate_limited{0};
    std::uint64_t rejected_length{0};
    std::uint64_t rejected_crc{0};
    std::uint64_t rejected_epoch{0};
    std::uint64_t rejected_stale{0};
    std::uint64_t rejected_bounds{0};
    std::uint64_t rejected_sig{0};
    std::uint64_t rejected_other{0};
    std::uint64_t stations_evicted{0};
    std::uint64_t hazards_cancelled{0};
    std::uint64_t hazards_expired{0};
    std::uint32_t parser_crashes{0};
    std::int32_t  last_parser_signal{0};
    std::uint64_t last_recovery_us{0};
    std::uint64_t max_tick_jitter_us{0};
    std::uint64_t missed_deadlines{0};
};

struct AdvisorySnapshot {
    HealthState   health{HealthState::Initializing};
    AdvisoryLevel level{AdvisoryLevel::UnknownDegraded};
    bool          unverified_hold{false};
    bool          parser_hung_request{false};
    std::uint32_t active_epoch{0};
    std::uint32_t advisor_generation{1};
    std::uint32_t parser_pid{0};
    std::uint32_t policy_id{0};
    std::uint32_t trigger_station_id{0};
    std::uint8_t  trigger_cause_code{0};
    std::uint8_t  trigger_sub_cause{0};
    double        trigger_distance_m{0.0};
    double        trigger_ttc_s{0.0};
    double        trigger_closing_mps{0.0};
    double        ego_stopping_m{0.0};
    std::uint64_t data_age_ms{0};
    bool          has_trigger_ttc{false};
    bool          left_lane_clear{true};
    bool          right_lane_clear{true};
    std::uint32_t nearest_station_id{0};
    double        nearest_distance_m{0.0};
    double        nearest_ttc_s{0.0};
    double        nearest_closing_mps{0.0};
    bool          has_nearest_ttc{false};
};

class AdvisorEngine {
public:
    static constexpr std::size_t   kMaxStations              = 32U;
    static constexpr std::size_t   kMaxHazards               = 16U;
    static constexpr std::size_t   kMaxCancelledDenms        = 32U;
    static constexpr std::uint64_t kCancelledDenmTtlNs          = 60'000'000'000ULL;
    static constexpr std::uint32_t kMaxIngestsPerTick           = 16U;
    static constexpr std::uint32_t kMaxValidationAttemptsPerTick = 64U;
    static constexpr std::uint64_t kParserHeartbeatTimeoutNs    = 250'000'000ULL;
    static constexpr std::uint64_t kEgoPoseStaleTimeoutNs    = 2'000'000'000ULL;
    static constexpr std::uint64_t kStationStaleTimeoutNs    = 1'500'000'000ULL;
    static constexpr std::uint64_t kConservativeHoldNs       = 2'000'000'000ULL;
    static constexpr double        kEmergencyRadiusMeters    = 350.0;
    static constexpr double        kRoadworksRadiusMeters    = 500.0;
    static constexpr std::int32_t  kHardBrakingAccelCmps2    = -400; // -4.0 m/s^2

    explicit AdvisorEngine(std::uint32_t advisor_generation = 1U) noexcept;

    void set_policy_id(std::uint32_t id) noexcept { snap_.policy_id = id; }

    [[nodiscard]] Result<bool> on_ingest(std::span<const std::byte> raw_bytes,
                                         std::uint64_t now_mono_ns) noexcept;

    [[nodiscard]] Result<bool> on_ego_pose(std::span<const std::byte> raw_bytes,
                                           std::uint64_t now_mono_ns) noexcept;

    [[nodiscard]] Result<ipc::SupervisorCtlReply> on_supervisor_ctl(
        std::span<const std::byte> raw_bytes,
        std::uint64_t now_mono_ns) noexcept;

    void on_tick_50hz(std::uint64_t now_mono_ns, std::uint64_t tick_jitter_us = 0ULL) noexcept;

    [[nodiscard]] const AdvisorySnapshot& snapshot() const noexcept { return snap_; }
    [[nodiscard]] const AdvisorMetrics& metrics() const noexcept { return metrics_; }
    [[nodiscard]] const FixedVector<TrackedStation, kMaxStations>& stations() const noexcept {
        return stations_;
    }
    [[nodiscard]] const FixedVector<TrackedHazard, kMaxHazards>& hazards() const noexcept {
        return hazards_;
    }
    [[nodiscard]] bool has_ego_pose() const noexcept { return ego_valid_; }
    [[nodiscard]] const kinematics::Pose& ego_pose() const noexcept { return ego_; }

    [[nodiscard]] std::size_t format_state_json(std::span<char> out,
                                                std::uint64_t now_mono_ns) const noexcept;
    [[nodiscard]] std::size_t format_stations_json(std::span<char> out,
                                                   std::uint64_t now_mono_ns) const noexcept;
    [[nodiscard]] std::size_t format_metrics_json(std::span<char> out) const noexcept;

private:
    void record_reject(Err e) noexcept;
    void upsert_cam(const ipc::CitsEventEnvelope& env) noexcept;
    void upsert_denm(const ipc::CitsEventEnvelope& env, std::uint64_t now_mono_ns) noexcept;
    void prune_expired(std::uint64_t now_mono_ns) noexcept;
    void recompute_advisory(std::uint64_t now_mono_ns) noexcept;
    void enter_parser_fault(HealthState fault_state, std::uint64_t now_mono_ns) noexcept;

    std::uint32_t advisor_generation_{1U};
    std::uint32_t active_epoch_{0U};
    std::uint32_t parser_pid_{0U};
    std::uint32_t ingests_this_tick_{0U};
    std::uint32_t attempts_this_tick_{0U};
    std::uint32_t last_parser_seq_{0U};

    bool          parser_seen_in_epoch_{false};
    bool          parser_faulted_{false};
    bool          parser_locked_out_{false};
    std::uint64_t parser_epoch_start_ns_{0ULL};
    std::uint64_t last_parser_activity_ns_{0ULL};
    std::uint64_t fault_started_ns_{0ULL};

    bool             ego_valid_{false};
    std::uint64_t    last_ego_ns_{0ULL};
    kinematics::Pose ego_{};

    AdvisoryLevel held_level_{AdvisoryLevel::UnknownDegraded};
    std::uint64_t held_until_ns_{0ULL};
    std::uint32_t held_station_id_{0U};
    std::uint8_t  held_cause_code_{0U};
    std::uint8_t  held_sub_cause_{0U};
    double        held_distance_m_{0.0};
    double        held_ttc_s_{0.0};
    double        held_closing_mps_{0.0};
    bool          held_has_ttc_{false};

    FixedVector<TrackedStation, kMaxStations>        stations_{};
    FixedVector<TrackedHazard, kMaxHazards>          hazards_{};
    FixedVector<CancelledDenm, kMaxCancelledDenms>   cancelled_denms_{};
    AdvisorySnapshot                                 snap_{};
    AdvisorMetrics                                   metrics_{};
};

} // namespace cits
