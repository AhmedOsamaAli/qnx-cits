#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace cits::sim {

inline constexpr double kLaneWidthM       = 3.7;
inline constexpr double kLaneLeftX        = -3.7; // West = Viewer Left
inline constexpr double kLaneCenterX      = 0.0;
inline constexpr double kLaneRightX       = 3.7;  // East = Viewer Right
inline constexpr double kVehicleLengthM   = 5.4;
inline constexpr double kHardMinGapZ      = 9.0;  // Strict non-penetration center-to-center floor
inline constexpr double kLateralOverlapM  = 2.25;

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
    std::uint16_t denm_seq{1};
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
//   s(u)  = 10u^3 - 15u^4 + 6u^5  (zero velocity & zero acceleration at endpoints -> C2 smooth!)
struct QuinticLanePlanner {
    double start_x{0.0};
    double target_x{0.0};
    double elapsed_s{0.0};
    double duration_s{2.1};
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

// Pure C++20 60 Hz Composable Multi-Hazard IDM Collision-Free Autobahn Simulator.
// Supports arbitrary combinations: Roadworks + Ambulance, 2-3x Ambulance convoy,
// 2-3x staggered Roadworks zones, and EEBL simultaneously — with unified 3-lane arbitration!
class TrafficSim {
public:
    static constexpr std::size_t kMaxBgCars     = 2U;
    static constexpr std::size_t kMaxAmbulances = 3U;
    static constexpr std::size_t kMaxRoadworks  = 3U;

    double ego_east_x{0.0};
    double ego_lat_vel{0.0};
    double ego_speed_mps{25.0};
    double ego_yaw_rad{0.0};
    double ego_accel_mps2{0.0};
    std::string active_scenario{"nominal"};
    std::string maneuver{"CRUISE_CENTER"};

    QuinticLanePlanner lane_plan{};
    std::array<Vehicle, kMaxBgCars>     bg{};
    std::array<Vehicle, kMaxAmbulances> ambulances{};
    std::array<Vehicle, kMaxRoadworks>  roadworks{};
    Vehicle eebl{};

    std::uint16_t denm_seq_counter{7U};
    std::size_t   rw_spawn_toggle{0U};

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
        bg[0] = Vehicle{41001U, 0U, 75.0,  kLaneRightX, 20.5, 20.5, 0.0, 0, true};
        bg[1] = Vehicle{41002U, 0U, -42.0, kLaneLeftX,  29.5, 29.5, 0.0, 0, true};
        for (std::size_t i = 0; i < kMaxAmbulances; ++i) {
            ambulances[i].id = static_cast<std::uint32_t>(91101U + i);
            ambulances[i].role = 1;
            ambulances[i].active = false;
        }
        for (std::size_t i = 0; i < kMaxRoadworks; ++i) {
            roadworks[i].id = static_cast<std::uint32_t>(43005U + i);
            roadworks[i].role = 2;
            roadworks[i].active = false;
        }
        eebl.id = 42007U;
        eebl.role = 3;
        eebl.active = false;
    }

    template <typename Fn>
    void for_each_active_vehicle(Fn&& fn) const noexcept {
        for (const auto& c : bg)         if (c.active) fn(c);
        for (const auto& a : ambulances) if (a.active) fn(a);
        for (const auto& r : roadworks)  if (r.active) fn(r);
        if (eebl.active) fn(eebl);
    }

    [[nodiscard]] std::size_t active_ambulance_count() const noexcept {
        std::size_t n = 0;
        for (const auto& a : ambulances) if (a.active) ++n;
        return n;
    }

    [[nodiscard]] std::size_t active_roadworks_count() const noexcept {
        std::size_t n = 0;
        for (const auto& r : roadworks) if (r.active) ++n;
        return n;
    }

    [[nodiscard]] static double snap_lane(double x) noexcept {
        if (x < -1.85) return kLaneLeftX;
        if (x > 1.85)  return kLaneRightX;
        return kLaneCenterX;
    }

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

