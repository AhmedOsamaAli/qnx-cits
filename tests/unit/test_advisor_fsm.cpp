#include <catch2/catch_test_macros.hpp>

#include "cits/advisor_fsm.hpp"
#include "cits/ipc_contract.hpp"

#include <array>
#include <cstddef>
#include <string_view>

using namespace cits;
using namespace cits::ipc;

namespace {

template <typename T>
std::span<const std::byte> as_bytes(const T& v) {
    return std::as_bytes(std::span<const T, 1>(&v, 1));
}

SupervisorCtlRequest make_sup_req(SupervisorParserEvent ev, std::uint32_t epoch,
                                  std::uint32_t pid, std::uint32_t crashes = 0U,
                                  std::int32_t sig = 0, std::uint64_t rec_us = 0ULL) {
    SupervisorCtlRequest req{};
    req.magic = kContractMagic;
    req.version = kContractVersion;
    req.op = static_cast<std::uint8_t>(SupervisorCtlOp::SetParserStateAndEpoch);
    req.parser_event = static_cast<std::uint8_t>(ev);
    req.new_epoch = epoch;
    req.last_signal = sig;
    req.parser_pid = pid;
    req.crash_count = crashes;
    req.recovery_us = rec_us;
    stamp_crc(req);
    return req;
}

EgoPoseUpdate make_ego(std::int32_t lat, std::int32_t lon,
                       std::int32_t speed_cmps, std::int32_t heading_cdeg,
                       std::uint64_t now_ns) {
    EgoPoseUpdate p{};
    p.magic = kContractMagic;
    p.version = kContractVersion;
    p.ts_mono_ns = now_ns;
    p.latitude_1e7 = lat;
    p.longitude_1e7 = lon;
    p.speed_cmps = speed_cmps;
    p.heading_cdeg = heading_cdeg;
    stamp_crc(p);
    return p;
}

CitsEventEnvelope make_cam(std::uint32_t epoch, std::uint32_t seq, std::uint32_t station_id,
                           std::int32_t lat, std::int32_t lon,
                           std::int32_t speed_cmps, std::int32_t heading_cdeg,
                           std::int32_t accel_cmps2, std::uint16_t gen_delta_ms,
                           std::uint64_t rx_ns,
                           SpecialVehicleRole role = SpecialVehicleRole::None) {
    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.valid_mask = kValidPosition | kValidSpeed | kValidHeading | kValidLongAccel;
    if (role != SpecialVehicleRole::None) {
        env.valid_mask |= kValidSpecialRole;
    }
    env.parser_epoch = epoch;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.station_id = station_id;
    env.gen_delta_time_ms = gen_delta_ms;
    env.latitude_1e7 = lat;
    env.longitude_1e7 = lon;
    env.speed_cmps = speed_cmps;
    env.heading_cdeg = heading_cdeg;
    env.long_accel_cmps2 = accel_cmps2;
    env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
    env.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
    env.etsi_station_type = (role == SpecialVehicleRole::Emergency)
                                ? etsi_station::kSpecialVehicle
                                : etsi_station::kPassengerCar;
    env.special_vehicle_role = static_cast<std::uint8_t>(role);
    stamp_crc(env);
    return env;
}

CitsEventEnvelope make_denm(std::uint32_t epoch, std::uint32_t seq,
                            std::uint32_t origin_id, std::uint16_t denm_seq,
                            std::uint8_t cause, std::uint8_t sub_cause,
                            std::int32_t lat, std::int32_t lon,
                            std::uint64_t rx_ns, std::uint64_t ref_time_ms,
                            std::uint32_t validity_s = 0U,
                            DenmTermination term = DenmTermination::Active) {
    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.valid_mask = kValidPosition | kValidDenmAction;
    env.parser_epoch = epoch;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.etsi_ref_time_ms = ref_time_ms;
    env.station_id = origin_id;
    env.denm_origin_station_id = origin_id;
    env.denm_seq_number = denm_seq;
    env.validity_duration_s = validity_s;
    env.latitude_1e7 = lat;
    env.longitude_1e7 = lon;
    env.kind = static_cast<std::uint8_t>(MsgKind::DenmEvent);
    env.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
    env.denm_cause_code = cause;
    env.denm_sub_cause = sub_cause;
    env.denm_termination = static_cast<std::uint8_t>(term);
    stamp_crc(env);
    return env;
}

} // namespace

