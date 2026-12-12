#include "cits/advisor_fsm.hpp"
#include "cits/plausibility.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cits {

namespace {

[[nodiscard]] std::int64_t round_scaled(double val, double scale) noexcept {
    if (!std::isfinite(val)) {
        return 0;
    }
    return static_cast<std::int64_t>(std::llround(val * scale));
}

[[nodiscard]] bool is_emergency_station(const TrackedStation& s) noexcept {
    return (s.valid_mask & ipc::kValidSpecialRole) != 0U &&
           s.special_role == static_cast<std::uint8_t>(ipc::SpecialVehicleRole::Emergency);
}

[[nodiscard]] bool is_roadworks_station(const TrackedStation& s) noexcept {
    return (s.valid_mask & ipc::kValidSpecialRole) != 0U &&
           s.special_role == static_cast<std::uint8_t>(ipc::SpecialVehicleRole::RoadWorks);
}

[[nodiscard]] bool is_braking_denm(std::uint8_t cause, std::uint8_t sub_cause) noexcept {
    if (cause == ipc::etsi_cause::kDangerousSituation) {
        return sub_cause == ipc::etsi_cause::kSubDangerousEebl ||
               sub_cause == ipc::etsi_cause::kSubDangerousPreCrash ||
               sub_cause == ipc::etsi_cause::kSubDangerousAeb;
    }
    return cause == ipc::etsi_cause::kAccident || cause == ipc::etsi_cause::kVehicleBreakdown;
}

[[nodiscard]] bool is_urgent_denm(std::uint8_t cause, std::uint8_t sub_cause) noexcept {
    return is_braking_denm(cause, sub_cause) ||
           cause == ipc::etsi_cause::kEmergencyVehicle;
}

} // namespace

AdvisorEngine::AdvisorEngine(std::uint32_t advisor_generation) noexcept
    : advisor_generation_(advisor_generation) {
    snap_.advisor_generation = advisor_generation_;
    snap_.health = HealthState::Initializing;
    snap_.level = AdvisoryLevel::UnknownDegraded;
}

void AdvisorEngine::record_reject(Err e) noexcept {
    switch (e) {
        case Err::InvalidLength:
            ++metrics_.rejected_length;
            break;
        case Err::CrcMismatch:
            ++metrics_.rejected_crc;
            break;
        case Err::StaleEpoch:
            ++metrics_.rejected_epoch;
            break;
        case Err::StaleMessage:
        case Err::FutureTimestamp:
            ++metrics_.rejected_stale;
            break;
        case Err::OutOfBounds:
        case Err::InvalidFieldMask:
            ++metrics_.rejected_bounds;
            break;
        case Err::InvalidSignature:
            ++metrics_.rejected_sig;
            break;
        default:
            ++metrics_.rejected_other;
            break;
    }
}

Result<bool> AdvisorEngine::on_ingest(std::span<const std::byte> raw_bytes,
                                      std::uint64_t now_mono_ns) noexcept {
    if (parser_locked_out_) {
        ++metrics_.rejected_epoch;
        return Result<bool>::err(Err::StaleEpoch);
    }

    // Peek kind cheaply via offsetof(). Heartbeat-tagged frames skip the validation cap on
    // purpose, so a flood cannot starve the genuine ParserHeartbeat into a false 250 ms hang
    // kill (Adversarial #8); a corrupted one still uses one validation slot. Every other frame
    // is capped at kMaxValidationAttemptsPerTick (64) per 20 ms tick, and only accepted ones
    // use the 16 ingest slots.
    const bool looks_like_hb =
        (raw_bytes.size() == sizeof(ipc::CitsEventEnvelope)) &&
        (static_cast<std::uint8_t>(raw_bytes[offsetof(ipc::CitsEventEnvelope, kind)]) ==
         static_cast<std::uint8_t>(ipc::MsgKind::ParserHeartbeat));

    if (!looks_like_hb) {
        if (attempts_this_tick_ >= kMaxValidationAttemptsPerTick) {
            ++metrics_.ingest_rate_limited;
            return Result<bool>::err(Err::RateLimited);
        }
        ++attempts_this_tick_;
    }

    const auto parsed = plausibility::validate_envelope(raw_bytes, active_epoch_, now_mono_ns);
    if (!parsed) {
        if (looks_like_hb) {
            // Spoofed/corrupted heartbeat-tagged packet counts against attempt budget.
            ++attempts_this_tick_;
        }
        record_reject(parsed.error());
        return Result<bool>::err(parsed.error());
    }

    const ipc::CitsEventEnvelope& env = parsed.value();
    const auto kind = static_cast<ipc::MsgKind>(env.kind);
    if (kind != ipc::MsgKind::ParserHeartbeat && ingests_this_tick_ >= kMaxIngestsPerTick) {
        ++metrics_.ingest_rate_limited;
        return Result<bool>::err(Err::RateLimited);
    }

    if (env.seq_no <= last_parser_seq_) {
        ++metrics_.rejected_stale;
        return Result<bool>::err(Err::StaleMessage);
    }
    last_parser_seq_ = env.seq_no;

    if (kind != ipc::MsgKind::ParserHeartbeat) {
        ++ingests_this_tick_;
    }

    if (!parser_seen_in_epoch_ && fault_started_ns_ != 0ULL && now_mono_ns >= fault_started_ns_) {
        metrics_.last_recovery_us = (now_mono_ns - fault_started_ns_) / 1000ULL;
        fault_started_ns_ = 0ULL;
    }

    parser_seen_in_epoch_ = true;
    parser_faulted_ = false;
    last_parser_activity_ns_ = now_mono_ns;
    snap_.parser_hung_request = false;
    ++metrics_.ingest_accepted;

    if (kind == ipc::MsgKind::CamEvent) {
        upsert_cam(env);
    } else if (kind == ipc::MsgKind::DenmEvent) {
        upsert_denm(env, now_mono_ns);
    }

    recompute_advisory(now_mono_ns);
    return Result<bool>::ok(true);
}

