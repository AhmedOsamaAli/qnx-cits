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

TEST_CASE("10,000-tick IDM multi-car stress test under rapid sequential clicks produces ZERO collisions", "[sim][idm][collision]") {
    TrafficSim sim;
    const std::vector<std::string> cmds = {"eebl", "ambulance", "roadworks", "nominal", "ambulance", "eebl", "roadworks"};
    constexpr double dt = 1.0 / 60.0;

    for (int tick = 0; tick < 10000; ++tick) {
        if (tick % 90 == 0) {
            sim.trigger(cmds[static_cast<std::size_t>((tick / 90) % static_cast<int>(cmds.size()))]);
        }
        QnxFeedback fb{};
        fb.qnx_alive = true;
        if (sim.eebl.active && sim.eebl.rel_z < 85.0 && std::abs(sim.eebl.east_x - sim.ego_east_x) < 2.2) {
            fb.advisory = "BRAKE_ADVISORY";
        } else if (sim.ambulance.active && sim.ambulance.rel_z > -130.0 && sim.ambulance.rel_z < 35.0) {
            fb.advisory = "EMERGENCY_VEHICLE";
        } else if (sim.roadworks.active && sim.roadworks.rel_z > -20.0 && sim.roadworks.rel_z < 190.0) {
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
