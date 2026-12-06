#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cits::sim {

inline constexpr double kLaneWidthM       = 3.7;
inline constexpr double kLaneLeftX        = -3.7; // West = Viewer Left
inline constexpr double kLaneCenterX      = 0.0;
inline constexpr double kLaneRightX       = 3.7;  // East = Viewer Right
inline constexpr double kVehicleLengthM   = 5.2;
inline constexpr double kVehicleWidthM    = 2.1;
inline constexpr double kHardMinGapZ      = 8.5;  // Hard center-to-center non-penetration floor (> 3.3m bumper gap!)
inline constexpr double kLateralOverlapM  = 2.2;

inline constexpr std::int32_t kBaseLat1e7 = 481371540;
inline constexpr std::int32_t kBaseLon1e7 = 115761240;
inline constexpr double kLat1e7PerM       = 89.93216;
inline constexpr double kLon1e7PerM       = 134.5895;

struct GpsPoint {
    std::int32_t lat_1e7;
    std::int32_t lon_1e7;
};

[[nodiscard]] inline GpsPoint meters_to_gps(double north_m, double east_m) noexcept {
    return {
        static_cast<std::int32_t>(std::llround(static_cast<double>(kBaseLat1e7) + north_m * kLat1e7PerM)),
        static_cast<std::int32_t>(std::llround(static_cast<double>(kBaseLon1e7) + east_m * kLon1e7PerM)),
    };
}

struct Vehicle {
    std::uint32_t id{0};
    double rel_z{0.0};       // meters relative to Ego (+ ahead, - behind)
    double east_x{0.0};      // meters East (+ right, - left)
    double speed_mps{25.0};
    double desired_mps{25.0};
    double accel_mps2{0.0};
    int    role{0};          // 0=car, 1=ambulance, 2=roadworks, 3=eebl
    bool   active{false};
};

struct QnxFeedback {
    bool qnx_alive{true};
    std::string advisory{"CLEAR_NOMINAL"};
    bool left_lane_clear{true};
    bool right_lane_clear{true};
};

// Quintic minimum-jerk polynomial lane-change trajectory:
//   s(u)  = 10u^3 - 15u^4 + 6u^5  (zero velocity & zero acceleration at endpoints!)
//   s'(u) = 30u^2 - 60u^3 + 30u^4
struct QuinticLanePlanner {
    double start_x{0.0};
    double target_x{0.0};
    double elapsed_s{0.0};
    double duration_s{1.85};
    bool   active{false};

    void begin(double cur_x, double new_target_x) noexcept {
        if (std::abs(new_target_x - cur_x) < 0.08) {
            start_x = new_target_x;
            target_x = new_target_x;
            active = false;
            return;
        }
        start_x = cur_x;
        target_x = new_target_x;
        elapsed_s = 0.0;
        duration_s = std::clamp(std::abs(new_target_x - cur_x) * 0.65, 1.45, 2.65);
        active = true;
    }

    // Advances trajectory by dt; returns {east_x, lateral_vel_mps}.
    std::pair<double, double> step(double dt) noexcept {
        if (!active) {
            return {target_x, 0.0};
        }
        elapsed_s += dt;
        const double u = std::clamp(elapsed_s / duration_s, 0.0, 1.0);
        const double u2 = u * u;
        const double u3 = u2 * u;
        const double u4 = u3 * u;
        const double u5 = u4 * u;
        const double s = (10.0 * u3) - (15.0 * u4) + (6.0 * u5);
        const double ds_du = (30.0 * u2) - (60.0 * u3) + (30.0 * u4);
        const double dx = target_x - start_x;
        const double x = start_x + dx * s;
        const double vx = (dx * ds_du) / duration_s;
        if (u >= 1.0) {
            active = false;
            return {target_x, 0.0};
        }
        return {x, vx};
    }
};

// Pure C++20 60 Hz IDM Collision-Free Autobahn Traffic Simulator.
class TrafficSim {
public:
    double ego_east_x{0.0};
    double ego_lat_vel{0.0};
    double ego_speed_mps{25.0};
    double ego_yaw_rad{0.0};
    double ego_accel_mps2{0.0};
    std::string active_scenario{"nominal"};
    std::string maneuver{"CRUISE_CENTER"};

    QuinticLanePlanner lane_plan{};
    std::array<Vehicle, 2> bg{};
    Vehicle eebl{};
    Vehicle ambulance{};
    Vehicle roadworks{};