TEST_CASE("Advisor never claims CLEAR while initializing or missing ego pose", "[advisor]") {
    AdvisorEngine eng(1U);
    constexpr std::uint64_t kT0 = 1'000'000'000ULL;
    REQUIRE(eng.snapshot().health == HealthState::Initializing);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::UnknownDegraded);

    const auto start = make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 100U);
    REQUIRE(eng.on_supervisor_ctl(as_bytes(start), kT0).has_value());

    // Heartbeat received, but NO ego pose yet -> DegradedNoEgoPose + UnknownDegraded.
    CitsEventEnvelope hb{};
    hb.magic = kContractMagic;
    hb.version = kContractVersion;
    hb.parser_epoch = 1U;
    hb.seq_no = 1U;
    hb.rx_mono_ns = kT0;
    hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
    stamp_crc(hb);
    REQUIRE(eng.on_ingest(as_bytes(hb), kT0).has_value());
    REQUIRE(eng.snapshot().health == HealthState::DegradedNoEgoPose);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::UnknownDegraded);

    // Once fresh ego pose arrives -> Nominal + ClearNominal.
    const auto ego = make_ego(481371540, 115761240, 2500, 0, kT0);
    REQUIRE(eng.on_ego_pose(as_bytes(ego), kT0).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);
}

TEST_CASE("Hard-braking lead car triggers BRAKE_ADVISORY; parser crash holds UNVERIFIED then recovers cleanly", "[advisor][fault]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 5'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 101U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    // Lead car ~66 m North, 5 m/s, hard braking (-6.5 m/s^2).
    const auto cam = make_cam(1U, 1U, 42007U, 481377540, 115761240, 500, 0, -650, 1000U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE_FALSE(eng.snapshot().unverified_hold);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);

    // Parser crashes with SIGSEGV -> supervisor advances epoch to 2 synchronously!
    t += 40'000'000ULL;
    const auto crash_req = make_sup_req(SupervisorParserEvent::ParserCrashed, 2U, 101U, 1U, 11, 0ULL);
    const auto rep = eng.on_supervisor_ctl(as_bytes(crash_req), t);
    REQUIRE(rep.has_value());
    REQUIRE(rep.value().active_epoch == 2U);
    REQUIRE(eng.snapshot().health == HealthState::DegradedParserFault);
    // Conservative fail-safe hold: MUST NOT flip to ClearNominal mid-emergency!
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().unverified_hold);

    // Late packet from dead epoch 1 MUST be rejected!
    const auto late = make_cam(1U, 2U, 42007U, 481377540, 115761240, 500, 0, -650, 1050U, t);
    REQUIRE(eng.on_ingest(as_bytes(late), t).error() == Err::StaleEpoch);
    REQUIRE(eng.metrics().rejected_epoch == 1ULL);

    // Supervisor starts fresh parser in epoch 2 -> first fresh packet restores Nominal!
    t += 30'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 2U, 202U, 1U, 11, 30000ULL)), t).has_value());
    const auto cam2 = make_cam(2U, 1U, 42007U, 481377540, 115761240, 500, 0, -650, 1100U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam2), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE_FALSE(eng.snapshot().unverified_hold);
}

TEST_CASE("Parser hang triggers 250ms watchdog and sets parser_hung_flag for supervisor", "[advisor][hang]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 10'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 300U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2000, 0, t)), t).has_value());
    const auto cam = make_cam(1U, 1U, 5001U, 481450000, 115761240, 2000, 0, 0, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);

    // Advance 260 ms with zero parser packets/heartbeats.
    t += 260'000'000ULL;
    eng.on_tick_50hz(t, 42ULL);
    REQUIRE(eng.snapshot().health == HealthState::DegradedParserHung);
    REQUIRE(eng.snapshot().parser_hung_request);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::UnknownDegraded);
    REQUIRE(eng.metrics().max_tick_jitter_us == 42ULL);

    // Supervisor queries advisor and sees parser_hung_flag == 1.
    SupervisorCtlRequest q{};
    q.magic = kContractMagic;
    q.version = kContractVersion;
    q.op = static_cast<std::uint8_t>(SupervisorCtlOp::QueryAdvisorHealth);
    stamp_crc(q);
    const auto qrep = eng.on_supervisor_ctl(as_bytes(q), t);
    REQUIRE(qrep.has_value());
    REQUIRE(qrep.value().parser_hung_flag == 1U);
}

