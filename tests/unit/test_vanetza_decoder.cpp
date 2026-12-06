#include "cits/plausibility.hpp"
#include "cits/vanetza_decoder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vanetza/access/ethertype.hpp>
#include <vanetza/asn1/cam.hpp>
#include <vanetza/asn1/denm.hpp>
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/archives.hpp>
#include <vanetza/common/byte_buffer.hpp>
#include <vanetza/common/byte_buffer_sink.hpp>
#include <vanetza/geonet/basic_header.hpp>
#include <vanetza/geonet/common_header.hpp>
#include <vanetza/geonet/shb_header.hpp>
#include <vanetza/net/ethernet_header.hpp>

#include <boost/iostreams/stream.hpp>

#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace cits;
using namespace cits::ipc;
using namespace cits::parser;
using namespace vanetza;

std::span<const std::byte> as_byte_span(const ByteBuffer& buf) {
    return {reinterpret_cast<const std::byte*>(buf.data()), buf.size()};
}

ByteBuffer wrap_eth_gn_btp(std::uint16_t ethertype_val,
                           geonet::HeaderType gn_type,
                           geonet::NextHeaderCommon gn_next,
                           std::uint16_t btp_port,
                           const ByteBuffer& payload) {
    ByteBuffer out = create_ethernet_header(
        cBroadcastMacAddress, {0x02, 0x00, 0x00, 0xC1, 0x75, 0x01}, host_cast<std::uint16_t>(ethertype_val));

    geonet::BasicHeader basic{};
    basic.version = 1;
    basic.next_header = geonet::NextHeaderBasic::Common;
    basic.hop_limit = 1;

    geonet::CommonHeader common{};
    common.next_header = gn_next;
    common.header_type = gn_type;
    common.payload = static_cast<std::uint16_t>(btp::HeaderB::length_bytes + payload.size());

    geonet::ShbHeader shb{};
    shb.source_position.latitude = geonet::geo_angle_i32t::from_value(481371540);
    shb.source_position.longitude = geonet::geo_angle_i32t::from_value(115761240);

    btp::HeaderB btp_hdr{};
    btp_hdr.destination_port = host_cast<std::uint16_t>(btp_port);
    btp_hdr.destination_port_info = host_cast<std::uint16_t>(0U);

    {
        byte_buffer_sink sink(out);
        boost::iostreams::stream_buffer<byte_buffer_sink> stream(sink);
        OutputArchive ar(stream);
        geonet::serialize(std::as_const(basic), ar);
        geonet::serialize(std::as_const(common), ar);
        if (gn_type == geonet::HeaderType::TSB_Single_Hop) {
            geonet::serialize(std::as_const(shb), ar);
        }
        btp::serialize(ar, btp_hdr);
    }

    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

ByteBuffer build_cam(std::int32_t lat,
                     std::int32_t lon,
                     std::int32_t speed,
                     std::int32_t heading,
                     std::int32_t accel,
                     bool emergency = false) {
    asn1::Cam cam;
    cam->header.protocolVersion = 2;
    cam->header.messageID = ItsPduHeader__messageID_cam;
    cam->header.stationID = 55501;
    cam->cam.generationDeltaTime = 1234;

    auto& basic = cam->cam.camParameters.basicContainer;
    basic.stationType = emergency ? StationType_specialVehicles : StationType_passengerCar;
    basic.referencePosition.latitude = lat;
    basic.referencePosition.longitude = lon;
    basic.referencePosition.altitude.altitudeValue = AltitudeValue_unavailable;
    basic.referencePosition.altitude.altitudeConfidence = AltitudeConfidence_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;

    auto& hf = cam->cam.camParameters.highFrequencyContainer;
    hf.present = HighFrequencyContainer_PR_basicVehicleContainerHighFrequency;
    auto& bvc = hf.choice.basicVehicleContainerHighFrequency;
    bvc.heading.headingValue = heading;
    bvc.heading.headingConfidence = HeadingConfidence_unavailable;
    bvc.speed.speedValue = speed;
    bvc.speed.speedConfidence = SpeedConfidence_unavailable;
    bvc.driveDirection = DriveDirection_forward;
    bvc.vehicleLength.vehicleLengthValue = VehicleLengthValue_unavailable;
    bvc.vehicleLength.vehicleLengthConfidenceIndication = VehicleLengthConfidenceIndication_unavailable;
    bvc.vehicleWidth = VehicleWidth_unavailable;
    bvc.longitudinalAcceleration.longitudinalAccelerationValue = accel;
    bvc.longitudinalAcceleration.longitudinalAccelerationConfidence = AccelerationConfidence_unavailable;
    bvc.curvature.curvatureValue = CurvatureValue_unavailable;
    bvc.curvature.curvatureConfidence = CurvatureConfidence_unavailable;
    bvc.curvatureCalculationMode = CurvatureCalculationMode_unavailable;
    bvc.yawRate.yawRateValue = YawRateValue_unavailable;
    bvc.yawRate.yawRateConfidence = YawRateConfidence_unavailable;

    if (emergency) {
        auto* svc = asn1::allocate<SpecialVehicleContainer_t>();
        svc->present = SpecialVehicleContainer_PR_emergencyContainer;
        svc->choice.emergencyContainer.lightBarSirenInUse.buf = static_cast<uint8_t*>(calloc(1, 1));
        svc->choice.emergencyContainer.lightBarSirenInUse.size = 1;
        svc->choice.emergencyContainer.lightBarSirenInUse.bits_unused = 6;
        svc->choice.emergencyContainer.lightBarSirenInUse.buf[0] = 0xC0;
        cam->cam.camParameters.specialVehicleContainer = svc;
    }

    return wrap_eth_gn_btp(0x8947, geonet::HeaderType::TSB_Single_Hop,
                           geonet::NextHeaderCommon::BTP_B, btp::ports::CAM.host(), cam.encode());
}

ByteBuffer build_denm(std::int32_t lat,
                      std::int32_t lon,
                      std::uint8_t cause,
                      std::uint8_t sub_cause,
                      bool cancel = false) {
    asn1::Denm denm;
    denm->header.protocolVersion = 2;
    denm->header.messageID = ItsPduHeader__messageID_denm;
    denm->header.stationID = 42007;

    auto& mgmt = denm->denm.management;
    mgmt.actionID.originatingStationID = 42007;
    mgmt.actionID.sequenceNumber = 7;
    asn_ulong2INTEGER(&mgmt.detectionTime, 900000UL);
    asn_ulong2INTEGER(&mgmt.referenceTime, 900000UL);
    mgmt.eventPosition.latitude = lat;
    mgmt.eventPosition.longitude = lon;
    mgmt.eventPosition.altitude.altitudeValue = AltitudeValue_unavailable;
    mgmt.eventPosition.altitude.altitudeConfidence = AltitudeConfidence_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;
    mgmt.stationType = StationType_passengerCar;
    if (cancel) {
        auto* t = asn1::allocate<Termination_t>();
        *t = Termination_isCancellation;
        mgmt.termination = t;
    }
    auto* sit = asn1::allocate<SituationContainer_t>();
    sit->informationQuality = 5;
    sit->eventType.causeCode = cause;
    sit->eventType.subCauseCode = sub_cause;
    denm->denm.situation = sit;

    return wrap_eth_gn_btp(0x8947, geonet::HeaderType::TSB_Single_Hop,
                           geonet::NextHeaderCommon::BTP_B, btp::ports::DENM.host(), denm.encode());
}

} // namespace

