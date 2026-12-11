#include <catch2/catch_test_macros.hpp>

#include "cits/advisor_fsm.hpp"
#include "cits/ipc_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

using namespace cits;
using namespace cits::ipc;

namespace {

template <typename T>
std::span<const std::byte> as_bytes(const T& v) {
    return std::as_bytes(std::span<const T, 1>(&v, 1));
}

void bootstrap_nominal(AdvisorEngine& eng, std::uint64_t t0,
                       std::int32_t ego_lat = 481371540,
                       std::int32_t ego_lon = 115761240,
                       std::int32_t speed_cmps = 2500) {
    SupervisorCtlRequest start{};
    start.magic = kContractMagic;
    start.version = kContractVersion;
    start.op = static_cast<std::uint8_t>(SupervisorCtlOp::SetParserStateAndEpoch);
    start.parser_event = static_cast<std::uint8_t>(SupervisorParserEvent::ParserStarting);
    start.new_epoch = 1U;
    start.parser_pid = 5000U;
    stamp_crc(start);
    REQUIRE(eng.on_supervisor_ctl(as_bytes(start), t0).has_value());

    EgoPoseUpdate ego{};
    ego.magic = kContractMagic;
    ego.version = kContractVersion;
    ego.ts_mono_ns = t0;
    ego.latitude_1e7 = ego_lat;
    ego.longitude_1e7 = ego_lon;
    ego.speed_cmps = speed_cmps;
    ego.heading_cdeg = 0; // North
    stamp_crc(ego);
    REQUIRE(eng.on_ego_pose(as_bytes(ego), t0).has_value());

    CitsEventEnvelope hb{};
    hb.magic = kContractMagic;
    hb.version = kContractVersion;
    hb.parser_epoch = 1U;
    hb.seq_no = 1U;
    hb.rx_mono_ns = t0;
    hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
    hb.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
    stamp_crc(hb);
    REQUIRE(eng.on_ingest(as_bytes(hb), t0).has_value());
}

CitsEventEnvelope make_cam(std::uint32_t seq, std::uint32_t sid,
                           std::int32_t lat, std::int32_t lon,
                           std::int32_t spd_cmps, std::int32_t hdg_cdeg,
                           std::int32_t accel_cmps2, std::uint16_t gen_dt,
                           std::uint64_t rx_ns,
                           SpecialVehicleRole role = SpecialVehicleRole::None,
                           SigStatus sig = SigStatus::UnsignedTestProfile) {
    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.valid_mask = kValidPosition | kValidSpeed | kValidHeading | kValidLongAccel;
    if (role != SpecialVehicleRole::None) {
        env.valid_mask |= kValidSpecialRole;
    }
    env.parser_epoch = 1U;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.station_id = sid;
    env.gen_delta_time_ms = gen_dt;
    env.latitude_1e7 = lat;
    env.longitude_1e7 = lon;
    env.speed_cmps = spd_cmps;
    env.heading_cdeg = hdg_cdeg;
    env.long_accel_cmps2 = accel_cmps2;
    env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
    env.sig_status = static_cast<std::uint8_t>(sig);
    env.etsi_station_type = (role == SpecialVehicleRole::Emergency)
                                ? etsi_station::kSpecialVehicle
                                : etsi_station::kPassengerCar;
    env.special_vehicle_role = static_cast<std::uint8_t>(role);
    stamp_crc(env);
    return env;
}

CitsEventEnvelope make_denm(std::uint32_t seq, std::uint32_t sender_id,
                            std::uint32_t origin_id, std::uint16_t denm_seq,
                            std::uint8_t cause, std::uint8_t sub_cause,
                            std::int32_t lat, std::int32_t lon,
                            std::uint64_t rx_ns, std::uint64_t ref_time_ms,
                            DenmTermination term = DenmTermination::Active,
                            SigStatus sig = SigStatus::UnsignedTestProfile) {
    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.valid_mask = kValidPosition | kValidDenmAction;
    env.parser_epoch = 1U;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.etsi_ref_time_ms = ref_time_ms;
    env.station_id = sender_id;
    env.denm_origin_station_id = origin_id;
    env.denm_seq_number = denm_seq;
    env.validity_duration_s = 60U;
    env.latitude_1e7 = lat;
    env.longitude_1e7 = lon;
    env.kind = static_cast<std::uint8_t>(MsgKind::DenmEvent);
    env.sig_status = static_cast<std::uint8_t>(sig);
    env.denm_cause_code = cause;
    env.denm_sub_cause = sub_cause;
    env.denm_termination = static_cast<std::uint8_t>(term);
    stamp_crc(env);
    return env;
}

} // namespace