TEST_CASE("DENM ActionID matching cancels exact event, rejects stale updates, and defaults validity to 600s", "[advisor][denm]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 20'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 400U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    // DENM #1: EEBL (cause=99, sub=1) ~60m ahead, validity omitted (0 -> 600s default).
    const auto d1 = make_denm(1U, 1U, 7001U, 10U, etsi_cause::kDangerousSituation,
                              etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 500000ULL, 0U);
    // DENM #2: Roadworks (cause=3) ~300m ahead.
    const auto d2 = make_denm(1U, 2U, 7002U, 11U, etsi_cause::kRoadworks, 0U,
                              481398540, 115761240, t, 500000ULL, 3600U);
    REQUIRE(eng.on_ingest(as_bytes(d1), t).has_value());
    REQUIRE(eng.on_ingest(as_bytes(d2), t).has_value());
    REQUIRE(eng.hazards().size() == 2U);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // Older DENM cancellation (ref_time 400000 < 500000) MUST be ignored!
    const auto stale_cancel = make_denm(1U, 3U, 7001U, 10U, etsi_cause::kDangerousSituation,
                                        etsi_cause::kSubDangerousEebl, 481376940, 115761240,
                                        t, 400000ULL, 0U, DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(stale_cancel), t).has_value());
    REQUIRE(eng.hazards().size() == 2U);
    REQUIRE(eng.metrics().rejected_stale == 1ULL);

    // Newer cancellation for DENM #1 removes ONLY DENM #1, leaving Roadworks active!
    const auto real_cancel = make_denm(1U, 4U, 7001U, 10U, etsi_cause::kDangerousSituation,
                                       etsi_cause::kSubDangerousEebl, 481376940, 115761240,
                                       t, 500100ULL, 0U, DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(real_cancel), t).has_value());
    REQUIRE(eng.hazards().size() == 1U);
    REQUIRE(eng.metrics().hazards_cancelled == 1ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::Roadworks);
}

TEST_CASE("Stationary ego alerts on ambulance from behind; per-tick cap & Sybil distance eviction protect hazards", "[advisor][flood]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 30'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 500U)), t).has_value());
    // Stationary ego at red light facing North.
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 0, 0, t)), t).has_value());

    // Approaching ambulance 110 m behind ego moving North at 28 m/s.
    const auto amb = make_cam(1U, 1U, 999U, 481361540, 115761240, 2800, 0, 0, 100U, t,
                              SpecialVehicleRole::Emergency);
    REQUIRE(eng.on_ingest(as_bytes(amb), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::EmergencyVehicle);
    REQUIRE(eng.snapshot().trigger_station_id == 999U);

    // Test per-tick admission cap (16 max per tick -> 17th returns RateLimited).
    std::uint32_t seq = 2U;
    for (std::uint32_t i = 0U; i < 15U; ++i) {
        const auto c = make_cam(1U, seq++, 10000U + i, 481800000, 115761240, 1000, 0, 0, 100U, t);
        REQUIRE(eng.on_ingest(as_bytes(c), t).has_value());
    }
    const auto over = make_cam(1U, seq++, 20000U, 481800000, 115761240, 1000, 0, 0, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(over), t).error() == Err::RateLimited);
    REQUIRE(eng.metrics().ingest_rate_limited == 1ULL);

    // Flood 100 distant Sybil stations (~5 km away) across ticks: ambulance MUST NEVER be evicted!
    for (std::uint32_t batch = 0U; batch < 10U; ++batch) {
        t += 20'000'000ULL;
        eng.on_tick_50hz(t, 5ULL);
        for (std::uint32_t i = 0U; i < 10U; ++i) {
            const auto sid = 30000U + batch * 10U + i;
            const auto syb = make_cam(1U, seq++, sid, 482000000, 115761240, 1000, 0, 0, 100U, t);
            (void)eng.on_ingest(as_bytes(syb), t);
        }
    }
    REQUIRE(eng.stations().size() == AdvisorEngine::kMaxStations);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::EmergencyVehicle);
    REQUIRE(eng.snapshot().trigger_station_id == 999U);

    // JSON formatting produces valid non-empty strings.
    std::array<char, 2048> jstate{};
    std::array<char, 8192> jstations{};
    std::array<char, 1024> jmetrics{};
    REQUIRE(eng.format_state_json(jstate, t) > 50U);
    REQUIRE(eng.format_stations_json(jstations, t) > 50U);
    REQUIRE(eng.format_metrics_json(jmetrics) > 50U);
    REQUIRE(std::string_view(jstate.data()).find("EMERGENCY_VEHICLE") != std::string_view::npos);
}