TEST_CASE("Decoder enforces framing, EtherType, GeoNet, BTP port, and opt-in fault injection gate", "[decoder][adversarial]") {
    constexpr std::uint64_t t = 10'000'000'000ULL;

    SECTION("Empty and short buffers drop safely") {
        std::vector<std::byte> empty;
        REQUIRE(decode_udp_frame(empty, 1U, 1U, t, false).outcome == DecodeOutcome::DroppedTooShort);
        std::vector<std::byte> short_buf(20, std::byte{0x42});
        REQUIRE(decode_udp_frame(short_buf, 1U, 1U, t, false).outcome == DecodeOutcome::DroppedTooShort);
    }

    SECTION("Wrong EtherType (IPv4 0x0800) rejected") {
        const auto pkt = wrap_eth_gn_btp(0x0800, geonet::HeaderType::TSB_Single_Hop,
                                         geonet::NextHeaderCommon::BTP_B, btp::ports::CAM.host(), {1, 2, 3, 4});
        REQUIRE(decode_udp_frame(as_byte_span(pkt), 1U, 1U, t, false).outcome == DecodeOutcome::DroppedBadEtherType);
    }

    SECTION("Unsupported GeoNet HeaderType and BTP_A rejected") {
        const auto pkt_btpa = wrap_eth_gn_btp(0x8947, geonet::HeaderType::TSB_Single_Hop,
                                              geonet::NextHeaderCommon::BTP_A, btp::ports::CAM.host(), {1, 2, 3, 4});
        REQUIRE(decode_udp_frame(as_byte_span(pkt_btpa), 1U, 1U, t, false).outcome == DecodeOutcome::DroppedUnsupportedGeoNet);

        const auto pkt_port = wrap_eth_gn_btp(0x8947, geonet::HeaderType::TSB_Single_Hop,
                                              geonet::NextHeaderCommon::BTP_B, 2099U, {1, 2, 3, 4});
        REQUIRE(decode_udp_frame(as_byte_span(pkt_port), 1U, 1U, t, false).outcome == DecodeOutcome::DroppedUnsupportedBtpPort);
    }

    SECTION("Opt-in fault injection magic is strictly IGNORED unless allow_fault_inject=true") {
        constexpr std::string_view m_segv = "CITS_INJECT_SIGSEGV";
        constexpr std::string_view m_hang = "CITS_INJECT_HANG";
        std::span<const std::byte> s1(reinterpret_cast<const std::byte*>(m_segv.data()), m_segv.size());
        std::span<const std::byte> s2(reinterpret_cast<const std::byte*>(m_hang.data()), m_hang.size());

        REQUIRE(decode_udp_frame(s1, 1U, 1U, t, false).outcome == DecodeOutcome::DroppedTooShort);
        REQUIRE(decode_udp_frame(s2, 1U, 1U, t, false).outcome == DecodeOutcome::DroppedTooShort);
        REQUIRE(decode_udp_frame(s1, 1U, 1U, t, true).outcome == DecodeOutcome::InjectedSigsegv);
        REQUIRE(decode_udp_frame(s2, 1U, 1U, t, true).outcome == DecodeOutcome::InjectedHang);
    }
}