TEST_CASE("Adversarial #1: Malformed/bad envelopes must not exhaust ingest slots and starve a valid EEBL", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);
    eng.on_tick_50hz(t0 + 20'000'000ULL);
    const std::uint64_t t1 = t0 + 25'000'000ULL;

    // Attacker sends 24 garbage/corrupted/bad-sig/out-of-bounds envelopes in ONE 20 ms tick.
    for (std::uint32_t i = 0; i < 24U; ++i) {
        auto bad = make_cam(10U + i, 90000U + i, 481376000, 115761240, 1500, 0, 0, 100U, t1);
        if (i % 3U == 0U) {
            bad.crc32c ^= 0x55AAU; // Bad CRC
        } else if (i % 3U == 1U) {
            bad.sig_status = static_cast<std::uint8_t>(SigStatus::Invalid);
            stamp_crc(bad);
        } else {
            bad.heading_cdeg = 50000; // Out-of-bounds heading
            stamp_crc(bad);
        }
        REQUIRE_FALSE(eng.on_ingest(as_bytes(bad), t1).has_value());
    }

    // Legitimate EEBL DENM (50 m ahead) arrives in the SAME tick — MUST be admitted!
    const auto eebl = make_denm(100U, 42007U, 42007U, 7U,
                                etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                481371540 + 4500, 115761240, t1, 690000000ULL);
    const auto res = eng.on_ingest(as_bytes(eebl), t1);
    REQUIRE(res.has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);
}

TEST_CASE("Adversarial #2: Spoofed 3rd-party DENM Cancellation cannot erase an active EEBL or poison tombstones", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);

    // Real braking car #42007 transmits EEBL 50m ahead.
    const auto eebl = make_denm(2U, 42007U, 42007U, 7U,
                                etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                481371540 + 4500, 115761240, t0 + 10'000'000ULL, 690000100ULL);
    REQUIRE(eng.on_ingest(as_bytes(eebl), t0 + 10'000'000ULL).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // Attacker #99999 sends a spoofed Cancellation targeting origin #42007 seq 7!
    const auto spoof_cancel = make_denm(3U, 99999U, 42007U, 7U,
                                        etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                        481371540 + 4500, 115761240, t0 + 20'000'000ULL, 690000200ULL,
                                        DenmTermination::Cancellation);
    (void)eng.on_ingest(as_bytes(spoof_cancel), t0 + 20'000'000ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.hazards().size() == 1U);

    // Attacker #99999 also tries an unauthenticated 3rd-party Negation on urgent braking hazard.
    const auto spoof_neg = make_denm(4U, 99999U, 42007U, 7U,
                                     etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                     481371540 + 4500, 115761240, t0 + 30'000'000ULL, 690000300ULL,
                                     DenmTermination::Negation);
    (void)eng.on_ingest(as_bytes(spoof_neg), t0 + 30'000'000ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // Genuine originating station #42007 CAN cancel its own hazard cleanly.
    const auto real_cancel = make_denm(5U, 42007U, 42007U, 7U,
                                       etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                       481371540 + 4500, 115761240, t0 + 40'000'000ULL, 690000400ULL,
                                       DenmTermination::Cancellation);
    REQUIRE(eng.on_ingest(as_bytes(real_cancel), t0 + 40'000'000ULL).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::ClearNominal);
}

TEST_CASE("Adversarial #3: Impossible-velocity GPS teleport spoof on existing braking station is rejected", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);

    // Real braking car #42007 40 m ahead (-6.5 m/s^2)
    const auto real_cam = make_cam(2U, 42007U, 481371540 + 3600, 115761240, 1500, 0, -650, 1000U, t0 + 10'000'000ULL);
    REQUIRE(eng.on_ingest(as_bytes(real_cam), t0 + 10'000'000ULL).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // 20 ms later, attacker spoofs #42007 teleporting ~5 km away to try to erase BRAKE_ADVISORY!
    const auto teleport_cam = make_cam(3U, 42007U, 481821540, 115761240, 1500, 0, 0, 1020U, t0 + 30'000'000ULL);
    (void)eng.on_ingest(as_bytes(teleport_cam), t0 + 30'000'000ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);
    REQUIRE(eng.metrics().rejected_bounds >= 1U);
}

TEST_CASE("Adversarial #4: 16 benign close-range DENMs cannot lock out a real 55 m EEBL BRAKE_ADVISORY", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);
    std::uint32_t seq = 2U;
    std::uint64_t now = t0;

    // Fill all 16 hazard slots with low-severity TrafficCondition DENMs just 10m behind Ego.
    for (std::uint32_t i = 0; i < 16U; ++i) {
        if (i % 8U == 0U) {
            now += 20'000'000ULL;
            eng.on_tick_50hz(now);
        }
        const auto benign = make_denm(seq++, 70000U + i, 70000U + i, 1U,
                                      etsi_cause::kTrafficCondition, 0U,
                                      481371540 - 900, 115761240, now, 690000000ULL + i);
        REQUIRE(eng.on_ingest(as_bytes(benign), now).has_value());
    }
    REQUIRE(eng.hazards().size() == AdvisorEngine::kMaxHazards);

    // Real EEBL 55 m ahead arrives (farther than 10 m, but CRITICAL severity!) -> MUST evict benign slot!
    now += 20'000'000ULL;
    eng.on_tick_50hz(now);
    const auto real_eebl = make_denm(seq++, 42007U, 42007U, 9U,
                                     etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                     481371540 + 4950, 115761240, now, 690001000ULL);
    REQUIRE(eng.on_ingest(as_bytes(real_eebl), now).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);
}