    std::uint16_t denm_seq_eebl{7U};
    std::uint16_t denm_seq_rw{3U};

    struct PendingDenmCancel {
        std::uint32_t sid;
        std::uint16_t seq;
        std::uint8_t  cause;
        std::uint8_t  sub;
        double        rel_z;
        double        east_x;
        bool          also_release_cam;
    };
    std::vector<PendingDenmCancel> pending_cancels{};

    TrafficSim() noexcept {
        bg[0] = Vehicle{41001U, 75.0,  kLaneRightX, 20.5, 20.5, 0.0, 0, true};
        bg[1] = Vehicle{41002U, -42.0, kLaneLeftX,  29.5, 29.5, 0.0, 0, true};
        eebl.id = 42007U; eebl.role = 3; eebl.active = false;
        ambulance.id = 91101U; ambulance.role = 1; ambulance.active = false;
        roadworks.id = 43005U; roadworks.role = 2; roadworks.active = false;
    }

    // Intelligent Driver Model (IDM) smooth collision-free longitudinal acceleration.
    [[nodiscard]] static double idm_accel(double v, double v0, double gap_m, double dv_closing,
                                          double a_max = 3.2, double b_comf = 4.5,
                                          double s0 = 16.0, double T = 1.25) noexcept {
        const double free_term = (v0 > 0.1) ? (1.0 - std::pow(v / v0, 4.0)) : -1.0;
        double int_term = 0.0;
        if (gap_m < 140.0) {
            const double safe_gap = std::max(1.0, gap_m);
            const double s_star = s0 + std::max(0.0, v * T + (v * dv_closing) / (2.0 * std::sqrt(a_max * b_comf)));
            int_term = (s_star / safe_gap) * (s_star / safe_gap);
        }
        return std::clamp(a_max * (free_term - int_term), -8.0, a_max);
    }

    // Check BOTH instantaneous safety envelope AND 3-second future TTC gap before changing lanes!
    [[nodiscard]] bool is_lane_safe_for_ego(double target_x) const noexcept {
        auto check_one = [&](const Vehicle& v) noexcept -> bool {
            if (!v.active) return true;
            if (std::abs(v.east_x - target_x) >= kLateralOverlapM + 0.3) return true;
            // Instantaneous bumper-to-bumper clearance
            if (v.rel_z >= -24.0 && v.rel_z <= 28.0) return false;
            // Dynamic 3-second projected clearance (prevents fast rear cars catching slow merging Ego!)
            const double rel_v = v.speed_mps - ego_speed_mps;
            for (double t = 0.5; t <= 3.0; t += 0.5) {
                const double z_fut = v.rel_z + rel_v * t;
                if (z_fut >= -16.0 && z_fut <= 18.0) return false;
            }
            return true;
        };
        if (!check_one(bg[0]) || !check_one(bg[1])) return false;
        if (!check_one(eebl) || !check_one(ambulance) || !check_one(roadworks)) return false;
        return true;
    }

    // Find nearest vehicle ahead in the same lane (or overlapping Ego's origin/target lane).
    [[nodiscard]] std::pair<double, double> nearest_front_for_ego() const noexcept {
        double best_gap = 999.0;
        double best_dv = 0.0;
        auto consider = [&](const Vehicle& v) noexcept {
            if (!v.active || v.rel_z <= 0.0) return;
            const bool overlaps_cur = std::abs(v.east_x - ego_east_x) < kLateralOverlapM;
            const bool overlaps_tgt = lane_plan.active && (std::abs(v.east_x - lane_plan.target_x) < kLateralOverlapM);
            if (!overlaps_cur && !overlaps_tgt) return;
            const double gap = v.rel_z - kVehicleLengthM;
            if (gap < best_gap) {
                best_gap = gap;
                best_dv = ego_speed_mps - v.speed_mps;
            }
        };
        consider(bg[0]);
        consider(bg[1]);
        consider(eebl);
        consider(ambulance);
        consider(roadworks);
        return {best_gap, best_dv};
    }

    void cancel_hazards() {
        if (eebl.active) {
            pending_cancels.push_back({42007U, denm_seq_eebl, 99U, 1U, eebl.rel_z, eebl.east_x, true});
            eebl.active = false;
        }
        if (roadworks.active) {
            pending_cancels.push_back({43005U, denm_seq_rw, 3U, 0U, roadworks.rel_z, roadworks.east_x, false});
            roadworks.active = false;
        }
    }