TEST_CASE("Decoder round-trips valid CAM/DENM and strips ETSI unavailable sentinels from valid_mask", "[decoder][etsi]") {
    constexpr std::uint64_t t = 10'000'000'000ULL;

    SECTION("Valid Emergency CAM decodes with CRC-32C and all valid_mask bits set") {
        const auto pkt = build_cam(481371540, 115761240, 3200, 900, -45, true);
        const auto res = decode_udp_frame(as_byte_span(pkt), 3U, 99U, t, false);
        REQUIRE(res.outcome == DecodeOutcome::DecodedCam);
        REQUIRE(verify_crc(res.envelope));
        REQUIRE(res.envelope.parser_epoch == 3U);
        REQUIRE(res.envelope.seq_no == 99U);
        REQUIRE(res.envelope.speed_cmps == 3200);
        REQUIRE(res.envelope.heading_cdeg == 9000);
        REQUIRE(res.envelope.long_accel_cmps2 == -450);
        REQUIRE(res.envelope.special_vehicle_role == static_cast<std::uint8_t>(SpecialVehicleRole::Emergency));
        REQUIRE((res.envelope.valid_mask & kValidPosition) != 0U);
        REQUIRE((res.envelope.valid_mask & kValidSpeed) != 0U);
        REQUIRE((res.envelope.valid_mask & kValidHeading) != 0U);
        REQUIRE((res.envelope.valid_mask & kValidLongAccel) != 0U);
        REQUIRE((res.envelope.valid_mask & kValidSpecialRole) != 0U);
    }

    SECTION("ETSI unavailable position drops at parser; unavailable kinematics clear valid_mask bits") {
        // Unavailable position MUST be dropped in parser so remote floods cannot burn advisor tick slots!
        const auto bad_pos = build_cam(Latitude_unavailable, Longitude_unavailable,
                                       SpeedValue_unavailable, HeadingValue_unavailable,
                                       LongitudinalAccelerationValue_unavailable, false);
        REQUIRE(decode_udp_frame(as_byte_span(bad_pos), 1U, 1U, t, false).outcome == DecodeOutcome::DroppedAsn1Error);

        // Valid position with unavailable speed/heading/accel MUST decode with those mask bits cleared!
        const auto pkt = build_cam(481371540, 115761240,
                                   SpeedValue_unavailable, HeadingValue_unavailable,
                                   LongitudinalAccelerationValue_unavailable, false);
        const auto res = decode_udp_frame(as_byte_span(pkt), 1U, 2U, t, false);
        REQUIRE(res.outcome == DecodeOutcome::DecodedCam);
        REQUIRE(verify_crc(res.envelope));
        REQUIRE((res.envelope.valid_mask & kValidPosition) != 0U);
        REQUIRE((res.envelope.valid_mask & kValidSpeed) == 0U);
        REQUIRE((res.envelope.valid_mask & kValidHeading) == 0U);
        REQUIRE((res.envelope.valid_mask & kValidLongAccel) == 0U);
    }

    SECTION("Valid DENM EEBL and DENM Cancellation decode accurately") {
        const auto eebl = build_denm(481376940, 115761240, 99U, 1U, false);
        const auto r1 = decode_udp_frame(as_byte_span(eebl), 1U, 10U, t, false);
        REQUIRE(r1.outcome == DecodeOutcome::DecodedDenm);
        REQUIRE(verify_crc(r1.envelope));
        REQUIRE(r1.envelope.denm_cause_code == 99U);
        REQUIRE(r1.envelope.denm_sub_cause == 1U);
        REQUIRE(r1.envelope.denm_termination == static_cast<std::uint8_t>(DenmTermination::Active));

        const auto cancel = build_denm(481376940, 115761240, 99U, 1U, true);
        const auto r2 = decode_udp_frame(as_byte_span(cancel), 1U, 11U, t, false);
        REQUIRE(r2.outcome == DecodeOutcome::DecodedDenm);
        REQUIRE(r2.envelope.denm_termination == static_cast<std::uint8_t>(DenmTermination::Cancellation));
    }
}