    // Check BOTH instantaneous clearance AND 3-second future TTC gap before entering target_x!
    [[nodiscard]] bool is_lane_safe_for_ego(double target_x) const noexcept {
        bool safe = true;
        for_each_active_vehicle([&](const Vehicle& v) noexcept {
            if (!safe) return;
            if (std::abs(v.east_x - target_x) >= kLateralOverlapM + 0.35) return;
            if (v.rel_z >= -24.0 && v.rel_z <= 28.0) { safe = false; return; }
            const double rel_v = v.speed_mps - ego_speed_mps;
            for (double t = 0.5; t <= 3.0; t += 0.5) {
                const double z_fut = v.rel_z + rel_v * t;
                if (z_fut >= -16.0 && z_fut <= 18.0) { safe = false; return; }
            }
        });
        return safe;
    }

    // Check if an active Ambulance is reserving lane_x (approaching behind or alongside).
    [[nodiscard]] bool lane_has_emergency_corridor(double lane_x) const noexcept {
        for (const auto& a : ambulances) {
            if (a.active && std::abs(a.east_x - lane_x) < 1.8 && a.rel_z >= -165.0 && a.rel_z <= 38.0) {
                return true;
            }
        }
        return false;
    }

    // Check if lane_x has a stationary Roadworks truck blocking ahead within lookahead.
    [[nodiscard]] bool lane_has_roadworks_ahead(double lane_x, double max_z = 135.0) const noexcept {
        for (const auto& r : roadworks) {
            if (r.active && std::abs(r.east_x - lane_x) < 1.8 && r.rel_z >= -18.0 && r.rel_z <= max_z) {
                return true;
            }
        }
        return false;
    }

    // Check if lane_x has an EEBL braking vehicle ahead.
    [[nodiscard]] bool lane_has_eebl_ahead(double lane_x) const noexcept {
        return eebl.active && std::abs(eebl.east_x - lane_x) < 1.8 && eebl.rel_z >= -12.0 && eebl.rel_z <= 110.0;
    }

    [[nodiscard]] std::pair<double, double> nearest_front_for_ego() const noexcept {
        double best_gap = 999.0;
        double best_dv = 0.0;
        for_each_active_vehicle([&](const Vehicle& v) noexcept {
            if (v.rel_z <= 0.0) return;
            const bool overlaps_cur = std::abs(v.east_x - ego_east_x) < kLateralOverlapM;
            const bool overlaps_tgt = lane_plan.active && (std::abs(v.east_x - lane_plan.target_x) < kLateralOverlapM);
            if (!overlaps_cur && !overlaps_tgt) return;
            const double gap = v.rel_z - kVehicleLengthM;
            if (gap < best_gap) {
                best_gap = gap;
                best_dv = ego_speed_mps - v.speed_mps;
            }
        });
        return {best_gap, best_dv};
    }

    void cancel_all_hazards() {
        if (eebl.active) {
            pending_cancels.push_back({eebl.id, eebl.denm_seq, 99U, 1U, eebl.rel_z, eebl.east_x, true});
            eebl.active = false;
        }
        for (auto& r : roadworks) {
            if (r.active) {
                pending_cancels.push_back({r.id, r.denm_seq, 3U, 0U, r.rel_z, r.east_x, false});
                r.active = false;
            }
        }
        for (auto& a : ambulances) {
            a.active = false;
        }
        rw_spawn_toggle = 0U;
    }

    void refresh_scenario_label() {
        const bool has_eb = eebl.active;
        const std::size_t n_amb = active_ambulance_count();
        const std::size_t n_rw = active_roadworks_count();
        if (!has_eb && n_amb == 0 && n_rw == 0) {
            active_scenario = "nominal";
            return;
        }
        std::string s;
        if (has_eb) s += "EEBL";
        if (n_amb > 0) {
            if (!s.empty()) s += "+";
            s += (n_amb > 1) ? (std::to_string(n_amb) + "xAMB") : "AMB";
        }
        if (n_rw > 0) {
            if (!s.empty()) s += "+";
            s += (n_rw > 1) ? (std::to_string(n_rw) + "xRW") : "RW";
        }
        active_scenario = s;
    }