    void trigger(const std::string& name) {
        if (name == "nominal" || name == "cancel_denm") {
            active_scenario = "nominal";
            cancel_hazards();
            ambulance.active = false;
        } else if (name == "eebl") {
            active_scenario = "eebl";
            cancel_hazards();
            ambulance.active = false;
            denm_seq_eebl = static_cast<std::uint16_t>((denm_seq_eebl % 60000U) + 1U);
            // Place EEBL lead vehicle cleanly in Ego's current lane (snapped to nearest lane center)
            const double lane_x = (ego_east_x < -1.8) ? kLaneLeftX : ((ego_east_x > 1.8) ? kLaneRightX : kLaneCenterX);
            eebl = Vehicle{42007U, 72.0, lane_x, 14.0, 2.0, -6.5, 3, true};
        } else if (name == "ambulance") {
            active_scenario = "ambulance";
            cancel_hazards();
            // Spawn Ambulance 115m behind in left express lane, ensuring no overlap with bg[1]
            double spawn_z = -115.0;
            if (bg[1].active && std::abs(bg[1].rel_z - spawn_z) < 35.0) {
                bg[1].rel_z = 95.0;
            }
            ambulance = Vehicle{91101U, spawn_z, kLaneLeftX, 36.5, 36.5, 0.5, 1, true};
        } else if (name == "roadworks") {
            active_scenario = "roadworks";
            cancel_hazards();
            ambulance.active = false;
            denm_seq_rw = static_cast<std::uint16_t>((denm_seq_rw % 60000U) + 1U);
            roadworks = Vehicle{43005U, 185.0, kLaneCenterX, 0.0, 0.0, 0.0, 2, true};
        }
    }