TEST_CASE("Adversarial 5000-iteration byte-corruption, truncation, and 65KB fuzzing never crashes Vanetza decoder", "[decoder][fuzz]") {
    constexpr std::uint64_t t = 10'000'000'000ULL;
    const ByteBuffer base_cam = build_cam(481371540, 115761240, 2500, 0, -50, false);
    const ByteBuffer base_denm = build_denm(481376940, 115761240, 99U, 1U, false);

    // 1) Exhaustive prefix truncation across every single byte offset of valid CAM & DENM
    for (std::size_t len = 0; len < base_cam.size(); ++len) {
        std::span<const std::byte> sub(reinterpret_cast<const std::byte*>(base_cam.data()), len);
        const auto r = decode_udp_frame(sub, 1U, 1U, t, false);
        if (r.outcome == DecodeOutcome::DecodedCam) {
            REQUIRE(verify_crc(r.envelope));
        }
    }
    for (std::size_t len = 0; len < base_denm.size(); ++len) {
        std::span<const std::byte> sub(reinterpret_cast<const std::byte*>(base_denm.data()), len);
        const auto r = decode_udp_frame(sub, 1U, 1U, t, false);
        if (r.outcome == DecodeOutcome::DecodedDenm) {
            REQUIRE(verify_crc(r.envelope));
        }
    }

    // 2) Oversized 65,500-byte garbage packet wrapped in valid GeoNet/BTP CAM header
    ByteBuffer huge_garbage(65000, 0xA5);
    const auto huge_pkt = wrap_eth_gn_btp(0x8947, geonet::HeaderType::TSB_Single_Hop,
                                          geonet::NextHeaderCommon::BTP_B, btp::ports::CAM.host(), huge_garbage);
    const auto rh = decode_udp_frame(as_byte_span(huge_pkt), 1U, 1U, t, false);
    REQUIRE((rh.outcome == DecodeOutcome::DroppedAsn1Error || rh.outcome == DecodeOutcome::DecodedCam));

    // 3) 5,000 deterministic bit-flipped & random ASN.1 UPER mutations under ASan+UBSan
    std::mt19937 rng(0xC175F022U);
    for (std::uint32_t i = 0; i < 5000U; ++i) {
        ByteBuffer mut = (i % 2U == 0U) ? base_cam : base_denm;
        const std::size_t flips = 1U + (rng() % 6U);
        for (std::size_t f = 0; f < flips; ++f) {
            const std::size_t pos = rng() % mut.size();
            mut[pos] ^= static_cast<std::uint8_t>(1U << (rng() % 8U));
        }
        const auto r = decode_udp_frame(as_byte_span(mut), 1U, i + 1U, t, false);
        if (r.outcome == DecodeOutcome::DecodedCam || r.outcome == DecodeOutcome::DecodedDenm) {
            REQUIRE(verify_crc(r.envelope));
        }
    }
}