TEST_CASE("Delayed replay of a cancelled DENM is rejected by tombstone, while newer ActionID ref_time succeeds", "[advisor][denm][adversarial]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 40'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 600U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    const auto d1 = make_denm(1U, 1U, 7001U, 10U, etsi_cause::kDangerousSituation,
                              etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 500000ULL, 60U);
    REQUIRE(eng.on_ingest(as_bytes(d1), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // Cancel ActionID (7001, 10) at ref_time = 500100.
    const auto cancel = make_denm(1U, 2U, 7001U, 10U, etsi_cause::kDangerousSituation,
                                  etsi_cause::kSubDangerousEebl, 481376940, 115761240,
                                  t, 500100ULL, 60U, DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(cancel), t).has_value());
    REQUIRE(eng.hazards().empty());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);

    // Adversarial delayed wireless copy (ref_time = 500000 <= 500100) arrives 40ms later: MUST NOT resurrect!
    t += 40'000'000ULL;
    const auto replay = make_denm(1U, 3U, 7001U, 10U, etsi_cause::kDangerousSituation,
                                  etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 500000ULL, 60U);
    REQUIRE(eng.on_ingest(as_bytes(replay), t).has_value());
    REQUIRE(eng.hazards().empty());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);
    REQUIRE(eng.metrics().rejected_stale >= 1ULL);

    // A genuinely NEW event with strictly newer ref_time (500500 > 500100) IS accepted.
    t += 40'000'000ULL;
    const auto newer = make_denm(1U, 4U, 7001U, 10U, etsi_cause::kDangerousSituation,
                                 etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 500500ULL, 60U);
    REQUIRE(eng.on_ingest(as_bytes(newer), t).has_value());
    REQUIRE(eng.hazards().size() == 1U);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
}