    // COMPOSABLE triggers: clicking Roadworks + Ambulance or 2x Ambulance or 2x Roadworks
    // builds realistic multi-event Autobahn scenarios instead of erasing existing events!
    std::string trigger(const std::string& name) {
        if (name == "nominal" || name == "cancel_denm") {
            cancel_all_hazards();
            active_scenario = "nominal";
            return "Cleared all hazards — returning to multi-car Autobahn cruise";
        }

        if (name == "eebl") {
            if (eebl.active) {
                pending_cancels.push_back({eebl.id, eebl.denm_seq, 99U, 1U, eebl.rel_z, eebl.east_x, true});
                eebl.active = false;
            }
            denm_seq_counter = static_cast<std::uint16_t>((denm_seq_counter % 60000U) + 1U);
            const double lane_x = snap_lane(ego_east_x);
            double spawn_z = 44.0;
            // Guarantee >= 24m clearance from every vehicle in lane_x (never spawn overlapping!)
            for (int tries = 0; tries < 8; ++tries) {
                bool clash = false;
                for_each_active_vehicle([&](const Vehicle& v) {
                    if (std::abs(v.east_x - lane_x) < kLateralOverlapM && std::abs(v.rel_z - spawn_z) < 24.0) {
                        clash = true;
                    }
                });
                if (!clash) break;
                spawn_z += 28.0;
            }
            eebl = Vehicle{42007U, denm_seq_counter, spawn_z, lane_x, 16.0, 10.0, -6.0, 3, true};
            refresh_scenario_label();
            return "EEBL hard-braking lead vehicle spawned " + std::to_string(static_cast<int>(spawn_z)) + "m ahead in Ego lane";
        }

        if (name == "ambulance") {
            Vehicle* slot = nullptr;
            double rearmost_z = -60.0;
            double convoy_lane = kLaneLeftX;
            bool has_convoy = false;
            for (auto& a : ambulances) {
                if (a.active) {
                    rearmost_z = std::min(rearmost_z, a.rel_z);
                    convoy_lane = a.east_x;
                    has_convoy = true;
                } else if (slot == nullptr) {
                    slot = &a;
                }
            }
            if (slot == nullptr) {
                slot = &ambulances[0];
                for (auto& a : ambulances) {
                    if (a.rel_z > slot->rel_z) slot = &a;
                }
                slot->active = false;
            }
            // Spawn in Ego's own lane when clear of roadworks so Ego visibly yields the exact lane
            // the rescue convoy rushes through (fall back to open Left express lane if roadworks blocks it).
            double amb_lane = has_convoy ? convoy_lane : snap_lane(ego_east_x);
            if (!has_convoy && (lane_has_roadworks_ahead(amb_lane, 280.0) || lane_has_eebl_ahead(amb_lane))) {
                amb_lane = kLaneLeftX;
            }
            double spawn_z = (active_ambulance_count() == 0) ? -125.0 : std::min(-125.0, rearmost_z - 55.0);
            for (int tries = 0; tries < 8; ++tries) {
                bool clash = false;
                for_each_active_vehicle([&](const Vehicle& v) {
                    if (std::abs(v.east_x - amb_lane) < kLateralOverlapM && std::abs(v.rel_z - spawn_z) < 28.0) {
                        clash = true;
                    }
                });
                if (!clash) break;
                spawn_z -= 35.0;
            }
            *slot = Vehicle{slot->id, 0U, spawn_z, amb_lane, 36.5, 36.5, 0.5, 1, true};
            refresh_scenario_label();
            const auto cnt = active_ambulance_count();
            const std::string lname = (amb_lane < -1.0) ? "left lane" : ((amb_lane > 1.0) ? "right lane" : "center lane");
            return (cnt > 1)
                ? ("Emergency Convoy (" + std::to_string(cnt) + " Ambulances) rushing " + lname + "!")
                : ("Emergency Ambulance rushing " + lname + " (131 km/h)");
        }

        if (name == "roadworks") {
            Vehicle* slot = nullptr;
            double farthest_z = 60.0;
            for (auto& r : roadworks) {
                if (r.active) {
                    farthest_z = std::max(farthest_z, r.rel_z);
                } else if (slot == nullptr) {
                    slot = &r;
                }
            }
            if (slot == nullptr) {
                slot = &roadworks[0];
                for (auto& r : roadworks) {
                    if (r.rel_z < slot->rel_z) slot = &r;
                }
                pending_cancels.push_back({slot->id, slot->denm_seq, 3U, 0U, slot->rel_z, slot->east_x, false});
                slot->active = false;
            }
            denm_seq_counter = static_cast<std::uint16_t>((denm_seq_counter % 60000U) + 1U);
            const double lane_x = (rw_spawn_toggle % 2U == 0U) ? kLaneCenterX : kLaneRightX;
            ++rw_spawn_toggle;
            double spawn_z = (active_roadworks_count() == 0) ? 175.0 : std::max(175.0, farthest_z + 115.0);
            for (int tries = 0; tries < 8; ++tries) {
                bool clash = false;
                for_each_active_vehicle([&](const Vehicle& v) {
                    if (std::abs(v.east_x - lane_x) < kLateralOverlapM && std::abs(v.rel_z - spawn_z) < 28.0) {
                        clash = true;
                    }
                });
                if (!clash) break;
                spawn_z += 35.0;
            }
            *slot = Vehicle{slot->id, denm_seq_counter, spawn_z, lane_x, 0.0, 0.0, 0.0, 2, true};
            refresh_scenario_label();
            const std::string lname = (lane_x > 1.0) ? "Right lane" : "Center lane";
            return "Autobahn Roadworks #" + std::to_string(slot->id) + " placed in " + lname +
                   " (" + std::to_string(static_cast<int>(spawn_z)) + "m ahead)";
        }

        return "Unknown scenario";
    }