TEST_CASE("Adversarial #5: SigStatus::UnknownCert and ref_time=0 DENM downgrade are rejected", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);

    // UnknownCert must be rejected with Err::InvalidSignature
    const auto unk_cert = make_cam(2U, 42001U, 481375000, 115761240, 2000, 0, -600, 100U,
                                   t0 + 5'000'000ULL, SpecialVehicleRole::None, SigStatus::UnknownCert);
    const auto ures = eng.on_ingest(as_bytes(unk_cert), t0 + 5'000'000ULL);
    REQUIRE_FALSE(ures.has_value());
    REQUIRE(ures.error() == Err::InvalidSignature);

    // Legitimate timestamped EEBL DENM (ref_time = 690000500)
    const auto good_denm = make_denm(3U, 42007U, 42007U, 7U,
                                     etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                     481371540 + 4500, 115761240, t0 + 10'000'000ULL, 690000500ULL);
    REQUIRE(eng.on_ingest(as_bytes(good_denm), t0 + 10'000'000ULL).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    // Attacker sends ref_time=0 Cancellation with same origin_id to bypass monotonic check -> MUST be rejected!
    const auto zero_ref = make_denm(4U, 42007U, 42007U, 7U,
                                    etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                    481371540 + 4500, 115761240, t0 + 20'000'000ULL, 0ULL,
                                    DenmTermination::Cancellation);
    (void)eng.on_ingest(as_bytes(zero_ref), t0 + 20'000'000ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.metrics().rejected_stale >= 1U);
}

