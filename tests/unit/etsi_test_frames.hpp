#pragma once

// ETSI CAM/DENM frame builders shared by the decoder and signature tests.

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
#include <cstdlib>
#include <span>
#include <utility>

namespace cits::test {

using namespace vanetza;

inline std::span<const std::byte> as_byte_span(const ByteBuffer& buf) {
    return {reinterpret_cast<const std::byte*>(buf.data()), buf.size()};
}

inline ByteBuffer wrap_eth_gn_btp(std::uint16_t ethertype_val,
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

inline ByteBuffer build_cam(std::int32_t lat,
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

inline ByteBuffer build_denm(std::int32_t lat,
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

} // namespace cits::test