    // Unified 3-Lane Multi-Hazard Safety & Priority Arbitrator (handles EVERY combination logically!)
    void step(double dt, const QnxFeedback& qnx) noexcept {
        const double cur_lane = snap_lane(ego_east_x);
        const bool emg_active = (qnx.advisory == "EMERGENCY_VEHICLE") ||
                                lane_has_emergency_corridor(kLaneLeftX) ||
                                lane_has_emergency_corridor(kLaneCenterX) ||
                                lane_has_emergency_corridor(kLaneRightX);
        const bool cur_has_rw = lane_has_roadworks_ahead(cur_lane, 140.0);
        const bool cur_has_eb = lane_has_eebl_ahead(cur_lane);
        const bool cur_has_emg = lane_has_emergency_corridor(cur_lane);

        double desired_speed = 25.0;
        maneuver = "CRUISE_CENTER";

        auto qnx_allows_step_to = [&](double dest_x) noexcept -> bool {
            if (dest_x < ego_east_x - 1.0 && !qnx.left_lane_clear) return false;
            if (dest_x > ego_east_x + 1.0 && !qnx.right_lane_clear) return false;
            // Multi-lane crossing (e.g., Left -> Right) must also ensure Center lane is safe!
            if (std::abs(dest_x - ego_east_x) > 5.0 && !is_lane_safe_for_ego(kLaneCenterX)) return false;
            return is_lane_safe_for_ego(dest_x);
        };

        if (!qnx.qnx_alive || qnx.advisory == "UNKNOWN_DEGRADED") {
            desired_speed = std::min(ego_speed_mps, 16.0);
            maneuver = "HOLD_DEGRADED";
        } else if (qnx.advisory == "BRAKE_ADVISORY" || cur_has_eb) {
            // Highest longitudinal priority: hard highway braking down to moving 38 km/h safety buffer
            desired_speed = 10.5;
            maneuver = emg_active ? "BRAKE_HOLD_CORRIDOR" : "EMERGENCY_BRAKING";
        } else {
            // Score all 3 lanes {Left, Center, Right} for logical multi-hazard arbitration!
            // Priority rules:
            //   1) NEVER enter or stay in a lane with an approaching Ambulance (yield corridor!)
            //   2) Avoid any lane blocked by Roadworks ahead within 140m
            //   3) When Ambulance is approaching Left AND Center has Roadworks:
            //      -> Prefer Right lane if Right is unobstructed by Roadworks!
            //      -> If Right ALSO has Roadworks right here, hold/slow safely until Ambulance passes,
            //         then pass Left!
            //   4) When no hazards active, smoothly prefer Center lane.
            constexpr std::array<double, 3> kLanes = {{kLaneLeftX, kLaneCenterX, kLaneRightX}};
            double best_lane = cur_lane;
            double best_cost = 1e9;

            for (const double lx : kLanes) {
                double cost = 0.0;
                if (lane_has_emergency_corridor(lx)) cost += 1000.0; // Strictly vacate Ambulance lane!
                if (lane_has_roadworks_ahead(lx, 140.0)) cost += 500.0;
                if (lane_has_eebl_ahead(lx)) cost += 600.0;
                // Mild preference for right lane during active emergency corridor so we yield cleanly
                if (emg_active && lx == kLaneRightX) cost -= 25.0;
                // Mild preference for center lane when nominal
                if (!emg_active && lx == kLaneCenterX) cost -= 15.0;
                // Hysteresis bonus to stay in current lane if already unobstructed
                if (std::abs(lx - cur_lane) < 0.5) cost -= 5.0;

                if (cost < best_cost) {
                    best_cost = cost;
                    best_lane = lx;
                }
            }

            if (lane_plan.active) {
                // Smoothly finish active Quintic S-curve maneuver
                desired_speed = emg_active ? 14.0 : 19.5;
                maneuver = (lane_plan.target_x > lane_plan.start_x) ? "YIELDING_RIGHT" : "PASSING_LEFT";
            } else if (std::abs(best_lane - cur_lane) > 0.5 && best_cost < 400.0) {
                // Desired lane is open — check QNX blind-spot clearance & 3s dynamic TTC gap first!
                if (qnx_allows_step_to(best_lane)) {
                    lane_plan.begin(ego_east_x, best_lane);
                    desired_speed = emg_active ? 14.0 : 19.5;
                    maneuver = (best_lane > cur_lane) ? "YIELDING_RIGHT" : "PASSING_LEFT";
                } else {
                    // Adjacent lane has traffic right now -> hold current lane & slow smoothly for gap!
                    desired_speed = (cur_has_rw || cur_has_emg) ? 8.0 : 15.0;
                    maneuver = (best_lane > cur_lane) ? "WAIT_RIGHT_GAP" : "WAIT_LEFT_GAP";
                }
            } else if (best_cost >= 400.0) {
                // Every non-emergency lane temporarily obstructed (e.g. Roadworks + Ambulance together):
                // Slow safely in current lane until Ambulance clears Left, then pass!
                desired_speed = 6.0;
                maneuver = "HOLD_FOR_CORRIDOR";
            } else {
                // Current lane is the optimal unobstructed lane
                if (emg_active && cur_lane == kLaneRightX) {
                    desired_speed = 13.5;
                    maneuver = "YIELD_RIGHT_LANE";
                } else if (active_roadworks_count() > 0 && cur_lane != kLaneCenterX) {
                    desired_speed = 19.5;
                    maneuver = (cur_lane == kLaneLeftX) ? "PASSING_LEFT" : "PASSING_RIGHT";
                } else {
                    desired_speed = (qnx.advisory == "CAUTION") ? 15.0 : 25.0;
                    maneuver = "CRUISE_CENTER";
                }
            }
        }

        // 2. Step Quintic Minimum-Jerk lateral planner -> C2 smooth steering + analytical yaw!
        if (lane_plan.active) {
            const auto [nx, nvx] = lane_plan.step(dt);
            ego_east_x = nx;
            ego_lat_vel = nvx;
        } else {
            ego_lat_vel = 0.0;
        }
        const double target_yaw = std::atan2(-ego_lat_vel, std::max(ego_speed_mps, 6.0));
        ego_yaw_rad += (target_yaw - ego_yaw_rad) * std::min(1.0, dt * 10.0);

        // 3. Step Ego longitudinal speed via IDM (never rear-ends any vehicle/truck!)
        const auto [ego_gap, ego_dv] = nearest_front_for_ego();
        const double idm_s0 = (qnx.advisory == "BRAKE_ADVISORY" || cur_has_eb) ? 10.0 : 16.0;
        const double idm_T  = (qnx.advisory == "BRAKE_ADVISORY" || cur_has_eb) ? 0.85 : 1.3;
        double a_ego = idm_accel(ego_speed_mps, desired_speed, ego_gap, ego_dv, 3.6, 5.5, idm_s0, idm_T);
        if (qnx.advisory == "BRAKE_ADVISORY" && (ego_speed_mps > desired_speed + 0.5 || ego_gap < 18.0)) {
            a_ego = std::min(a_ego, -6.2);
        }
        ego_accel_mps2 = a_ego;
        ego_speed_mps = std::clamp(ego_speed_mps + a_ego * dt, 0.0, 34.0);

        // 4. Advance EEBL lead car (hard highway braking down to moving 36 km/h traffic shockwave)
        if (eebl.active) {
            const double a_eb = (eebl.speed_mps > 10.0) ? -6.0 : 0.0;
            eebl.speed_mps = std::max(10.0, eebl.speed_mps + a_eb * dt);
            eebl.rel_z += (eebl.speed_mps - ego_speed_mps) * dt;
            if (std::abs(eebl.east_x - ego_east_x) < kLateralOverlapM &&
                eebl.rel_z > 0.0 && eebl.rel_z < kHardMinGapZ) {
                eebl.rel_z = kHardMinGapZ;
                ego_speed_mps = std::min(ego_speed_mps, eebl.speed_mps);
            }
        }

        // 5. Advance all active Ambulances with IDM convoy headway between them!
        for (std::size_t i = 0; i < kMaxAmbulances; ++i) {
            auto& a = ambulances[i];
            if (!a.active) continue;
            double min_gap = 999.0;
            double rel_dv = 0.0;
            // Check ALL vehicles ahead in the ambulance's lane (other ambulances, Ego, EEBL, bg, roadworks)
            auto amb_check = [&](double fz, double fx, double fspd) noexcept {
                if (std::abs(fx - a.east_x) >= kLateralOverlapM) return;
                if (fz <= a.rel_z) return;
                const double g = (fz - a.rel_z) - kVehicleLengthM;
                if (g < min_gap) { min_gap = g; rel_dv = a.speed_mps - fspd; }
            };
            for (std::size_t j = 0; j < kMaxAmbulances; ++j) {
                if (i != j && ambulances[j].active) amb_check(ambulances[j].rel_z, ambulances[j].east_x, ambulances[j].speed_mps);
            }
            amb_check(0.0, ego_east_x, ego_speed_mps);
            if (eebl.active) amb_check(eebl.rel_z, eebl.east_x, eebl.speed_mps);
            for (const auto& c : bg)        if (c.active) amb_check(c.rel_z, c.east_x, c.speed_mps);
            for (const auto& r : roadworks) if (r.active) amb_check(r.rel_z, r.east_x, 0.0);

            const double aa = idm_accel(a.speed_mps, a.desired_mps, min_gap, rel_dv, 4.0, 6.0, 18.0, 1.0);
            a.speed_mps = std::clamp(a.speed_mps + aa * dt, 0.0, 42.0);
            a.rel_z += (a.speed_mps - ego_speed_mps) * dt;
            if (std::abs(a.east_x - ego_east_x) < kLateralOverlapM) {
                if (a.rel_z < 0.0 && a.rel_z > -kHardMinGapZ) {
                    a.rel_z = -kHardMinGapZ;
                    a.speed_mps = std::min(a.speed_mps, ego_speed_mps);
                } else if (a.rel_z >= 0.0 && a.rel_z < kHardMinGapZ) {
                    a.rel_z = kHardMinGapZ;
                    ego_speed_mps = std::min(ego_speed_mps, a.speed_mps);
                }
            }
            if (a.rel_z > 155.0) {
                a.active = false;
                refresh_scenario_label();
            }
        }

        // 6. Advance all active Roadworks trucks
        for (auto& r : roadworks) {
            if (!r.active) continue;
            r.rel_z -= ego_speed_mps * dt;
            if (std::abs(r.east_x - ego_east_x) < kLateralOverlapM &&
                r.rel_z > 0.0 && r.rel_z < kHardMinGapZ) {
                r.rel_z = kHardMinGapZ;
                ego_speed_mps = 0.0;
            }
            if (r.rel_z < -50.0) {
                pending_cancels.push_back({r.id, r.denm_seq, 3U, 0U, r.rel_z, r.east_x, false});
                r.active = false;
                refresh_scenario_label();
            }
        }

        // 7. Advance background cruising traffic with FULL IDM collision avoidance against ALL vehicles!
        for (std::size_t idx = 0; idx < kMaxBgCars; ++idx) {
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
            check_front(0.0, ego_east_x, ego_speed_mps);
            if (lane_plan.active) check_front(0.0, lane_plan.target_x, ego_speed_mps);
            if (eebl.active) check_front(eebl.rel_z, eebl.east_x, eebl.speed_mps);
            for (const auto& r : roadworks)  if (r.active) check_front(r.rel_z, r.east_x, 0.0);
            for (const auto& a : ambulances) if (a.active) check_front(a.rel_z, a.east_x, a.speed_mps);
            for (std::size_t j = 0; j < kMaxBgCars; ++j) {
                if (j != idx && bg[j].active) check_front(bg[j].rel_z, bg[j].east_x, bg[j].speed_mps);
            }

            // Gently speed up clear if an ambulance approaches closely behind in our lane
            double v0 = c.desired_mps;
            for (const auto& a : ambulances) {
                if (a.active && std::abs(a.east_x - c.east_x) < kLateralOverlapM &&
                    c.rel_z > a.rel_z && (c.rel_z - a.rel_z) < 60.0) {
                    v0 = std::max(v0, a.speed_mps + 2.5);
                }
            }

            const double a = idm_accel(c.speed_mps, v0, min_gap, rel_dv, 3.2, 5.5, 14.0, 1.2);
            c.accel_mps2 = a;
            c.speed_mps = std::clamp(c.speed_mps + a * dt, 0.0, 42.0);
            c.rel_z += (c.speed_mps - ego_speed_mps) * dt;

            // Strict non-penetration floor against Ego + all stationary trucks
            if (std::abs(c.east_x - ego_east_x) < kLateralOverlapM) {
                if (c.rel_z < 0.0 && c.rel_z > -kHardMinGapZ) {
                    c.rel_z = -kHardMinGapZ;
                    c.speed_mps = std::min(c.speed_mps, ego_speed_mps);
                } else if (c.rel_z >= 0.0 && c.rel_z < kHardMinGapZ) {
                    c.rel_z = kHardMinGapZ;
                    ego_speed_mps = std::min(ego_speed_mps, c.speed_mps);
                }
            }
            for (const auto& r : roadworks) {
                if (r.active && std::abs(c.east_x - r.east_x) < kLateralOverlapM) {
                    if (c.rel_z < r.rel_z && (r.rel_z - c.rel_z) < kHardMinGapZ) {
                        c.rel_z = r.rel_z - kHardMinGapZ;
                        c.speed_mps = 0.0;
                    }
                }
            }

            // Safe wrap-around respawn ONLY in guaranteed clear slots (>= 45m away from all cars!)
            auto is_z_clear = [&](double z_cand) noexcept -> bool {
                if (std::abs(c.east_x - ego_east_x) < kLateralOverlapM && std::abs(z_cand) < 35.0) return false;
                bool ok = true;
                for_each_active_vehicle([&](const Vehicle& v) noexcept {
                    if (&v == &c) return;
                    if (std::abs(v.east_x - c.east_x) < kLateralOverlapM && std::abs(v.rel_z - z_cand) < 42.0) {
                        ok = false;
                    }
                });
                return ok;
            };
            if (c.rel_z > 195.0) {
                for (double cand : {-52.0, -95.0, -140.0, -195.0}) {
                    if (is_z_clear(cand)) { c.rel_z = cand; c.speed_mps = c.desired_mps; break; }
                }
            } else if (c.rel_z < -68.0) {
                for (double cand : {185.0, 235.0, 290.0, 350.0}) {
                    if (is_z_clear(cand)) { c.rel_z = cand; c.speed_mps = c.desired_mps; break; }
                }
            }
        }

        // 8. Global mathematical non-penetration invariant across ALL active vehicle pairs!
        // Guarantees 0 physical collisions under ANY sequence or timing of rapid clicks.
        enforce_non_penetration();
    }