    // Advance physics cleanly by dt (e.g. 1/60s), driven strictly closed-loop by QNX feedback!
    void step(double dt, const QnxFeedback& qnx) noexcept {
        // 1. Decide desired lane & desired cruising speed from QNX cits-advisor authority!
        double desired_speed = 25.0;
        double desired_lane = lane_plan.active ? lane_plan.target_x : ego_east_x;
        maneuver = "CRUISE_CENTER";

        const bool in_center = std::abs(ego_east_x - kLaneCenterX) < 0.25 && !lane_plan.active;
        const bool in_right  = std::abs(ego_east_x - kLaneRightX) < 0.25 && !lane_plan.active;
        const bool in_left   = std::abs(ego_east_x - kLaneLeftX) < 0.25 && !lane_plan.active;

        if (!qnx.qnx_alive || qnx.advisory == "UNKNOWN_DEGRADED") {
            desired_speed = std::min(ego_speed_mps, 16.0);
            maneuver = "HOLD_DEGRADED";
        } else if (qnx.advisory == "BRAKE_ADVISORY") {
            desired_speed = 2.0; // Firm closed-loop braking down to ~7 km/h!
            maneuver = "EMERGENCY_BRAKING";
        } else if (qnx.advisory == "EMERGENCY_VEHICLE") {
            if (in_right) {
                desired_speed = 13.0;
                maneuver = "YIELD_RIGHT_LANE";
            } else if (!lane_plan.active) {
                if (qnx.right_lane_clear && is_lane_safe_for_ego(kLaneRightX)) {
                    lane_plan.begin(ego_east_x, kLaneRightX);
                    desired_lane = kLaneRightX;
                    desired_speed = 14.0;
                    maneuver = "YIELDING_RIGHT";
                } else {
                    desired_speed = 15.0;
                    maneuver = "WAIT_RIGHT_GAP";
                }
            } else {
                desired_speed = 14.0;
                maneuver = "YIELDING_RIGHT";
            }
        } else if (qnx.advisory == "ROADWORKS") {
            const bool approaching_rw = roadworks.active && roadworks.rel_z > -20.0 && roadworks.rel_z < 145.0;
            if (approaching_rw) {
                if (in_left) {
                    desired_speed = 19.0;
                    maneuver = "PASSING_LEFT";
                } else if (!lane_plan.active) {
                    if (qnx.left_lane_clear && is_lane_safe_for_ego(kLaneLeftX)) {
                        lane_plan.begin(ego_east_x, kLaneLeftX);
                        desired_lane = kLaneLeftX;
                        desired_speed = 19.0;
                        maneuver = "CHANGING_LEFT";
                    } else {
                        desired_speed = (roadworks.rel_z < 65.0) ? 6.0 : 14.0;
                        maneuver = "WAIT_LEFT_GAP";
                    }
                } else {
                    desired_speed = 19.0;
                    maneuver = "CHANGING_LEFT";
                }
            }
        } else if (qnx.advisory == "CAUTION") {
            desired_speed = 14.0;
            maneuver = "CAUTION_SLOW";
        } else {
            // CLEAR_NOMINAL: smoothly merge back to center lane only when completely clear!
            if (!in_center && !lane_plan.active) {
                if (is_lane_safe_for_ego(kLaneCenterX)) {
                    lane_plan.begin(ego_east_x, kLaneCenterX);
                    desired_lane = kLaneCenterX;
                    maneuver = "MERGE_CENTER";
                } else {
                    maneuver = "HOLD_UNTIL_CLEAR";
                }
            } else if (lane_plan.active) {
                maneuver = "MERGING_SMOOTH";
            }
        }
        (void)desired_lane;

        // 2. Step Quintic Minimum-Jerk lateral planner -> silky C2 smooth lane-change & exact analytical yaw!
        if (lane_plan.active) {
            const auto [nx, nvx] = lane_plan.step(dt);
            ego_east_x = nx;
            ego_lat_vel = nvx;
        } else {
            ego_lat_vel = 0.0;
        }
        const double target_yaw = std::atan2(-ego_lat_vel, std::max(ego_speed_mps, 6.0));
        ego_yaw_rad += (target_yaw - ego_yaw_rad) * std::min(1.0, dt * 10.0);

        // 3. Step Ego longitudinal speed via IDM (guarantees Ego NEVER rear-ends any lead car/truck!)
        const auto [ego_gap, ego_dv] = nearest_front_for_ego();
        double a_ego = idm_accel(ego_speed_mps, desired_speed, ego_gap, ego_dv, 3.6, 5.5, 16.0, 1.3);
        if (qnx.advisory == "BRAKE_ADVISORY") {
            a_ego = std::min(a_ego, -6.5);
        }
        ego_accel_mps2 = a_ego;
        ego_speed_mps = std::clamp(ego_speed_mps + a_ego * dt, 0.0, 34.0);

        // 4. Advance active hazards with strict non-penetration bounds
        if (eebl.active) {
            const double a_eb = (eebl.speed_mps > 2.0) ? -6.5 : 0.0;
            eebl.speed_mps = std::max(2.0, eebl.speed_mps + a_eb * dt);
            eebl.rel_z += (eebl.speed_mps - ego_speed_mps) * dt;
            if (std::abs(eebl.east_x - ego_east_x) < kLateralOverlapM && eebl.rel_z < kHardMinGapZ) {
                eebl.rel_z = kHardMinGapZ;
                ego_speed_mps = std::min(ego_speed_mps, eebl.speed_mps);
            }
        }

        if (ambulance.active) {
            ambulance.rel_z += (ambulance.speed_mps - ego_speed_mps) * dt;
            if (ambulance.rel_z > 150.0) {
                ambulance.active = false;
            }
        }

        if (roadworks.active) {
            roadworks.rel_z -= ego_speed_mps * dt;
            if (std::abs(roadworks.east_x - ego_east_x) < kLateralOverlapM &&
                roadworks.rel_z > 0.0 && roadworks.rel_z < kHardMinGapZ) {
                roadworks.rel_z = kHardMinGapZ;
                ego_speed_mps = 0.0;
            }
            if (roadworks.rel_z < -48.0) {
                pending_cancels.push_back({43005U, denm_seq_rw, 3U, 0U, roadworks.rel_z, roadworks.east_x, false});
                roadworks.active = false;
            }
        }

        // 5. Advance background traffic with FULL IDM collision-avoidance against Ego + hazards + each other!
        for (std::size_t idx = 0; idx < bg.size(); ++idx) {
            auto& c = bg[idx];
            if (!c.active) continue;

            double min_gap = 999.0;
            double rel_dv = 0.0;
            auto check_front = [&](double fz, double fx, double fspd) noexcept {
                if (std::abs(fx - c.east_x) >= kLateralOverlapM) return;
                if (fz <= c.rel_z) return;
                const double g = (fz - c.rel_z) - kVehicleLengthM;
                if (g < min_gap) {
                    min_gap = g;
                    rel_dv = c.speed_mps - fspd;
                }
            };
            // Check Ego (including BOTH Ego's current lane AND destination lane while changing lanes!)
            check_front(0.0, ego_east_x, ego_speed_mps);
            if (lane_plan.active) {
                check_front(0.0, lane_plan.target_x, ego_speed_mps);
            }
            if (eebl.active) check_front(eebl.rel_z, eebl.east_x, eebl.speed_mps);
            if (roadworks.active) check_front(roadworks.rel_z, roadworks.east_x, 0.0);
            if (ambulance.active) check_front(ambulance.rel_z, ambulance.east_x, ambulance.speed_mps);
            for (std::size_t j = 0; j < bg.size(); ++j) {
                if (j != idx && bg[j].active) check_front(bg[j].rel_z, bg[j].east_x, bg[j].speed_mps);
            }

            // If Ambulance approaches closely from behind in same lane, gently accelerate clear
            double v0 = c.desired_mps;
            if (ambulance.active && std::abs(ambulance.east_x - c.east_x) < kLateralOverlapM &&
                c.rel_z > ambulance.rel_z && (c.rel_z - ambulance.rel_z) < 55.0) {
                v0 = std::max(v0, ambulance.speed_mps + 2.0);
            }

            const double a = idm_accel(c.speed_mps, v0, min_gap, rel_dv, 3.0, 5.0, 14.0, 1.2);
            c.accel_mps2 = a;
            c.speed_mps = std::clamp(c.speed_mps + a * dt, 0.0, 42.0);
            c.rel_z += (c.speed_mps - ego_speed_mps) * dt;

            // Hard non-penetration clamp against Ego if sharing lane
            if (std::abs(c.east_x - ego_east_x) < kLateralOverlapM) {
                if (c.rel_z < 0.0 && c.rel_z > -kHardMinGapZ) {
                    c.rel_z = -kHardMinGapZ;
                    c.speed_mps = std::min(c.speed_mps, ego_speed_mps);
                } else if (c.rel_z >= 0.0 && c.rel_z < kHardMinGapZ) {
                    c.rel_z = kHardMinGapZ;
                    ego_speed_mps = std::min(ego_speed_mps, c.speed_mps);
                }
            }

            // Safe wrap-around respawn ONLY at unoccupied longitudinal coordinates (>= 45m clear!)
            if (c.rel_z > 195.0) {
                double z_try = -52.0;
                if (ambulance.active && std::abs(ambulance.east_x - c.east_x) < kLateralOverlapM &&
                    std::abs(ambulance.rel_z - z_try) < 45.0) {
                    z_try = ambulance.rel_z - 55.0;
                }
                c.rel_z = z_try;
                c.speed_mps = c.desired_mps;
            } else if (c.rel_z < -68.0) {
                double z_try = 185.0;
                if (roadworks.active && std::abs(roadworks.east_x - c.east_x) < kLateralOverlapM &&
                    std::abs(roadworks.rel_z - z_try) < 45.0) {
                    z_try = roadworks.rel_z + 55.0;
                }
                c.rel_z = z_try;
                c.speed_mps = c.desired_mps;
            }
        }
    }

    // Verification helper: returns true if ANY two active vehicles violate physical bounding-box clearance!
    [[nodiscard]] bool has_collision() const noexcept {
        struct Box { double z; double x; };
        std::vector<Box> boxes;
        boxes.push_back({0.0, ego_east_x});
        for (const auto& c : bg) if (c.active) boxes.push_back({c.rel_z, c.east_x});
        if (eebl.active) boxes.push_back({eebl.rel_z, eebl.east_x});
        if (ambulance.active) boxes.push_back({ambulance.rel_z, ambulance.east_x});
        if (roadworks.active) boxes.push_back({roadworks.rel_z, roadworks.east_x});

        for (std::size_t i = 0; i < boxes.size(); ++i) {
            for (std::size_t j = i + 1; j < boxes.size(); ++j) {
                if (std::abs(boxes[i].x - boxes[j].x) < 2.0 &&
                    std::abs(boxes[i].z - boxes[j].z) < 6.0) {
                    return true;
                }
            }
        }
        return false;
    }
};

} // namespace cits::sim
