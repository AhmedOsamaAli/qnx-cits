#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "cits/kinematics.hpp"

using Catch::Approx;
using namespace cits::kinematics;

TEST_CASE("Angle wrapping handles north 0/360 and +/-180 discontinuities", "[kinematics]") {
    REQUIRE(wrap_angle_360(0.0) == Approx(0.0));
    REQUIRE(wrap_angle_360(360.0) == Approx(0.0));
    REQUIRE(wrap_angle_360(-10.0) == Approx(350.0));
    REQUIRE(wrap_angle_180(355.0) == Approx(-5.0));
    REQUIRE(wrap_angle_180(-355.0) == Approx(5.0));
    REQUIRE(wrap_angle_180(180.0) == Approx(-180.0));
}

TEST_CASE("Haversine handles coincident points, 1 deg latitude, and date-line +/-180 wrap", "[kinematics]") {
    REQUIRE(haversine_meters(481371540, 115761240, 481371540, 115761240) == Approx(0.0));

    // 0.001 deg north at equator ~= 111.195 m
    const double d_eq = haversine_meters(0, 0, 10000, 0);
    REQUIRE(d_eq == Approx(111.195).margin(0.2));

    // Date-line wrap: +179.999 deg to -179.999 deg at equator = 0.002 deg ~= 222.39 m
    const double d_idl = haversine_meters(0, 1799990000, 0, -1799990000);
    REQUIRE(d_idl == Approx(222.39).margin(0.5));
    const double b_idl = initial_bearing_deg(0, 1799990000, 0, -1799990000);
    REQUIRE(b_idl == Approx(90.0).margin(0.1));
}

TEST_CASE("Stationary ego detects ambulance approaching from behind via LOS closing speed", "[kinematics]") {
    // Ego stopped at red light facing North (0 deg).
    Pose ego{};
    ego.latitude_1e7 = 481371540;
    ego.longitude_1e7 = 115761240;
    ego.speed_mps = 0.0;
    ego.heading_deg = 0.0;
    ego.has_speed = true;
    ego.has_heading = true;

    // Ambulance ~111 m South of ego, moving North at 30 m/s toward ego.
    Pose ambulance{};
    ambulance.latitude_1e7 = 481361540;
    ambulance.longitude_1e7 = 115761240;
    ambulance.speed_mps = 30.0;
    ambulance.heading_deg = 0.0;
    ambulance.has_speed = true;
    ambulance.has_heading = true;

    const auto rk = evaluate_relative(ego, ambulance);
    REQUIRE(rk.distance_m == Approx(111.195).margin(0.5));
    REQUIRE(rk.bearing_ego_to_target_deg == Approx(180.0).margin(0.1));
    REQUIRE(rk.closing_speed_mps == Approx(30.0).margin(0.1));
    REQUIRE(rk.approaching);
    REQUIRE(rk.has_ttc);
    REQUIRE(rk.ttc_sec == Approx(111.195 / 30.0).margin(0.05));
    REQUIRE_FALSE(rk.in_forward_corridor);

    // Same ambulance moving South (away from ego) must have negative closing speed.
    ambulance.heading_deg = 180.0;
    const auto rk_away = evaluate_relative(ego, ambulance);
    REQUIRE(rk_away.closing_speed_mps == Approx(-30.0).margin(0.1));
    REQUIRE_FALSE(rk_away.approaching);
    REQUIRE_FALSE(rk_away.has_ttc);
}

TEST_CASE("North wrap corridor and stopping distance match analytical formulas", "[kinematics]") {
    // Ego facing 355 deg (5 deg west of North), target bearing 5 deg (5 deg east of North) -> delta = +10 deg -> inside 35 deg corridor!
    Pose ego{};
    ego.latitude_1e7 = 481371540;
    ego.longitude_1e7 = 115761240;
    ego.speed_mps = 30.0;
    ego.heading_deg = 355.0;
    ego.has_speed = true;
    ego.has_heading = true;

    Pose ahead{};
    ahead.latitude_1e7 = 481381540; // ~111 m North
    ahead.longitude_1e7 = 115762540; // ~9.7 m East -> bearing ~5 deg (delta +10 deg across 0/360)
    ahead.speed_mps = 10.0;
    ahead.heading_deg = 0.0;
    ahead.has_speed = true;
    ahead.has_heading = true;

    const auto rk = evaluate_relative(ego, ahead);
    REQUIRE(rk.in_forward_corridor);
    REQUIRE(rk.approaching);
    // Ego drifts slightly West (-5 deg) while target goes due North (+9.7m East) -> CPA ~= 24.1 m
    REQUIRE(rk.cpa_distance_m == Approx(24.06).margin(0.5));

    // Same-lane across North (ego heading 358 deg, target along ~358 deg moving 358 deg) -> CPA < 5 m
    Pose same_lane_ego = ego;
    same_lane_ego.heading_deg = 358.0;
    Pose same_lane_ahead = ahead;
    same_lane_ahead.longitude_1e7 = 115760740; // ~3.7 m West -> bearing ~358 deg
    same_lane_ahead.heading_deg = 358.0;
    const auto rk_lane = evaluate_relative(same_lane_ego, same_lane_ahead);
    REQUIRE(rk_lane.in_forward_corridor);
    REQUIRE(rk_lane.approaching);
    REQUIRE(rk_lane.cpa_distance_m < 5.0);

    // Stopping distance at 30 m/s: 30 * 1.5 + 900 / 12 = 45 + 75 = 120 m.
    REQUIRE(stopping_distance_meters(30.0) == Approx(120.0));
}