TEST_CASE("Simultaneous 3-way multi-hazard preemption selects highest severity and cascades cleanly", "[advisor][priority]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 50'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 601U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    // 1) Roadworks ahead (280m) -> ROADWORKS
    const auto rw = make_denm(1U, 1U, 43005U, 3U, etsi_cause::kRoadworks, 0U,
                              481396740, 115761240, t, 600000ULL, 10U);
    REQUIRE(eng.on_ingest(as_bytes(rw), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::Roadworks);

    // 2) Ambulance behind (110m, closing) -> preempts to EMERGENCY_VEHICLE
    const auto amb = make_cam(1U, 2U, 91101U, 481361540, 115761240, 3500, 0, 0, 100U, t,
                              SpecialVehicleRole::Emergency);
    REQUIRE(eng.on_ingest(as_bytes(amb), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::EmergencyVehicle);

    // 3) EEBL hard brake (60m ahead) -> preempts to BRAKE_ADVISORY
    const auto eebl = make_denm(1U, 3U, 42007U, 7U, etsi_cause::kDangerousSituation,
                                etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 600000ULL, 10U);
    REQUIRE(eng.on_ingest(as_bytes(eebl), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // 4) Cancel EEBL -> MUST cascade cleanly to EMERGENCY_VEHICLE (not CLEAR!)
    const auto c_eebl = make_denm(1U, 4U, 42007U, 7U, etsi_cause::kDangerousSituation,
                                  etsi_cause::kSubDangerousEebl, 481376940, 115761240,
                                  t, 600100ULL, 10U, DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(c_eebl), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::EmergencyVehicle);

    // 5) Advance >1.5s while keeping parser & ego alive -> Ambulance CAM expires, MUST cascade to ROADWORKS!
    std::uint32_t seq = 5U;
    for (std::uint32_t i = 0U; i < 90U; ++i) { // 1.8s at 50Hz
        t += 20'000'000ULL;
        if (i % 10U == 0U) {
            REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());
            // Keep parser heartbeat fresh with a distant non-hazardous CAM
            const auto hb = make_cam(1U, seq++, 11111U, 481600000, 115761240, 2500, 0, 0,
                                     static_cast<std::uint16_t>((200U + i * 20U) & 0xFFFFU), t);
            REQUIRE(eng.on_ingest(as_bytes(hb), t).has_value());
        }
        eng.on_tick_50hz(t, 5ULL);
    }
    REQUIRE(eng.snapshot().level == AdvisoryLevel::Roadworks);
}

TEST_CASE("Stale ego GPS pose degrades safety authority; epoch rollback and lockout reject attacks", "[advisor][adversarial]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 60'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 5U, 700U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());
    const auto cam1 = make_cam(5U, 1U, 41001U, 481390000, 115761240, 2500, 0, 0, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam1), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);

    // Epoch rollback attack (new_epoch 4 < active_epoch 5) MUST be rejected!
    const auto rollback = eng.on_supervisor_ctl(
        as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 4U, 701U)), t);
    REQUIRE_FALSE(rollback.has_value());
    REQUIRE(rollback.error() == Err::StaleEpoch);
    REQUIRE(eng.snapshot().active_epoch == 5U);

    // Freeze ego GPS updates for >2.0s while parser keeps sending heartbeats -> MUST degrade!
    std::uint32_t seq = 2U;
    for (std::uint32_t i = 0U; i < 110U; ++i) { // 2.2s
        t += 20'000'000ULL;
        if (i % 5U == 0U) {
            const auto hb = make_cam(5U, seq++, 41001U, 481390000, 115761240, 2500, 0, 0,
                                     static_cast<std::uint16_t>((200U + i * 20U) & 0xFFFFU), t);
            REQUIRE(eng.on_ingest(as_bytes(hb), t).has_value());
        }
        eng.on_tick_50hz(t, 5ULL);
    }
    REQUIRE(eng.snapshot().health == HealthState::DegradedNoEgoPose);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::UnknownDegraded);

    // Fresh ego pose restores Nominal immediately.
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);

    // Crash-storm lockout rejects all further ingests even with matching epoch!
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserLockedOut, 6U, 0U, 5U, 11)), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::DegradedLockedOut);
    const auto blocked = make_cam(6U, 1U, 41001U, 481390000, 115761240, 2500, 0, 0, 999U, t);
    const auto res = eng.on_ingest(as_bytes(blocked), t);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error() == Err::StaleEpoch);
}

TEST_CASE("UNVERIFIED_HOLD preserves closing speed and clears when nominal severity drops below EmergencyVehicle", "[advisor][hold][regression]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 70'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 800U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    // 1) Active EEBL hard brake (60m ahead, 25 m/s closing) + Roadworks (280m ahead)
    const auto eebl = make_denm(1U, 1U, 42007U, 7U, etsi_cause::kDangerousSituation,
                                etsi_cause::kSubDangerousEebl, 481376940, 115761240, t, 700000ULL, 60U);
    const auto rw = make_denm(1U, 2U, 43005U, 3U, etsi_cause::kRoadworks, 0U,
                              481396740, 115761240, t, 700000ULL, 60U);
    REQUIRE(eng.on_ingest(as_bytes(eebl), t).has_value());
    REQUIRE(eng.on_ingest(as_bytes(rw), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_closing_mps > 20.0);

    // 2) Parser crashes while EEBL is active -> UNVERIFIED_HOLD preserves BrakeAdvisory + closing speed!
    t += 20'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserCrashed, 2U, 0U, 1U, 11)), t).has_value());
    REQUIRE(eng.snapshot().unverified_hold);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_closing_mps > 20.0);

    // 3) Parser recovers on epoch 3 and cancels EEBL -> nominal advisory drops to ROADWORKS (below EmergencyVehicle)
    t += 10'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 3U, 801U, 1U, 11)), t).has_value());
    const auto cancel = make_denm(3U, 1U, 42007U, 7U, etsi_cause::kDangerousSituation,
                                  etsi_cause::kSubDangerousEebl, 481376940, 115761240,
                                  t, 700100ULL, 60U, DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(cancel), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::Roadworks);

    // 4) Second parser crash 40ms later MUST NOT resurrect stale BrakeAdvisory — must degrade cleanly!
    t += 40'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserCrashed, 4U, 0U, 2U, 11)), t).has_value());
    REQUIRE_FALSE(eng.snapshot().unverified_hold);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::UnknownDegraded);
}

