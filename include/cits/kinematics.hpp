#pragma once

#include <cstdint>

namespace cits::kinematics {

struct Pose {
    std::int32_t latitude_1e7{0};
    std::int32_t longitude_1e7{0};
    double speed_mps{0.0};
    double heading_deg{0.0};
    bool has_speed{false};
    bool has_heading{false};
};

struct RelativeKinematics {
    double distance_m{0.0};
    double bearing_ego_to_target_deg{0.0};
    double rel_bearing_deg{0.0};        // [-180, +180) relative to ego heading
    double longitudinal_m{0.0};         // + ahead of ego, - behind ego (ego body frame)
    double lateral_m{0.0};              // + right of ego, - left of ego (ego body frame)
    double closing_speed_mps{0.0};      // Positive => ego & target approaching along LOS
    double ttc_sec{0.0};                // Valid only when has_ttc == true
    double stopping_distance_m{0.0};
    double cpa_distance_m{0.0};         // Closest point of approach within horizon
    bool   in_forward_corridor{false};
    bool   has_ttc{false};
    bool   approaching{false};
};

inline constexpr double kEarthRadiusMeters       = 6371000.0;
inline constexpr double kDefaultReactionTimeSec  = 1.5;
inline constexpr double kDefaultDecelMps2        = 6.0;
inline constexpr double kForwardCorridorHalfDeg  = 35.0;
inline constexpr double kMinClosingSpeedMps      = 0.5;
inline constexpr double kCpaHorizonSec           = 10.0;
inline constexpr double kCoincidentEpsilonMeters = 0.01;

[[nodiscard]] double wrap_angle_180(double deg) noexcept;
[[nodiscard]] double wrap_angle_360(double deg) noexcept;

[[nodiscard]] double haversine_meters(std::int32_t lat1_1e7, std::int32_t lon1_1e7,
                                      std::int32_t lat2_1e7, std::int32_t lon2_1e7) noexcept;

[[nodiscard]] double initial_bearing_deg(std::int32_t lat1_1e7, std::int32_t lon1_1e7,
                                         std::int32_t lat2_1e7, std::int32_t lon2_1e7) noexcept;

[[nodiscard]] double closing_speed_los_mps(double ego_speed_mps, double ego_heading_deg,
                                           double target_speed_mps, double target_heading_deg,
                                           double bearing_ego_to_target_deg) noexcept;

[[nodiscard]] double stopping_distance_meters(double ego_speed_mps,
                                              double reaction_s = kDefaultReactionTimeSec,
                                              double brake_decel_mps2 = kDefaultDecelMps2) noexcept;

[[nodiscard]] RelativeKinematics evaluate_relative(const Pose& ego, const Pose& target) noexcept;

} // namespace cits::kinematics