Result<bool> AdvisorEngine::on_ego_pose(std::span<const std::byte> raw_bytes,
                                        std::uint64_t now_mono_ns) noexcept {
    const auto parsed = plausibility::validate_ego_pose(raw_bytes, now_mono_ns);
    if (!parsed) {
        record_reject(parsed.error());
        return Result<bool>::err(parsed.error());
    }
    const ipc::EgoPoseUpdate& p = parsed.value();
    if (ego_valid_ && p.ts_mono_ns < last_ego_ns_) {
        ++metrics_.rejected_stale;
        return Result<bool>::err(Err::StaleMessage);
    }
    ego_.latitude_1e7 = p.latitude_1e7;
    ego_.longitude_1e7 = p.longitude_1e7;
    ego_.speed_mps = static_cast<double>(p.speed_cmps) * 0.01;
    ego_.heading_deg = static_cast<double>(p.heading_cdeg) * 0.01;
    ego_.has_speed = true;
    ego_.has_heading = true;
    ego_valid_ = true;
    last_ego_ns_ = p.ts_mono_ns;

    recompute_advisory(now_mono_ns);
    return Result<bool>::ok(true);
}

Result<ipc::SupervisorCtlReply> AdvisorEngine::on_supervisor_ctl(
    std::span<const std::byte> raw_bytes,
    std::uint64_t now_mono_ns) noexcept {
    const auto parsed = plausibility::validate_supervisor_ctl(raw_bytes);
    if (!parsed) {
        record_reject(parsed.error());
        return Result<ipc::SupervisorCtlReply>::err(parsed.error());
    }

    const ipc::SupervisorCtlRequest& req = parsed.value();
    if (req.op == static_cast<std::uint8_t>(ipc::SupervisorCtlOp::SetParserStateAndEpoch)) {
        // Epoch must never move backwards.
        if (req.new_epoch < active_epoch_) {
            ++metrics_.rejected_epoch;
            return Result<ipc::SupervisorCtlReply>::err(Err::StaleEpoch);
        }

        parser_pid_ = req.parser_pid;
        metrics_.parser_crashes = req.crash_count;
        metrics_.last_parser_signal = req.last_signal;
        if (req.recovery_us > 0ULL) {
            metrics_.last_recovery_us = req.recovery_us;
        }

        const auto ev = static_cast<ipc::SupervisorParserEvent>(req.parser_event);
        switch (ev) {
            case ipc::SupervisorParserEvent::ParserStarting:
                if (req.new_epoch != active_epoch_) {
                    active_epoch_ = req.new_epoch;
                    last_parser_seq_ = 0U;
                    parser_seen_in_epoch_ = false;
                    parser_epoch_start_ns_ = now_mono_ns;
                    last_parser_activity_ns_ = now_mono_ns;
                }
                parser_faulted_ = false;
                parser_locked_out_ = false;
                snap_.parser_hung_request = false;
                break;
            case ipc::SupervisorParserEvent::ParserCrashed:
                active_epoch_ = req.new_epoch;
                last_parser_seq_ = 0U;
                enter_parser_fault(HealthState::DegradedParserFault, now_mono_ns);
                break;
            case ipc::SupervisorParserEvent::ParserHungKilled:
                active_epoch_ = req.new_epoch;
                last_parser_seq_ = 0U;
                enter_parser_fault(HealthState::DegradedParserHung, now_mono_ns);
                break;
            case ipc::SupervisorParserEvent::ParserLockedOut:
                active_epoch_ = req.new_epoch;
                last_parser_seq_ = 0U;
                parser_locked_out_ = true;
                enter_parser_fault(HealthState::DegradedLockedOut, now_mono_ns);
                break;
        }
    }

    recompute_advisory(now_mono_ns);

    ipc::SupervisorCtlReply rep{};
    rep.magic = ipc::kContractMagic;
    rep.version = ipc::kContractVersion;
    rep.health_state = static_cast<std::uint8_t>(snap_.health);
    rep.parser_hung_flag = snap_.parser_hung_request ? 1U : 0U;
    rep.active_epoch = active_epoch_;
    rep.advisor_generation = advisor_generation_;
    rep.tick_count = metrics_.tick_count;
    rep.reserved0 = 0U;
    ipc::stamp_crc(rep);
    return Result<ipc::SupervisorCtlReply>::ok(rep);
}

void AdvisorEngine::on_tick_50hz(std::uint64_t now_mono_ns,
                                 std::uint64_t tick_jitter_us) noexcept {
    ++metrics_.tick_count;
    ingests_this_tick_ = 0U;
    attempts_this_tick_ = 0U;
    if (tick_jitter_us > metrics_.max_tick_jitter_us) {
        metrics_.max_tick_jitter_us = tick_jitter_us;
    }
    // Count individual 50 Hz ticks exceeding the 5 ms (25% of 20 ms period) deadline budget.
    constexpr std::uint64_t kDeadlineBudgetJitterUs = 5000ULL;
    if (tick_jitter_us > kDeadlineBudgetJitterUs) {
        ++metrics_.missed_deadlines;
    }

    if (active_epoch_ > 0U && !parser_faulted_ && !parser_locked_out_) {
        const std::uint64_t timeout = parser_seen_in_epoch_
                                          ? kParserHeartbeatTimeoutNs
                                          : (2ULL * kParserHeartbeatTimeoutNs);
        const std::uint64_t ref_ns = parser_seen_in_epoch_
                                         ? last_parser_activity_ns_
                                         : parser_epoch_start_ns_;
        if (now_mono_ns >= ref_ns && (now_mono_ns - ref_ns) > timeout) {
            snap_.parser_hung_request = true;
            enter_parser_fault(HealthState::DegradedParserHung, now_mono_ns);
        }
    }

    prune_expired(now_mono_ns);
    recompute_advisory(now_mono_ns);
}