TEST_CASE("Adversarial #6: Mixed 10,000-message Chaos Stream (valid urgent signals interleaved with spoofs, floods, and crashes)", "[adversarial]") {
    AdvisorEngine eng;
    std::uint64_t now = 10'000'000'000ULL;
    bootstrap_nominal(eng, now);

    std::uint32_t seq = 2U;
    std::uint32_t seed = 0xC175BEEFU;
    auto next_rand = [&]() noexcept -> std::uint32_t {
        seed = seed * 1664525U + 1013904223U;
        return seed;
    };

    // Establish persistent legitimate EEBL 45 m ahead (refreshed every 10 ticks) + Ambulance 90 m behind.
    const auto init_eebl = make_denm(seq++, 42007U, 42007U, 77U,
                                     etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                     481371540 + 4050, 115761240, now, 700000000ULL);
    REQUIRE(eng.on_ingest(as_bytes(init_eebl), now).has_value());
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);

    std::uint64_t false_clears = 0ULL;
    std::uint64_t ref_t = 700000001ULL;
    std::uint16_t amb_dt = 100U;

    for (int tick = 1; tick <= 400; ++tick) {
        now += 20'000'000ULL;
        eng.on_tick_50hz(now);

        // Keep Ego pose fresh every 25 ticks
        if (tick % 25 == 0) {
            EgoPoseUpdate ego{};
            ego.magic = kContractMagic;
            ego.version = kContractVersion;
            ego.ts_mono_ns = now;
            ego.latitude_1e7 = 481371540;
            ego.longitude_1e7 = 115761240;
            ego.speed_cmps = 2500;
            ego.heading_cdeg = 0;
            stamp_crc(ego);
            REQUIRE(eng.on_ego_pose(as_bytes(ego), now).has_value());
        }

        // Inject 20 mixed malicious messages per tick (bad CRC, UnknownCert, stale epoch,
        // spoofed 3rd-party cancels, Sybil cars, teleporting CAMs, benign DENM flood)
        for (std::uint32_t m = 0U; m < 20U; ++m) {
            const std::uint32_t r = next_rand() % 7U;
            if (r == 0U) {
                auto bad = make_cam(seq, 80000U + m, 481375000, 115761240, 2000, 0, 0, 100U, now);
                bad.crc32c ^= 0xFFU;
                (void)eng.on_ingest(as_bytes(bad), now);
            } else if (r == 1U) {
                auto unk = make_cam(seq, 81000U + m, 481375000, 115761240, 2000, 0, 0, 100U, now,
                                    SpecialVehicleRole::None, SigStatus::UnknownCert);
                (void)eng.on_ingest(as_bytes(unk), now);
            } else if (r == 2U) {
                auto sp = make_denm(seq++, 99900U + m, 42007U, 77U,
                                    etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                    481371540 + 4050, 115761240, now, ref_t + 5000ULL,
                                    DenmTermination::Cancellation);
                (void)eng.on_ingest(as_bytes(sp), now);
            } else if (r == 3U) {
                // Distant Sybil car 1.2 km away
                auto syb = make_cam(seq++, 50000U + (next_rand() % 400U),
                                    481480000 + static_cast<std::int32_t>(next_rand() % 5000U),
                                    115761240, 2000, 0, 0, static_cast<std::uint16_t>(tick * 20), now);
                (void)eng.on_ingest(as_bytes(syb), now);
            } else if (r == 4U) {
                // Benign close-range DENM flood
                auto bdenm = make_denm(seq++, 71000U + (next_rand() % 30U), 71000U + (next_rand() % 30U), 1U,
                                       etsi_cause::kTrafficCondition, 0U,
                                       481371540 - 800, 115761240, now, ref_t);
                (void)eng.on_ingest(as_bytes(bdenm), now);
            } else if (r == 5U) {
                // Ref_time=0 downgrade attack against real EEBL
                auto zref = make_denm(seq++, 42007U, 42007U, 77U,
                                      etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                      481371540 + 4050, 115761240, now, 0ULL, DenmTermination::Cancellation);
                (void)eng.on_ingest(as_bytes(zref), now);
            } else {
                // Stale epoch packet
                auto se = make_cam(seq, 82000U, 481375000, 115761240, 2000, 0, 0, 100U, now);
                se.parser_epoch = 99U;
                stamp_crc(se);
                (void)eng.on_ingest(as_bytes(se), now);
            }
        }

        // Refresh valid heartbeat + valid Ambulance + valid EEBL on same tick
        if (tick % 5 == 0) {
            CitsEventEnvelope hb{};
            hb.magic = kContractMagic;
            hb.version = kContractVersion;
            hb.parser_epoch = 1U;
            hb.seq_no = seq++;
            hb.rx_mono_ns = now;
            hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
            hb.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
            stamp_crc(hb);
            REQUIRE(eng.on_ingest(as_bytes(hb), now).has_value());

            amb_dt = static_cast<std::uint16_t>(amb_dt + 100U);
            auto amb = make_cam(seq++, 91101U, 481371540 - 7200, 115761240, 3600, 0, 0, amb_dt, now,
                                SpecialVehicleRole::Emergency);
            (void)eng.on_ingest(as_bytes(amb), now);
        }
        if (tick % 10 == 0) {
            ref_t += 200ULL;
            auto eebl = make_denm(seq++, 42007U, 42007U, 77U,
                                  etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                  481371540 + 4050, 115761240, now, ref_t);
            (void)eng.on_ingest(as_bytes(eebl), now);
        }

        if (eng.snapshot().level == AdvisoryLevel::ClearNominal) {
            ++false_clears;
        }
        REQUIRE(eng.stations().size() <= AdvisorEngine::kMaxStations);
        REQUIRE(eng.hazards().size() <= AdvisorEngine::kMaxHazards);
    }

    REQUIRE(false_clears == 0ULL);
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);
}

