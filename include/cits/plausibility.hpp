#pragma once

#include "cits/ipc_contract.hpp"
#include "cits/result.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace cits::plausibility {

inline constexpr std::uint64_t kMaxCamReceiveAgeNs       = 500'000'000ULL;   // 500 ms
inline constexpr std::uint64_t kMaxHeartbeatReceiveAgeNs = 500'000'000ULL;   // 500 ms
inline constexpr std::uint64_t kMaxDenmReceiveAgeNs      = 2'000'000'000ULL; // 2 s

[[nodiscard]] Result<ipc::CitsEventEnvelope> validate_envelope(
    std::span<const std::byte> raw_bytes,
    std::uint32_t expected_epoch,
    std::uint64_t now_mono_ns) noexcept;

[[nodiscard]] Result<ipc::EgoPoseUpdate> validate_ego_pose(
    std::span<const std::byte> raw_bytes,
    std::uint64_t now_mono_ns) noexcept;

[[nodiscard]] Result<ipc::SupervisorCtlRequest> validate_supervisor_ctl(
    std::span<const std::byte> raw_bytes) noexcept;

// Modular 16-bit ETSI GenerationDeltaTime comparison (handles 65535 -> 0 wrap within +/-32.7s).
[[nodiscard]] constexpr bool is_gen_delta_time_newer(std::uint16_t prev_ms,
                                                     std::uint16_t next_ms) noexcept {
    const auto diff = static_cast<std::int16_t>(static_cast<std::uint16_t>(next_ms - prev_ms));
    return diff > 0;
}

[[nodiscard]] constexpr bool is_etsi_position_valid(std::int32_t lat_1e7,
                                                    std::int32_t lon_1e7) noexcept {
    return lat_1e7 != ipc::kEtsiLatUnavailable &&
           lon_1e7 != ipc::kEtsiLonUnavailable &&
           lat_1e7 >= ipc::kMinLat1e7 && lat_1e7 <= ipc::kMaxLat1e7 &&
           lon_1e7 >= ipc::kMinLon1e7 && lon_1e7 <= ipc::kMaxLon1e7;
}

[[nodiscard]] constexpr bool is_etsi_speed_valid(std::int32_t speed_cmps) noexcept {
    return speed_cmps != ipc::kEtsiSpeedUnavailable &&
           speed_cmps >= 0 && speed_cmps <= ipc::kMaxPlausibleSpeedCmps;
}

[[nodiscard]] constexpr bool is_etsi_heading_raw_valid(std::int32_t heading_decideg) noexcept {
    return heading_decideg != ipc::kEtsiHeadingUnavailable &&
           heading_decideg != ipc::kEtsiHeadingInvalid3600 &&
           heading_decideg >= 0 && heading_decideg < ipc::kEtsiHeadingInvalid3600;
}

[[nodiscard]] constexpr bool is_etsi_accel_raw_valid(std::int32_t accel_decimps2) noexcept {
    return accel_decimps2 != ipc::kEtsiLongAccelUnavailable &&
           accel_decimps2 >= -160 && accel_decimps2 <= 160;
}

} // namespace cits::plausibility