void AdvisorEngine::enter_parser_fault(HealthState fault_state,
                                       std::uint64_t now_mono_ns) noexcept {
    parser_faulted_ = true;
    if (fault_started_ns_ == 0ULL) {
        fault_started_ns_ = now_mono_ns;
    }
    if (snap_.level >= AdvisoryLevel::EmergencyVehicle && !snap_.unverified_hold) {
        held_level_ = snap_.level;
        held_until_ns_ = now_mono_ns + kConservativeHoldNs;
        held_station_id_ = snap_.trigger_station_id;
        held_cause_code_ = snap_.trigger_cause_code;
        held_sub_cause_ = snap_.trigger_sub_cause;
        held_distance_m_ = snap_.trigger_distance_m;
        held_ttc_s_ = snap_.trigger_ttc_s;
        held_closing_mps_ = snap_.trigger_closing_mps;
        held_has_ttc_ = snap_.has_trigger_ttc;
    }
    snap_.health = fault_state;
}

void AdvisorEngine::upsert_cam(const ipc::CitsEventEnvelope& env) noexcept {
    for (auto& st : stations_) {
        if (st.station_id == env.station_id) {
            if (env.gen_delta_time_ms == st.last_gen_delta_ms) {
                // Exact duplicate CAM: do not refresh stale rx timestamp.
                return;
            }
            if (!plausibility::is_gen_delta_time_newer(st.last_gen_delta_ms,
                                                       env.gen_delta_time_ms)) {
                ++metrics_.rejected_stale;
                return;
            }
            // Reject impossible-velocity GPS teleportation spoofs on an existing StationID.
            if (env.rx_mono_ns >= st.last_rx_mono_ns) {
                const double dt_s =
                    static_cast<double>(env.rx_mono_ns - st.last_rx_mono_ns) * 1e-9;
                if (dt_s <= 2.0) {
                    const double jump_m = kinematics::haversine_meters(
                        st.latitude_1e7, st.longitude_1e7,
                        env.latitude_1e7, env.longitude_1e7);
                    const double max_plausible_m = std::max(35.0, (110.0 * dt_s) + 25.0);
                    if (jump_m > max_plausible_m) {
                        ++metrics_.rejected_bounds;
                        return;
                    }
                }
            }
            st.etsi_station_type = env.etsi_station_type;
            st.special_role = env.special_vehicle_role;
            st.last_gen_delta_ms = env.gen_delta_time_ms;
            st.last_rx_mono_ns = env.rx_mono_ns;
            st.latitude_1e7 = env.latitude_1e7;
            st.longitude_1e7 = env.longitude_1e7;
            st.speed_cmps = env.speed_cmps;
            st.heading_cdeg = env.heading_cdeg;
            st.long_accel_cmps2 = env.long_accel_cmps2;
            st.valid_mask = env.valid_mask;
            return;
        }
    }

    TrackedStation incoming{};
    incoming.station_id = env.station_id;
    incoming.etsi_station_type = env.etsi_station_type;
    incoming.special_role = env.special_vehicle_role;
    incoming.last_gen_delta_ms = env.gen_delta_time_ms;
    incoming.last_rx_mono_ns = env.rx_mono_ns;
    incoming.latitude_1e7 = env.latitude_1e7;
    incoming.longitude_1e7 = env.longitude_1e7;
    incoming.speed_cmps = env.speed_cmps;
    incoming.heading_cdeg = env.heading_cdeg;
    incoming.long_accel_cmps2 = env.long_accel_cmps2;
    incoming.valid_mask = env.valid_mask;
    incoming.last_distance_m = ego_valid_
                                   ? kinematics::haversine_meters(
                                         ego_.latitude_1e7, ego_.longitude_1e7,
                                         env.latitude_1e7, env.longitude_1e7)
                                   : 1e9;

    if (!stations_.full()) {
        (void)stations_.push_back(incoming);
        return;
    }

    // Distance-priority eviction with distance-bounded emergency quota (<= 8 protected slots
    // ONLY for emergency vehicles actually within kEmergencyRadiusMeters = 350m!).
    constexpr std::size_t kMaxProtectedEmergency = 8U;
    auto station_dist = [&](const TrackedStation& s) noexcept -> double {
        return ego_valid_
                   ? kinematics::haversine_meters(ego_.latitude_1e7, ego_.longitude_1e7,
                                                  s.latitude_1e7, s.longitude_1e7)
                   : s.last_distance_m;
    };

    std::size_t near_emergency_count = 0U;
    std::size_t farthest_emg_idx = stations_.size();
    double farthest_emg_m = -1.0;
    std::size_t victim = stations_.size();
    double farthest_m = -1.0;

    for (std::size_t i = 0; i < stations_.size(); ++i) {
        const double d = station_dist(stations_[i]);
        const bool is_near_emg = is_emergency_station(stations_[i]) && (d <= kEmergencyRadiusMeters);
        if (is_near_emg) {
            ++near_emergency_count;
            if (d > farthest_emg_m) {
                farthest_emg_m = d;
                farthest_emg_idx = i;
            }
            continue;
        }
        if (d > farthest_m) {
            farthest_m = d;
            victim = i;
        }
    }

    const bool incoming_near_emg = is_emergency_station(incoming) &&
                                   (incoming.last_distance_m <= kEmergencyRadiusMeters);
    if (incoming_near_emg) {
        if (near_emergency_count < kMaxProtectedEmergency && victim < stations_.size()) {
            stations_[victim] = incoming;
            ++metrics_.stations_evicted;
        } else if (farthest_emg_idx < stations_.size() &&
                   incoming.last_distance_m < farthest_emg_m) {
            stations_[farthest_emg_idx] = incoming;
            ++metrics_.stations_evicted;
        }
    } else if (victim < stations_.size() && incoming.last_distance_m < farthest_m) {
        stations_[victim] = incoming;
        ++metrics_.stations_evicted;
    }
}

