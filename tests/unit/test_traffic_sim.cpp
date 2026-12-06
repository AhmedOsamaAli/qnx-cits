#include "../../host/bridge/traffic_sim.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

using namespace cits::sim;

TEST_CASE("Quintic minimum-jerk lane change is C2 smooth with zero overshoot", "[sim][quintic]") {
    QuinticLanePlanner p;
    p.begin(0.0, 3.7);
    REQUIRE(p.active);

    double prev_x = 0.0;
    double prev_v = 0.0;
    constexpr double dt = 1.0 / 60.0;
    for (int i = 0; i < 200; ++i) {
        const auto [x, v] = p.step(dt);
        REQUIRE(x >= prev_x - 1e-6);
        REQUIRE(x <= 3.7 + 1e-6);
        const double accel = std::abs((v - prev_v) / dt);
        REQUIRE(accel < 5.0);
        prev_x = x;
        prev_v = v;
    }
    REQUIRE_FALSE(p.active);
    REQUIRE(std::abs(prev_x - 3.7) < 1e-6);
}

TEST_CASE("Composable Roadworks + Ambulance + multi-convoy stress test (20,000 ticks) has ZERO collisions", "[sim][idm][combo]") {
    TrafficSim sim;
    constexpr double dt = 1.0 / 60.0;

    // Scenario A: Roadworks in center + Ambulance rushing left simultaneously -> MUST yield RIGHT (not cut left into Ambulance!)
    sim.trigger("roadworks");
    sim.trigger("ambulance");
    REQUIRE(sim.active_roadworks_count() == 1U);
    REQUIRE(sim.active_ambulance_count() == 1U);
    REQUIRE(sim.active_scenario == "AMB+RW");

    bool yielded_right = false;
    for (int i = 0; i < 600; ++i) {
        QnxFeedback fb{true, "EMERGENCY_VEHICLE", sim.is_lane_safe_for_ego(kLaneLeftX), sim.is_lane_safe_for_ego(kLaneRightX)};
        sim.step(dt, fb);
        REQUIRE_FALSE(sim.has_collision());
        // Ego must NEVER enter the left lane while the ambulance is approaching!
        if (sim.lane_has_emergency_corridor(kLaneLeftX)) {
            REQUIRE(sim.ego_east_x > -1.8);
        }
        if (sim.ego_east_x > 2.5) yielded_right = true;
    }
    REQUIRE(yielded_right);

    // Scenario B: Multiple Ambulance clicks spawn a real spaced 3-Ambulance convoy; multiple Roadworks spawn staggered zones
    sim.trigger("nominal");
    sim.trigger("ambulance");
    sim.trigger("ambulance");
    sim.trigger("ambulance");
    REQUIRE(sim.active_ambulance_count() == 3U);
    sim.trigger("roadworks");
    sim.trigger("roadworks");
    REQUIRE(sim.active_roadworks_count() == 2U);
    REQUIRE(sim.active_scenario == "3xAMB+2xRW");

    // 50,000-tick chaotic randomized multi-combination spam-click test -> GUARANTEED ZERO collisions!
    const std::vector<std::string> cmds = {"roadworks", "ambulance", "ambulance", "eebl", "roadworks", "nominal", "ambulance", "roadworks", "eebl", "cancel_denm"};
    std::uint32_t prng = 0xC1751337U;
    for (int tick = 0; tick < 50000; ++tick) {
        if (tick % 47 == 0) {
            prng = prng * 1664525U + 1013904223U;
            sim.trigger(cmds[prng % cmds.size()]);
        }
        QnxFeedback fb{};
        fb.qnx_alive = true;
        if (sim.eebl.active && sim.eebl.rel_z < 85.0 && std::abs(sim.eebl.east_x - sim.ego_east_x) < 2.2) {
            fb.advisory = "BRAKE_ADVISORY";
        } else if (sim.active_ambulance_count() > 0) {
            fb.advisory = "EMERGENCY_VEHICLE";
        } else if (sim.active_roadworks_count() > 0) {
            fb.advisory = "ROADWORKS";
        } else {
            fb.advisory = "CLEAR_NOMINAL";
        }
        fb.left_lane_clear = sim.is_lane_safe_for_ego(kLaneLeftX);
        fb.right_lane_clear = sim.is_lane_safe_for_ego(kLaneRightX);

        sim.step(dt, fb);
        REQUIRE_FALSE(sim.has_collision());
        REQUIRE(sim.ego_east_x >= -3.85);
        REQUIRE(sim.ego_east_x <= 3.85);
        REQUIRE(sim.ego_speed_mps >= 0.0);
    }
}
