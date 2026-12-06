#include "cits/kinematics.hpp"

#include <algorithm>
#include <cmath>

namespace cits::kinematics {

namespace {

inline constexpr double kPi       = 3.14159265358979323846;
inline constexpr double kDegToRad = kPi / 180.0;
inline constexpr double kRadToDeg = 180.0 / kPi;
inline constexpr double kScale1e7 = 1e-7;

} // namespace

double wrap_angle_360(double deg) noexcept {
    double r = std::fmod(deg, 360.0);
    if (r < 0.0) {
        r += 360.0;
    }
    if (r >= 360.0 || r == -0.0) {
        r = 0.0;
    }
    return r;
}

double wrap_angle_180(double deg) noexcept {
    double r = wrap_angle_360(deg + 180.0) - 180.0;
    if (r >= 180.0) {
        r -= 360.0;
    }
    return r;
}

double haversine_meters(std::int32_t lat1_1e7, std::int32_t lon1_1e7,
                        std::int32_t lat2_1e7, std::int32_t lon2_1e7) noexcept {
    if (lat1_1e7 == lat2_1e7 && lon1_1e7 == lon2_1e7) {
        return 0.0;
    }
    const double lat1_deg = static_cast<double>(lat1_1e7) * kScale1e7;
    const double lon1_deg = static_cast<double>(lon1_1e7) * kScale1e7;
    const double lat2_deg = static_cast<double>(lat2_1e7) * kScale1e7;
    const double lon2_deg = static_cast<double>(lon2_1e7) * kScale1e7;

    const double lat1 = lat1_deg * kDegToRad;
    const double lat2 = lat2_deg * kDegToRad;
    const double dlat = (lat2_deg - lat1_deg) * kDegToRad;
    const double dlon = wrap_angle_180(lon2_deg - lon1_deg) * kDegToRad;

    const double sin_half_lat = std::sin(dlat * 0.5);
    const double sin_half_lon = std::sin(dlon * 0.5);
    const double a_raw = (sin_half_lat * sin_half_lat) +
                         (std::cos(lat1) * std::cos(lat2) * sin_half_lon * sin_half_lon);
    const double a = std::clamp(a_raw, 0.0, 1.0);
    return 2.0 * kEarthRadiusMeters * std::asin(std::sqrt(a));
}

double initial_bearing_deg(std::int32_t lat1_1e7, std::int32_t lon1_1e7,
                           std::int32_t lat2_1e7, std::int32_t lon2_1e7) noexcept {
    if (lat1_1e7 == lat2_1e7 && lon1_1e7 == lon2_1e7) {
        return 0.0;
    }
    const double lat1 = static_cast<double>(lat1_1e7) * kScale1e7 * kDegToRad;
    const double lat2 = static_cast<double>(lat2_1e7) * kScale1e7 * kDegToRad;
    const double lon1_deg = static_cast<double>(lon1_1e7) * kScale1e7;
    const double lon2_deg = static_cast<double>(lon2_1e7) * kScale1e7;
    const double dlon = wrap_angle_180(lon2_deg - lon1_deg) * kDegToRad;

    const double y = std::sin(dlon) * std::cos(lat2);
    const double x = (std::cos(lat1) * std::sin(lat2)) -
                     (std::sin(lat1) * std::cos(lat2) * std::cos(dlon));
    return wrap_angle_360(std::atan2(y, x) * kRadToDeg);
}

double closing_speed_los_mps(double ego_speed_mps, double ego_heading_deg,
                             double target_speed_mps, double target_heading_deg,
                             double bearing_ego_to_target_deg) noexcept {
    const double d_ego = wrap_angle_180(ego_heading_deg - bearing_ego_to_target_deg) * kDegToRad;
    const double d_tgt = wrap_angle_180(target_heading_deg - bearing_ego_to_target_deg) * kDegToRad;
    return (ego_speed_mps * std::cos(d_ego)) - (target_speed_mps * std::cos(d_tgt));
}

double stopping_distance_meters(double ego_speed_mps,
                                double reaction_s,
                                double brake_decel_mps2) noexcept {
    if (ego_speed_mps <= 0.0 || brake_decel_mps2 <= 0.0) {
        return 0.0;
    }
    return (ego_speed_mps * reaction_s) +
           ((ego_speed_mps * ego_speed_mps) / (2.0 * brake_decel_mps2));
}

RelativeKinematics evaluate_relative(const Pose& ego, const Pose& target) noexcept {
    RelativeKinematics out{};
    out.distance_m = haversine_meters(ego.latitude_1e7, ego.longitude_1e7,
                                      target.latitude_1e7, target.longitude_1e7);
    out.bearing_ego_to_target_deg = initial_bearing_deg(ego.latitude_1e7, ego.longitude_1e7,
                                                        target.latitude_1e7, target.longitude_1e7);

    const double v_ego = ego.has_speed ? std::max(0.0, ego.speed_mps) : 0.0;
    out.stopping_distance_m = stopping_distance_meters(v_ego);

    if (ego.has_heading) {
        out.rel_bearing_deg = wrap_angle_180(out.bearing_ego_to_target_deg - ego.heading_deg);
        const double rel_rad = out.rel_bearing_deg * kDegToRad;
        out.longitudinal_m = out.distance_m * std::cos(rel_rad);
        out.lateral_m = out.distance_m * std::sin(rel_rad);
        out.in_forward_corridor = (out.distance_m <= kCoincidentEpsilonMeters) ||
                                  (std::abs(out.rel_bearing_deg) <= kForwardCorridorHalfDeg);
    }

    if (out.distance_m <= kCoincidentEpsilonMeters) {
        out.cpa_distance_m = 0.0;
        out.approaching = true;
        out.has_ttc = true;
        out.ttc_sec = 0.0;
        return out;
    }

    const double ego_hdg = ego.has_heading ? ego.heading_deg : 0.0;
    const double v_tgt = (target.has_speed && target.has_heading)
                             ? std::max(0.0, target.speed_mps)
                             : 0.0;
    const double tgt_hdg = target.has_heading ? target.heading_deg : 0.0;

    out.closing_speed_mps = closing_speed_los_mps(
        v_ego, ego_hdg, v_tgt, tgt_hdg, out.bearing_ego_to_target_deg);

    // Local tangent-plane closest-point-of-approach (East, North) over horizon.
    const double b_rad = out.bearing_ego_to_target_deg * kDegToRad;
    const double p_e = out.distance_m * std::sin(b_rad);
    const double p_n = out.distance_m * std::cos(b_rad);

    const double ego_rad = ego_hdg * kDegToRad;
    const double tgt_rad = tgt_hdg * kDegToRad;
    const double vr_e = (v_tgt * std::sin(tgt_rad)) - (v_ego * std::sin(ego_rad));
    const double vr_n = (v_tgt * std::cos(tgt_rad)) - (v_ego * std::cos(ego_rad));
    const double vr_sq = (vr_e * vr_e) + (vr_n * vr_n);

    if (vr_sq > 1e-6) {
        const double t_cpa = std::clamp(-((p_e * vr_e) + (p_n * vr_n)) / vr_sq,
                                        0.0, kCpaHorizonSec);
        out.cpa_distance_m = std::hypot(p_e + (vr_e * t_cpa), p_n + (vr_n * t_cpa));
    } else {
        out.cpa_distance_m = out.distance_m;
    }

    out.approaching = (out.closing_speed_mps > kMinClosingSpeedMps);
    if (out.approaching) {
        out.has_ttc = true;
        out.ttc_sec = out.distance_m / out.closing_speed_mps;
    }
    return out;
}

} // namespace cits::kinematics