TEST_CASE("Adversarial #7: Contradictory nominal CAM + urgent EEBL DENM from same station stays fail-conservative", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);

    // Station #42007 sends EEBL DENM 45 m ahead AND simultaneously sends a nominal CAM (0 accel, 25 m/s)
    const auto eebl = make_denm(2U, 42007U, 42007U, 12U,
                                etsi_cause::kDangerousSituation, etsi_cause::kSubDangerousEebl,
                                481371540 + 4050, 115761240, t0 + 10'000'000ULL, 710000000ULL);
    REQUIRE(eng.on_ingest(as_bytes(eebl), t0 + 10'000'000ULL).has_value());

    const auto benign_cam = make_cam(3U, 42007U, 481371540 + 4050, 115761240, 2500, 0, 0,
                                     200U, t0 + 20'000'000ULL);
    REQUIRE(eng.on_ingest(as_bytes(benign_cam), t0 + 20'000'000ULL).has_value());

    // Safety core must NEVER downgrade an active DENM brake warning because of a benign CAM!
    REQUIRE(eng.snapshot().level == AdvisoryLevel::BrakeAdvisory);
    REQUIRE(eng.snapshot().trigger_station_id == 42007U);
}

TEST_CASE("Adversarial #8: Spoofed ParserHeartbeat-tagged garbage flood cannot bypass rate budget or starve real heartbeat", "[adversarial]") {
    AdvisorEngine eng;
    const std::uint64_t t0 = 10'000'000'000ULL;
    bootstrap_nominal(eng, t0);
    const std::uint64_t t1 = t0 + 20'000'000ULL;
    eng.on_tick_50hz(t1);

    // Flood 80 corrupted envelopes disguised with kind = ParserHeartbeat
    for (std::uint32_t i = 0; i < 80U; ++i) {
        CitsEventEnvelope fake_hb{};
        fake_hb.magic = kContractMagic;
        fake_hb.version = kContractVersion;
        fake_hb.parser_epoch = 1U;
        fake_hb.seq_no = 50U + i;
        fake_hb.rx_mono_ns = t1;
        fake_hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
        fake_hb.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
        stamp_crc(fake_hb);
        fake_hb.crc32c ^= 0x1234U; // corrupted
        REQUIRE_FALSE(eng.on_ingest(as_bytes(fake_hb), t1).has_value());
    }

    // Genuine ParserHeartbeat must STILL be admitted so advisor never falsely triggers 250ms hang kill!
    CitsEventEnvelope real_hb{};
    real_hb.magic = kContractMagic;
    real_hb.version = kContractVersion;
    real_hb.parser_epoch = 1U;
    real_hb.seq_no = 200U;
    real_hb.rx_mono_ns = t1;
    real_hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
    real_hb.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
    stamp_crc(real_hb);
    REQUIRE(eng.on_ingest(as_bytes(real_hb), t1).has_value());
    REQUIRE(eng.snapshot().health == HealthState::Nominal);
}