TEST_CASE("C++20 core computes blind-spot lane clearance and prevents adjacent-lane false braking", "[advisor][lanes]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 70'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 800U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());

    // Car in RIGHT adjacent lane (+3.7m East -> lon +498), 10m ahead, braking hard:
    // Must mark right_lane_clear == false AND NOT trigger same-lane BRAKE_ADVISORY!
    const auto adj_right = make_cam(1U, 1U, 61001U, 481372440, 115761738, 2000, 0, -500, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(adj_right), t).has_value());
    REQUIRE_FALSE(eng.snapshot().right_lane_clear);
    REQUIRE(eng.snapshot().left_lane_clear);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);

    // Car in LEFT adjacent lane (-3.7m West -> lon -498), 8m behind:
    // Must mark left_lane_clear == false as well!
    const auto adj_left = make_cam(1U, 2U, 61002U, 481370820, 115760742, 2600, 0, 0, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(adj_left), t).has_value());
    REQUIRE_FALSE(eng.snapshot().left_lane_clear);
    REQUIRE_FALSE(eng.snapshot().right_lane_clear);

    // Same-lane lead vehicle (lon = 115761240) 55m ahead braking hard -> MUST trigger BRAKE_ADVISORY!
    const auto same_lane = make_cam(1U, 3U, 61003U, 481376490, 115761240, 1000, 0, -650, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(same_lane), t).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
}

TEST_CASE("AdvisorEngine measures true end-to-end fault-to-first-valid-frame recovery latency", "[advisor][recovery]") {
    AdvisorEngine eng(1U);
    std::uint64_t t = 80'000'000'000ULL;

    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 1U, 900U)), t).has_value());
    REQUIRE(eng.on_ego_pose(as_bytes(make_ego(481371540, 115761240, 2500, 0, t)), t).has_value());
    const auto cam1 = make_cam(1U, 1U, 41001U, 481390000, 115761240, 2500, 0, 0, 100U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam1), t).has_value());
    REQUIRE(eng.metrics().last_recovery_us == 0ULL);

    // Parser crashes at t + 10ms -> supervisor fences epoch 2, then spawns epoch 3 at t + 14ms (recovery_us=0).
    t += 10'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserCrashed, 2U, 0U, 1U, 11, 0ULL)), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::DegradedParserFault);

    t += 4'000'000ULL;
    REQUIRE(eng.on_supervisor_ctl(as_bytes(make_sup_req(SupervisorParserEvent::ParserStarting, 3U, 901U, 1U, 11, 0ULL)), t).has_value());
    // Respawned parser has NOT sent its first valid frame yet -> recovery_us must still be 0!
    REQUIRE(eng.metrics().last_recovery_us == 0ULL);

    // 25 ms after crash (t + 21ms after spawn), respawned parser sends first valid epoch-3 frame -> true 25,000 us recovery!
    t += 21'000'000ULL;
    const auto cam2 = make_cam(3U, 1U, 41001U, 481390000, 115761240, 2500, 0, 0, 200U, t);
    REQUIRE(eng.on_ingest(as_bytes(cam2), t).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
    REQUIRE(eng.metrics().last_recovery_us == 25'000ULL);
}