void AdvisorEngine::upsert_denm(const ipc::CitsEventEnvelope& env,
                                std::uint64_t now_mono_ns) noexcept {
    std::size_t existing_idx = hazards_.size();
    for (std::size_t i = 0; i < hazards_.size(); ++i) {
        if (hazards_[i].origin_station_id == env.denm_origin_station_id &&
            hazards_[i].seq_number == env.denm_seq_number) {
            existing_idx = i;
            break;
        }
    }

    if (existing_idx < hazards_.size() &&
        hazards_[existing_idx].etsi_ref_time_ms != 0ULL &&
        (env.etsi_ref_time_ms == 0ULL ||
         env.etsi_ref_time_ms < hazards_[existing_idx].etsi_ref_time_ms)) {
        ++metrics_.rejected_stale;
        return;
    }

    const auto term = static_cast<ipc::DenmTermination>(env.denm_termination);
    if (term == ipc::DenmTermination::Cancellation || term == ipc::DenmTermination::Negation) {
        // ETSI EN 302 637-3 origin-ownership rule:
        //  - Cancellation MUST come from originatingStationID (station_id == denm_origin_station_id).
        //  - Unauthenticated 3rd-party Negation must not clear an active urgent hazard.
        const bool is_origin_sender = (env.station_id == env.denm_origin_station_id);
        if (term == ipc::DenmTermination::Cancellation && !is_origin_sender) {
            ++metrics_.rejected_other;
            return;
        }
        if (term == ipc::DenmTermination::Negation && !is_origin_sender &&
            env.sig_status == static_cast<std::uint8_t>(ipc::SigStatus::UnsignedTestProfile)) {
            const bool urgent_target =
                (existing_idx < hazards_.size() &&
                 is_urgent_denm(hazards_[existing_idx].cause_code, hazards_[existing_idx].sub_cause)) ||
                is_urgent_denm(env.denm_cause_code, env.denm_sub_cause);
            if (urgent_target) {
                ++metrics_.rejected_other;
                return;
            }
        }

        if (existing_idx < hazards_.size()) {
            hazards_.swap_erase(existing_idx);
            ++metrics_.hazards_cancelled;
        }
        // Record cancellation tombstone so delayed/replayed wireless copies cannot resurrect hazard.
        CancelledDenm tomb{};
        tomb.origin_station_id = env.denm_origin_station_id;
        tomb.seq_number = env.denm_seq_number;
        tomb.cancel_ref_time_ms = env.etsi_ref_time_ms;
        tomb.expires_mono_ns = now_mono_ns + kCancelledDenmTtlNs;
        bool updated = false;
        for (auto& c : cancelled_denms_) {
            if (c.origin_station_id == tomb.origin_station_id &&
                c.seq_number == tomb.seq_number) {
                if (tomb.cancel_ref_time_ms >= c.cancel_ref_time_ms) {
                    c = tomb;
                }
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (cancelled_denms_.full()) {
                // Evict soonest-expiring tombstone (FIFO aging) rather than always slot 0.
                std::size_t oldest_idx = 0U;
                std::uint64_t min_exp = cancelled_denms_[0U].expires_mono_ns;
                for (std::size_t i = 1U; i < cancelled_denms_.size(); ++i) {
                    if (cancelled_denms_[i].expires_mono_ns < min_exp) {
                        min_exp = cancelled_denms_[i].expires_mono_ns;
                        oldest_idx = i;
                    }
                }
                cancelled_denms_.swap_erase(oldest_idx);
            }
            (void)cancelled_denms_.push_back(tomb);
        }
        return;
    }

    // Reject delayed/replayed active DENMs for an already-cancelled ActionID.
    for (const auto& c : cancelled_denms_) {
        if (c.origin_station_id == env.denm_origin_station_id &&
            c.seq_number == env.denm_seq_number &&
            now_mono_ns < c.expires_mono_ns) {
            if (c.cancel_ref_time_ms == 0ULL ||
                env.etsi_ref_time_ms == 0ULL ||
                env.etsi_ref_time_ms <= c.cancel_ref_time_ms) {
                ++metrics_.rejected_stale;
                return;
            }
        }
    }

    const std::uint64_t validity_s = (env.validity_duration_s == 0U)
                                         ? static_cast<std::uint64_t>(ipc::kDefaultDenmValidSec)
                                         : static_cast<std::uint64_t>(env.validity_duration_s);
    // Anchor expiration to initial reception when an unchanged ref_time is repeated so stale
    // repetitions cannot keep an expired DENM alive indefinitely (update extends only on newer ref_time).
    std::uint64_t base_rx_ns = env.rx_mono_ns;
    if (existing_idx < hazards_.size() &&
        env.etsi_ref_time_ms != 0ULL &&
        env.etsi_ref_time_ms == hazards_[existing_idx].etsi_ref_time_ms) {
        base_rx_ns = hazards_[existing_idx].rx_mono_ns;
    }
    const std::uint64_t expires_ns = base_rx_ns + (validity_s * 1'000'000'000ULL);
    if (expires_ns <= now_mono_ns) {
        if (existing_idx < hazards_.size()) {
            hazards_.swap_erase(existing_idx);
        }
        ++metrics_.hazards_expired;
        return;
    }

    TrackedHazard h{};
    h.origin_station_id = env.denm_origin_station_id;
    h.seq_number = env.denm_seq_number;
    h.cause_code = env.denm_cause_code;
    h.sub_cause = env.denm_sub_cause;
    h.etsi_ref_time_ms = env.etsi_ref_time_ms;
    h.rx_mono_ns = base_rx_ns;
    h.expires_mono_ns = expires_ns;
    h.latitude_1e7 = env.latitude_1e7;
    h.longitude_1e7 = env.longitude_1e7;
    h.speed_cmps = env.speed_cmps;
    h.heading_cdeg = env.heading_cdeg;
    h.valid_mask = env.valid_mask;
    h.last_distance_m = ego_valid_
                            ? kinematics::haversine_meters(
                                  ego_.latitude_1e7, ego_.longitude_1e7,
                                  env.latitude_1e7, env.longitude_1e7)
                            : 1e9;

    if (existing_idx < hazards_.size()) {
        hazards_[existing_idx] = h;
        return;
    }

    if (!hazards_.full()) {
        (void)hazards_.push_back(h);
        return;
    }

    // Severity-aware + proximity eviction: an urgent braking/emergency DENM ALWAYS evicts
    // the farthest non-urgent DENM first so benign close-range floods can never lock out EEBL.
    const bool incoming_urgent = is_urgent_denm(h.cause_code, h.sub_cause);
    std::size_t non_urgent_victim = hazards_.size();
    double farthest_non_urgent_m = -1.0;
    std::size_t urgent_victim = hazards_.size();
    double farthest_urgent_m = -1.0;

    for (std::size_t i = 0; i < hazards_.size(); ++i) {
        const double d = ego_valid_
                             ? kinematics::haversine_meters(
                                   ego_.latitude_1e7, ego_.longitude_1e7,
                                   hazards_[i].latitude_1e7, hazards_[i].longitude_1e7)
                             : hazards_[i].last_distance_m;
        if (is_urgent_denm(hazards_[i].cause_code, hazards_[i].sub_cause)) {
            if (d > farthest_urgent_m) {
                farthest_urgent_m = d;
                urgent_victim = i;
            }
        } else if (d > farthest_non_urgent_m) {
            farthest_non_urgent_m = d;
            non_urgent_victim = i;
        }
    }

    if (incoming_urgent) {
        if (non_urgent_victim < hazards_.size()) {
            hazards_[non_urgent_victim] = h;
        } else if (urgent_victim < hazards_.size() && h.last_distance_m < farthest_urgent_m) {
            hazards_[urgent_victim] = h;
        }
    } else if (non_urgent_victim < hazards_.size() && h.last_distance_m < farthest_non_urgent_m) {
        hazards_[non_urgent_victim] = h;
    }
}

void AdvisorEngine::prune_expired(std::uint64_t now_mono_ns) noexcept {
    std::size_t i = 0U;
    while (i < stations_.size()) {
        if (now_mono_ns >= stations_[i].last_rx_mono_ns &&
            (now_mono_ns - stations_[i].last_rx_mono_ns) > kStationStaleTimeoutNs) {
            stations_.swap_erase(i);
        } else {
            ++i;
        }
    }

    i = 0U;
    while (i < hazards_.size()) {
        if (now_mono_ns >= hazards_[i].expires_mono_ns) {
            hazards_.swap_erase(i);
            ++metrics_.hazards_expired;
        } else {
            ++i;
        }
    }

    i = 0U;
    while (i < cancelled_denms_.size()) {
        if (now_mono_ns >= cancelled_denms_[i].expires_mono_ns) {
            cancelled_denms_.swap_erase(i);
        } else {
            ++i;
        }
    }
}

void AdvisorEngine::recompute_advisory(std::uint64_t now_mono_ns) noexcept {
    snap_.active_epoch = active_epoch_;
    snap_.advisor_generation = advisor_generation_;
    snap_.parser_pid = parser_pid_;
    snap_.data_age_ms = (parser_seen_in_epoch_ && now_mono_ns >= last_parser_activity_ns_)
                            ? ((now_mono_ns - last_parser_activity_ns_) / 1'000'000ULL)
                            : 0ULL;

    const bool ego_fresh = ego_valid_ &&
                           (now_mono_ns >= last_ego_ns_) &&
                           ((now_mono_ns - last_ego_ns_) <= kEgoPoseStaleTimeoutNs);
    snap_.ego_stopping_m = ego_fresh ? kinematics::stopping_distance_meters(ego_.speed_mps) : 0.0;

    if (parser_locked_out_) {
        snap_.health = HealthState::DegradedLockedOut;
    } else if (snap_.parser_hung_request) {
        snap_.health = HealthState::DegradedParserHung;
    } else if (parser_faulted_) {
        snap_.health = HealthState::DegradedParserFault;
    } else if (active_epoch_ == 0U || !parser_seen_in_epoch_) {
        snap_.health = HealthState::Initializing;
    } else if (!ego_fresh) {
        snap_.health = HealthState::DegradedNoEgoPose;
    } else {
        snap_.health = HealthState::Nominal;
    }

    if (snap_.health != HealthState::Nominal) {
        if (held_until_ns_ > now_mono_ns && held_level_ >= AdvisoryLevel::EmergencyVehicle) {
            snap_.level = held_level_;
            snap_.unverified_hold = true;
            snap_.trigger_station_id = held_station_id_;
            snap_.trigger_cause_code = held_cause_code_;
            snap_.trigger_sub_cause = held_sub_cause_;
            snap_.trigger_distance_m = held_distance_m_;
            snap_.trigger_ttc_s = held_ttc_s_;
            snap_.trigger_closing_mps = held_closing_mps_;
            snap_.has_trigger_ttc = held_has_ttc_;
            return;
        }
        snap_.level = AdvisoryLevel::UnknownDegraded;
        snap_.unverified_hold = false;
        snap_.trigger_station_id = 0U;
        snap_.trigger_cause_code = 0U;
        snap_.trigger_sub_cause = 0U;
        snap_.trigger_distance_m = 0.0;
        snap_.trigger_ttc_s = 0.0;
        snap_.trigger_closing_mps = 0.0;
        snap_.has_trigger_ttc = false;
        return;
    }

    AdvisoryLevel best_level = AdvisoryLevel::ClearNominal;
    double        best_dist = 1e9;
    std::uint32_t best_station = 0U;
    std::uint8_t  best_cause = 0U;
    std::uint8_t  best_sub = 0U;
    double        best_ttc = 0.0;
    double        best_closing = 0.0;
    bool          best_has_ttc = false;
    bool          left_clear = true;
    bool          right_clear = true;

    std::uint32_t near_station = 0U;
    double        near_dist = 1e9;
    double        near_ttc = 0.0;
    double        near_closing = 0.0;
    bool          near_has_ttc = false;

    auto track_nearest = [&](std::uint32_t st_id, const kinematics::RelativeKinematics& rk) noexcept {
        if (rk.distance_m < near_dist) {
            near_dist = rk.distance_m;
            near_station = st_id;
            near_ttc = rk.ttc_sec;
            near_closing = rk.closing_speed_mps;
            near_has_ttc = rk.has_ttc;
        }
    };

    auto update_lane_clearance = [&](const kinematics::RelativeKinematics& rk) noexcept {
        // Real C++20 blind-spot & adjacent-lane collision envelope:
        // Left adjacent lane: lateral in [-5.6m, -1.8m], longitudinal in [-26m, +30m]
        // Right adjacent lane: lateral in [+1.8m, +5.6m], longitudinal in [-26m, +30m]
        if (rk.longitudinal_m >= -26.0 && rk.longitudinal_m <= 30.0) {
            if (rk.lateral_m <= -1.8 && rk.lateral_m >= -5.6) {
                left_clear = false;
            } else if (rk.lateral_m >= 1.8 && rk.lateral_m <= 5.6) {
                right_clear = false;
            }
        }
    };

    auto consider = [&](AdvisoryLevel lvl, std::uint32_t st_id,
                        std::uint8_t cause, std::uint8_t sub,
                        const kinematics::RelativeKinematics& rk) noexcept {
        if (lvl > best_level || (lvl == best_level && rk.distance_m < best_dist)) {
            best_level = lvl;
            best_dist = rk.distance_m;
            best_station = st_id;
            best_cause = cause;
            best_sub = sub;
            best_ttc = rk.ttc_sec;
            best_closing = rk.closing_speed_mps;
            best_has_ttc = rk.has_ttc;
        }
    };

    for (auto& st : stations_) {
        kinematics::Pose tp{};
        tp.latitude_1e7 = st.latitude_1e7;
        tp.longitude_1e7 = st.longitude_1e7;
        tp.has_speed = (st.valid_mask & ipc::kValidSpeed) != 0U;
        tp.has_heading = (st.valid_mask & ipc::kValidHeading) != 0U;
        tp.speed_mps = tp.has_speed ? (static_cast<double>(st.speed_cmps) * 0.01) : 0.0;
        tp.heading_deg = tp.has_heading ? (static_cast<double>(st.heading_cdeg) * 0.01) : 0.0;

        const auto rk = kinematics::evaluate_relative(ego_, tp);
        st.last_distance_m = rk.distance_m;
        st.last_ttc_s = rk.ttc_sec;
        st.has_ttc = rk.has_ttc;
        update_lane_clearance(rk);
        track_nearest(st.station_id, rk);

        // Conservative proximity policy when emergency vehicle heading is unknown (<= 150m).
        const bool emg_threat = rk.approaching ||
                                rk.distance_m <= 40.0 ||
                                (!tp.has_heading && rk.distance_m <= 150.0);
        if (is_emergency_station(st) && rk.distance_m <= kEmergencyRadiusMeters && emg_threat) {
            consider(AdvisoryLevel::EmergencyVehicle, st.station_id,
                     ipc::etsi_cause::kEmergencyVehicle, 0U, rk);
        }

        // Same-lane corridor filter: ignore parallel adjacent-lane vehicles unless CPA converges!
        const bool same_lane_or_converging = (std::abs(rk.lateral_m) <= 2.3) ||
                                             (rk.approaching && rk.cpa_distance_m <= 2.3);
        const bool hard_braking = (st.valid_mask & ipc::kValidLongAccel) != 0U &&
                                  st.long_accel_cmps2 <= kHardBrakingAccelCmps2;
        if (hard_braking && rk.in_forward_corridor && same_lane_or_converging) {
            const double brake_thresh = std::max(1.25 * rk.stopping_distance_m, 48.0);
            if (rk.distance_m <= brake_thresh ||
                (rk.has_ttc && rk.ttc_sec <= 3.0 && rk.cpa_distance_m <= 5.0)) {
                consider(AdvisoryLevel::BrakeAdvisory, st.station_id,
                         ipc::etsi_cause::kDangerousSituation,
                         ipc::etsi_cause::kSubDangerousEebl, rk);
            } else if (rk.distance_m <= std::max(2.0 * rk.stopping_distance_m, 110.0) ||
                       (rk.has_ttc && rk.ttc_sec <= 6.0 && rk.cpa_distance_m <= 8.0)) {
                consider(AdvisoryLevel::Caution, st.station_id,
                         ipc::etsi_cause::kDangerousSituation,
                         ipc::etsi_cause::kSubDangerousEebl, rk);
            }
        }

        if (is_roadworks_station(st) && rk.in_forward_corridor &&
            same_lane_or_converging && rk.distance_m <= kRoadworksRadiusMeters) {
            const AdvisoryLevel rw_lvl = (rk.distance_m <= (1.5 * rk.stopping_distance_m))
                                             ? AdvisoryLevel::Caution
                                             : AdvisoryLevel::Roadworks;
            consider(rw_lvl, st.station_id, ipc::etsi_cause::kRoadworks, 0U, rk);
        }
    }

    for (auto& hz : hazards_) {
        kinematics::Pose tp{};
        tp.latitude_1e7 = hz.latitude_1e7;
        tp.longitude_1e7 = hz.longitude_1e7;
        tp.has_speed = (hz.valid_mask & ipc::kValidSpeed) != 0U;
        tp.has_heading = (hz.valid_mask & ipc::kValidHeading) != 0U;
        tp.speed_mps = tp.has_speed ? (static_cast<double>(hz.speed_cmps) * 0.01) : 0.0;
        tp.heading_deg = tp.has_heading ? (static_cast<double>(hz.heading_cdeg) * 0.01) : 0.0;

        const auto rk = kinematics::evaluate_relative(ego_, tp);
        hz.last_distance_m = rk.distance_m;
        hz.last_ttc_s = rk.ttc_sec;
        hz.has_ttc = rk.has_ttc;
        update_lane_clearance(rk);
        track_nearest(hz.origin_station_id, rk);

        const bool same_lane_ahead = rk.longitudinal_m >= -2.0 && std::abs(rk.lateral_m) <= 2.3;
        if (hz.cause_code == ipc::etsi_cause::kEmergencyVehicle &&
            rk.distance_m <= kEmergencyRadiusMeters &&
            (rk.approaching || rk.distance_m <= 40.0)) {
            consider(AdvisoryLevel::EmergencyVehicle, hz.origin_station_id,
                     hz.cause_code, hz.sub_cause, rk);
        } else if (is_braking_denm(hz.cause_code, hz.sub_cause) &&
                   rk.in_forward_corridor && same_lane_ahead) {
            const double brake_thresh = std::max(1.25 * rk.stopping_distance_m, 48.0);
            if (rk.distance_m <= brake_thresh ||
                (rk.has_ttc && rk.ttc_sec <= 3.0 && rk.cpa_distance_m <= 5.0)) {
                consider(AdvisoryLevel::BrakeAdvisory, hz.origin_station_id,
                         hz.cause_code, hz.sub_cause, rk);
            } else if (rk.distance_m <= std::max(2.0 * rk.stopping_distance_m, 110.0) ||
                       (rk.has_ttc && rk.ttc_sec <= 6.0 && rk.cpa_distance_m <= 8.0)) {
                consider(AdvisoryLevel::Caution, hz.origin_station_id,
                         hz.cause_code, hz.sub_cause, rk);
            }
        } else if (hz.cause_code == ipc::etsi_cause::kRoadworks &&
                   rk.in_forward_corridor &&
                   rk.distance_m <= kRoadworksRadiusMeters) {
            consider(AdvisoryLevel::Roadworks, hz.origin_station_id, hz.cause_code, hz.sub_cause, rk);
        }
    }

    snap_.level = best_level;
    snap_.unverified_hold = false;
    snap_.trigger_station_id = best_station;
    snap_.trigger_cause_code = best_cause;
    snap_.trigger_sub_cause = best_sub;
    snap_.trigger_distance_m = (best_level == AdvisoryLevel::ClearNominal) ? 0.0 : best_dist;
    snap_.trigger_ttc_s = best_ttc;
    snap_.trigger_closing_mps = best_closing;
    snap_.has_trigger_ttc = best_has_ttc;
    snap_.left_lane_clear = left_clear;
    snap_.right_lane_clear = right_clear;
    snap_.nearest_station_id = near_station;
    snap_.nearest_distance_m = (near_station != 0U) ? near_dist : 0.0;
    snap_.nearest_ttc_s = near_ttc;
    snap_.nearest_closing_mps = near_closing;
    snap_.has_nearest_ttc = near_has_ttc;

    if (best_level >= AdvisoryLevel::EmergencyVehicle) {
        held_level_ = best_level;
        held_until_ns_ = now_mono_ns + kConservativeHoldNs;
        held_station_id_ = best_station;
        held_cause_code_ = best_cause;
        held_sub_cause_ = best_sub;
        held_distance_m_ = best_dist;
        held_ttc_s_ = best_ttc;
        held_closing_mps_ = best_closing;
        held_has_ttc_ = best_has_ttc;
    } else {
        // Any conclusive nominal evaluation below EmergencyVehicle (ClearNominal, Roadworks,
        // or Caution) clears prior urgent hold so a later parser fault never escalates back up.
        held_level_ = AdvisoryLevel::UnknownDegraded;
        held_until_ns_ = 0ULL;
        held_closing_mps_ = 0.0;
    }
}

std::size_t AdvisorEngine::format_state_json(std::span<char> out,
                                             std::uint64_t now_mono_ns) const noexcept {
    FixedJsonWriter w(out);
    w.ch('{');
    w.key("health"); w.quoted(health_state_name(snap_.health)); w.ch(',');
    w.key("advisory"); w.quoted(advisory_level_name(snap_.level)); w.ch(',');
    w.key("unverified_hold"); w.boolean(snap_.unverified_hold); w.ch(',');
    w.key("parser_hung_request"); w.boolean(snap_.parser_hung_request); w.ch(',');
    w.key("active_epoch"); w.u64(snap_.active_epoch); w.ch(',');
    w.key("advisor_gen"); w.u64(snap_.advisor_generation); w.ch(',');
    w.key("policy_id"); w.u64(snap_.policy_id); w.ch(',');
    w.key("parser_pid"); w.u64(snap_.parser_pid); w.ch(',');
    w.key("tick_count"); w.u64(metrics_.tick_count); w.ch(',');
    w.key("data_age_ms"); w.u64(snap_.data_age_ms); w.ch(',');
    w.key("trigger_station_id"); w.u64(snap_.trigger_station_id); w.ch(',');
    w.key("trigger_cause"); w.u64(snap_.trigger_cause_code); w.ch(',');
    w.key("trigger_sub_cause"); w.u64(snap_.trigger_sub_cause); w.ch(',');
    w.key("trigger_distance_m"); w.fixed_decimal(round_scaled(snap_.trigger_distance_m, 10.0), 10, 1); w.ch(',');
    w.key("trigger_ttc_s");
    if (snap_.has_trigger_ttc) {
        w.fixed_decimal(round_scaled(snap_.trigger_ttc_s, 100.0), 100, 2);
    } else {
        w.null_val();
    }
    w.ch(',');
    w.key("trigger_closing_mps"); w.fixed_decimal(round_scaled(snap_.trigger_closing_mps, 10.0), 10, 1); w.ch(',');
    w.key("ego_stopping_m"); w.fixed_decimal(round_scaled(snap_.ego_stopping_m, 10.0), 10, 1); w.ch(',');
    w.key("ego_valid"); w.boolean(ego_valid_); w.ch(',');
    w.key("ego_lat_1e7"); w.i64(ego_.latitude_1e7); w.ch(',');
    w.key("ego_lon_1e7"); w.i64(ego_.longitude_1e7); w.ch(',');
    w.key("ego_speed_cmps"); w.i64(round_scaled(ego_.speed_mps, 100.0)); w.ch(',');
    w.key("ego_heading_cdeg"); w.i64(round_scaled(ego_.heading_deg, 100.0)); w.ch(',');
    w.key("left_lane_clear"); w.boolean(snap_.left_lane_clear); w.ch(',');
    w.key("right_lane_clear"); w.boolean(snap_.right_lane_clear); w.ch(',');
    w.key("nearest_station_id"); w.u64(snap_.nearest_station_id); w.ch(',');
    w.key("nearest_distance_m"); w.fixed_decimal(round_scaled(snap_.nearest_distance_m, 10.0), 10, 1); w.ch(',');
    w.key("nearest_ttc_s");
    if (snap_.has_nearest_ttc) {
        w.fixed_decimal(round_scaled(snap_.nearest_ttc_s, 100.0), 100, 2);
    } else {
        w.null_val();
    }
    w.ch(',');
    w.key("nearest_closing_mps"); w.fixed_decimal(round_scaled(snap_.nearest_closing_mps, 10.0), 10, 1); w.ch(',');
    w.key("stations_count"); w.u64(stations_.size()); w.ch(',');
    w.key("hazards_count"); w.u64(hazards_.size()); w.ch(',');
    w.key("now_mono_ms"); w.u64(now_mono_ns / 1'000'000ULL);
    w.ch('}');
    w.ch('\n');
    w.finish_null_terminated();
    return w.overflowed() ? 0U : w.size();
}

std::size_t AdvisorEngine::format_stations_json(std::span<char> out,
                                                std::uint64_t now_mono_ns) const noexcept {
    FixedJsonWriter w(out);
    w.raw("{\"stations\":[");
    for (std::size_t i = 0; i < stations_.size(); ++i) {
        if (i > 0U) {
            w.ch(',');
        }
        const auto& s = stations_[i];
        const std::uint64_t age_ms = (now_mono_ns >= s.last_rx_mono_ns)
                                         ? ((now_mono_ns - s.last_rx_mono_ns) / 1'000'000ULL)
                                         : 0ULL;
        w.ch('{');
        w.key("id"); w.u64(s.station_id); w.ch(',');
        w.key("type"); w.u64(s.etsi_station_type); w.ch(',');
        w.key("role"); w.u64(s.special_role); w.ch(',');
        w.key("lat_1e7"); w.i64(s.latitude_1e7); w.ch(',');
        w.key("lon_1e7"); w.i64(s.longitude_1e7); w.ch(',');
        w.key("speed_cmps"); w.i64(s.speed_cmps); w.ch(',');
        w.key("heading_cdeg"); w.i64(s.heading_cdeg); w.ch(',');
        w.key("accel_cmps2"); w.i64(s.long_accel_cmps2); w.ch(',');
        w.key("dist_m"); w.fixed_decimal(round_scaled(s.last_distance_m, 10.0), 10, 1); w.ch(',');
        w.key("age_ms"); w.u64(age_ms);
        w.ch('}');
    }
    w.raw("],\"hazards\":[");
    for (std::size_t i = 0; i < hazards_.size(); ++i) {
        if (i > 0U) {
            w.ch(',');
        }
        const auto& h = hazards_[i];
        w.ch('{');
        w.key("origin_id"); w.u64(h.origin_station_id); w.ch(',');
        w.key("seq"); w.u64(h.seq_number); w.ch(',');
        w.key("cause"); w.u64(h.cause_code); w.ch(',');
        w.key("sub_cause"); w.u64(h.sub_cause); w.ch(',');
        w.key("lat_1e7"); w.i64(h.latitude_1e7); w.ch(',');
        w.key("lon_1e7"); w.i64(h.longitude_1e7); w.ch(',');
        w.key("dist_m"); w.fixed_decimal(round_scaled(h.last_distance_m, 10.0), 10, 1);
        w.ch('}');
    }
    w.raw("]}\n");
    w.finish_null_terminated();
    return w.overflowed() ? 0U : w.size();
}

std::size_t AdvisorEngine::format_metrics_json(std::span<char> out) const noexcept {
    FixedJsonWriter w(out);
    w.ch('{');
    w.key("tick_count"); w.u64(metrics_.tick_count); w.ch(',');
    w.key("ingest_accepted"); w.u64(metrics_.ingest_accepted); w.ch(',');
    w.key("ingest_rate_limited"); w.u64(metrics_.ingest_rate_limited); w.ch(',');
    w.key("rejected_length"); w.u64(metrics_.rejected_length); w.ch(',');
    w.key("rejected_crc"); w.u64(metrics_.rejected_crc); w.ch(',');
    w.key("rejected_epoch"); w.u64(metrics_.rejected_epoch); w.ch(',');
    w.key("rejected_stale"); w.u64(metrics_.rejected_stale); w.ch(',');
    w.key("rejected_bounds"); w.u64(metrics_.rejected_bounds); w.ch(',');
    w.key("rejected_sig"); w.u64(metrics_.rejected_sig); w.ch(',');
    w.key("rejected_other"); w.u64(metrics_.rejected_other); w.ch(',');
    w.key("stations_evicted"); w.u64(metrics_.stations_evicted); w.ch(',');
    w.key("hazards_cancelled"); w.u64(metrics_.hazards_cancelled); w.ch(',');
    w.key("hazards_expired"); w.u64(metrics_.hazards_expired); w.ch(',');
    w.key("parser_crashes"); w.u64(metrics_.parser_crashes); w.ch(',');
    w.key("last_parser_signal"); w.i64(metrics_.last_parser_signal); w.ch(',');
    w.key("last_recovery_us"); w.u64(metrics_.last_recovery_us); w.ch(',');
    w.key("max_tick_jitter_us"); w.u64(metrics_.max_tick_jitter_us); w.ch(',');
    w.key("missed_deadlines"); w.u64(metrics_.missed_deadlines);
    w.ch('}');
    w.ch('\n');
    w.finish_null_terminated();
    return w.overflowed() ? 0U : w.size();
}

} // namespace cits