    void enforce_non_penetration() noexcept {
        std::array<Vehicle*, 9> all{};
        std::size_t n = 0;
        for (auto& r : roadworks)  if (r.active) all[n++] = &r;
        if (eebl.active) all[n++] = &eebl;
        for (auto& a : ambulances) if (a.active) all[n++] = &a;
        for (auto& c : bg)         if (c.active) all[n++] = &c;

        for (int pass = 0; pass < 2; ++pass) {
            // Pairwise vehicle-to-Ego check
            for (std::size_t i = 0; i < n; ++i) {
                Vehicle& v = *all[i];
                if (std::abs(v.east_x - ego_east_x) < kLateralOverlapM && std::abs(v.rel_z) < kHardMinGapZ) {
                    if (v.rel_z >= 0.0) {
                        v.rel_z = kHardMinGapZ;
                        ego_speed_mps = std::min(ego_speed_mps, v.speed_mps);
                    } else {
                        v.rel_z = -kHardMinGapZ;
                        v.speed_mps = std::min(v.speed_mps, ego_speed_mps);
                    }
                }
            }
            // Pairwise vehicle-to-vehicle check (rear vehicle yields behind lead vehicle)
            for (std::size_t i = 0; i < n; ++i) {
                for (std::size_t j = i + 1; j < n; ++j) {
                    Vehicle& a = *all[i];
                    Vehicle& b = *all[j];
                    if (std::abs(a.east_x - b.east_x) >= kLateralOverlapM) continue;
                    const double dz = b.rel_z - a.rel_z;
                    if (std::abs(dz) >= kHardMinGapZ) continue;
                    // Stationary roadworks (role == 2) never gets pushed backwards; dynamic car stops behind it
                    if (a.role == 2 && b.role != 2) {
                        b.rel_z = (dz >= 0.0) ? (a.rel_z + kHardMinGapZ) : (a.rel_z - kHardMinGapZ);
                        if (dz < 0.0) b.speed_mps = 0.0;
                    } else if (b.role == 2 && a.role != 2) {
                        a.rel_z = (dz >= 0.0) ? (b.rel_z - kHardMinGapZ) : (b.rel_z + kHardMinGapZ);
                        if (dz >= 0.0) a.speed_mps = 0.0;
                    } else if (dz >= 0.0) {
                        a.rel_z = b.rel_z - kHardMinGapZ;
                        a.speed_mps = std::min(a.speed_mps, b.speed_mps);
                    } else {
                        b.rel_z = a.rel_z - kHardMinGapZ;
                        b.speed_mps = std::min(b.speed_mps, a.speed_mps);
                    }
                }
            }
        }
    }

    // Strict bounding-box collision detector used by automated stress tests!
    [[nodiscard]] bool has_collision() const noexcept {
        struct Box { double z; double x; };
        std::vector<Box> boxes;
        boxes.push_back({0.0, ego_east_x});
        for_each_active_vehicle([&](const Vehicle& v) {
            boxes.push_back({v.rel_z, v.east_x});
        });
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
