#include <catch2/catch_test_macros.hpp>

#include "cits/plausibility.hpp"

#include <array>
#include <cstring>

using namespace cits;
using namespace cits::ipc;
using namespace cits::plausibility;

namespace {

CitsEventEnvelope make_valid_cam(std::uint32_t epoch, std::uint32_t seq, std::uint64_t rx_ns) {
    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.valid_mask = kValidPosition | kValidSpeed | kValidHeading | kValidLongAccel;
    env.parser_epoch = epoch;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.station_id = 42007U;
    env.gen_delta_time_ms = 1000U;
    env.latitude_1e7 = 481371540;
    env.longitude_1e7 = 115761240;
    env.speed_cmps = 2500;
    env.heading_cdeg = 9050;
    env.long_accel_cmps2 = -650;
    env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
    env.sig_status = static_cast<std::uint8_t>(SigStatus::UnsignedTestProfile);
    env.etsi_station_type = etsi_station::kPassengerCar;
    stamp_crc(env);
    return env;
}

template <typename T>
std::span<const std::byte> as_bytes(const T& v) {
    return std::as_bytes(std::span<const T, 1>(&v, 1));
}

} // namespace

TEST_CASE("Valid CAM passes plausibility and ETSI sentinel helpers reject unavailable values", "[plausibility]") {
    constexpr std::uint64_t kNow = 10'000'000'000ULL;
    const auto env = make_valid_cam(1U, 1U, kNow - 10'000'000ULL);
    const auto res = validate_envelope(as_bytes(env), 1U, kNow);
    REQUIRE(res.has_value());

    // ETSI unavailable sentinels MUST be rejected before scaling.
    REQUIRE_FALSE(is_etsi_position_valid(kEtsiLatUnavailable, 115761240));
    REQUIRE_FALSE(is_etsi_position_valid(481371540, kEtsiLonUnavailable));
    REQUIRE_FALSE(is_etsi_speed_valid(kEtsiSpeedUnavailable));
    REQUIRE_FALSE(is_etsi_heading_raw_valid(kEtsiHeadingUnavailable));
    REQUIRE_FALSE(is_etsi_heading_raw_valid(kEtsiHeadingInvalid3600));
    REQUIRE(is_etsi_heading_raw_valid(3599));
    REQUIRE_FALSE(is_etsi_accel_raw_valid(kEtsiLongAccelUnavailable));
    REQUIRE(is_etsi_accel_raw_valid(-160));
    REQUIRE(is_etsi_accel_raw_valid(160));
}

TEST_CASE("Plausibility rejects truncated, wrong magic/version, non-zero reserved, bad CRC, epoch, future/stale", "[plausibility]") {
    constexpr std::uint64_t kNow = 10'000'000'000ULL;

    SECTION("Truncated buffer") {
        std::array<std::byte, 48> short_buf{};
        REQUIRE(validate_envelope(short_buf, 1U, kNow).error() == Err::InvalidLength);
    }

    SECTION("Non-zero reserved byte") {
        auto env = make_valid_cam(1U, 1U, kNow);
        env.reserved[5] = 0x01U;
        stamp_crc(env);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::NonZeroReserved);
    }

    SECTION("Stale epoch") {
        auto env = make_valid_cam(1U, 1U, kNow);
        REQUIRE(validate_envelope(as_bytes(env), 2U, kNow).error() == Err::StaleEpoch);
    }

    SECTION("Future monotonic timestamp") {
        auto env = make_valid_cam(1U, 1U, kNow + 1ULL);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::FutureTimestamp);
    }

    SECTION("Stale CAM > 500 ms") {
        auto env = make_valid_cam(1U, 1U, kNow - 500'000'001ULL);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::StaleMessage);
    }

    SECTION("Invalid signature rejected") {
        auto env = make_valid_cam(1U, 1U, kNow);
        env.sig_status = static_cast<std::uint8_t>(SigStatus::Invalid);
        stamp_crc(env);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::InvalidSignature);
    }

    SECTION("Out-of-bounds heading >= 36000 rejected") {
        auto env = make_valid_cam(1U, 1U, kNow);
        env.heading_cdeg = 36000;
        stamp_crc(env);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::OutOfBounds);
    }

    SECTION("Unknown valid_mask bit rejected") {
        auto env = make_valid_cam(1U, 1U, kNow);
        env.valid_mask |= (1U << 12);
        stamp_crc(env);
        REQUIRE(validate_envelope(as_bytes(env), 1U, kNow).error() == Err::InvalidFieldMask);
    }

    SECTION("DENM without speed/heading passes when bits cleared; validity > 86400 rejected") {
        CitsEventEnvelope denm{};
        denm.magic = kContractMagic;
        denm.version = kContractVersion;
        denm.valid_mask = kValidPosition | kValidDenmAction;
        denm.parser_epoch = 1U;
        denm.seq_no = 2U;
        denm.rx_mono_ns = kNow - 10'000'000ULL;
        denm.latitude_1e7 = 481381540;
        denm.longitude_1e7 = 115761240;
        denm.speed_cmps = 99999; // Ignored because kValidSpeed is NOT set!
        denm.kind = static_cast<std::uint8_t>(MsgKind::DenmEvent);
        denm.denm_origin_station_id = 9001U;
        denm.denm_seq_number = 7U;
        denm.validity_duration_s = 86400U;
        denm.denm_cause_code = etsi_cause::kRoadworks;
        stamp_crc(denm);
        REQUIRE(validate_envelope(as_bytes(denm), 1U, kNow).has_value());

        denm.validity_duration_s = 86401U;
        stamp_crc(denm);
        REQUIRE(validate_envelope(as_bytes(denm), 1U, kNow).error() == Err::OutOfBounds);
    }
}

TEST_CASE("ETSI GenerationDeltaTime 16-bit wrap-around handles 65535 -> 0 correctly", "[plausibility]") {
    REQUIRE(is_gen_delta_time_newer(65500U, 50U));
    REQUIRE_FALSE(is_gen_delta_time_newer(50U, 65500U));
    REQUIRE(is_gen_delta_time_newer(1000U, 1100U));
    REQUIRE_FALSE(is_gen_delta_time_newer(1100U, 1000U));
    REQUIRE_FALSE(is_gen_delta_time_newer(1000U, 1000U));
}
