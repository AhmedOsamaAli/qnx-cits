#include "cits/vanetza_decoder.hpp"
#include "cits/plausibility.hpp"
#include "cits/v2x_security.hpp"

#include <vanetza/access/ethertype.hpp>
#include <vanetza/asn1/cam.hpp>
#include <vanetza/asn1/denm.hpp>
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/archives.hpp>
#include <vanetza/common/byte_buffer.hpp>
#include <vanetza/common/byte_buffer_source.hpp>
#include <vanetza/geonet/basic_header.hpp>
#include <vanetza/geonet/common_header.hpp>
#include <vanetza/geonet/gbc_header.hpp>
#include <vanetza/geonet/shb_header.hpp>
#include <vanetza/net/ethernet_header.hpp>

#include <boost/iostreams/stream.hpp>

#include <cstring>
#include <exception>
#include <string_view>

namespace cits::parser {

namespace {

constexpr std::string_view kInjectSigsegvMagic = "CITS_INJECT_SIGSEGV";
constexpr std::string_view kInjectHangMagic    = "CITS_INJECT_HANG";

void fill_cam_envelope(const vanetza::asn1::Cam& cam,
                       std::uint32_t epoch,
                       std::uint32_t seq,
                       std::uint64_t rx_ns,
                       ipc::SigStatus sig,
                       ipc::CitsEventEnvelope& env) noexcept {
    env = ipc::CitsEventEnvelope{};
    env.magic = ipc::kContractMagic;
    env.version = ipc::kContractVersion;
    env.parser_epoch = epoch;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.kind = static_cast<std::uint8_t>(ipc::MsgKind::CamEvent);
    env.sig_status = static_cast<std::uint8_t>(sig);

    env.station_id = static_cast<std::uint32_t>(cam->header.stationID);
    env.gen_delta_time_ms = static_cast<std::uint16_t>(cam->cam.generationDeltaTime);

    const auto& basic = cam->cam.camParameters.basicContainer;
    env.etsi_station_type = static_cast<std::uint8_t>(basic.stationType);

    const auto lat = static_cast<std::int32_t>(basic.referencePosition.latitude);
    const auto lon = static_cast<std::int32_t>(basic.referencePosition.longitude);
    if (plausibility::is_etsi_position_valid(lat, lon)) {
        env.latitude_1e7 = lat;
        env.longitude_1e7 = lon;
        env.valid_mask |= ipc::kValidPosition;
    }

    const auto& hf = cam->cam.camParameters.highFrequencyContainer;
    if (hf.present == HighFrequencyContainer_PR_basicVehicleContainerHighFrequency) {
        const auto& bvc = hf.choice.basicVehicleContainerHighFrequency;
        const auto spd = static_cast<std::int32_t>(bvc.speed.speedValue);
        if (plausibility::is_etsi_speed_valid(spd)) {
            env.speed_cmps = spd;
            env.valid_mask |= ipc::kValidSpeed;
        }
        const auto hdg_raw = static_cast<std::int32_t>(bvc.heading.headingValue);
        if (plausibility::is_etsi_heading_raw_valid(hdg_raw)) {
            env.heading_cdeg = hdg_raw * 10; // ETSI 0.1 deg -> centidegrees
            env.valid_mask |= ipc::kValidHeading;
        }
        const auto acc_raw = static_cast<std::int32_t>(
            bvc.longitudinalAcceleration.longitudinalAccelerationValue);
        if (plausibility::is_etsi_accel_raw_valid(acc_raw)) {
            env.long_accel_cmps2 = acc_raw * 10; // ETSI 0.1 m/s^2 -> cm/s^2
            env.valid_mask |= ipc::kValidLongAccel;
        }
    }

    const auto* svc = cam->cam.camParameters.specialVehicleContainer;
    if (svc != nullptr) {
        switch (svc->present) {
            case SpecialVehicleContainer_PR_emergencyContainer:
                env.special_vehicle_role =
                    static_cast<std::uint8_t>(ipc::SpecialVehicleRole::Emergency);
                env.valid_mask |= ipc::kValidSpecialRole;
                break;
            case SpecialVehicleContainer_PR_roadWorksContainerBasic:
                env.special_vehicle_role =
                    static_cast<std::uint8_t>(ipc::SpecialVehicleRole::RoadWorks);
                env.valid_mask |= ipc::kValidSpecialRole;
                break;
            case SpecialVehicleContainer_PR_safetyCarContainer:
                env.special_vehicle_role =
                    static_cast<std::uint8_t>(ipc::SpecialVehicleRole::SafetyCar);
                env.valid_mask |= ipc::kValidSpecialRole;
                break;
            case SpecialVehicleContainer_PR_rescueContainer:
                env.special_vehicle_role =
                    static_cast<std::uint8_t>(ipc::SpecialVehicleRole::Rescue);
                env.valid_mask |= ipc::kValidSpecialRole;
                break;
            default:
                break;
        }
    }

    ipc::stamp_crc(env);
}

void fill_denm_envelope(const vanetza::asn1::Denm& denm,
                        std::uint32_t epoch,
                        std::uint32_t seq,
                        std::uint64_t rx_ns,
                        ipc::SigStatus sig,
                        ipc::CitsEventEnvelope& env) noexcept {
    env = ipc::CitsEventEnvelope{};
    env.magic = ipc::kContractMagic;
    env.version = ipc::kContractVersion;
    env.parser_epoch = epoch;
    env.seq_no = seq;
    env.rx_mono_ns = rx_ns;
    env.kind = static_cast<std::uint8_t>(ipc::MsgKind::DenmEvent);
    env.sig_status = static_cast<std::uint8_t>(sig);

    env.station_id = static_cast<std::uint32_t>(denm->header.stationID);

    const auto& mgmt = denm->denm.management;
    env.denm_origin_station_id = static_cast<std::uint32_t>(mgmt.actionID.originatingStationID);
    env.denm_seq_number = static_cast<std::uint16_t>(mgmt.actionID.sequenceNumber);
    env.etsi_station_type = static_cast<std::uint8_t>(mgmt.stationType);
    env.valid_mask |= ipc::kValidDenmAction;

    unsigned long ref_ms = 0UL;
    if (asn_INTEGER2ulong(&mgmt.referenceTime, &ref_ms) == 0) {
        env.etsi_ref_time_ms = static_cast<std::uint64_t>(ref_ms);
    }

    if (mgmt.validityDuration != nullptr && *mgmt.validityDuration >= 0L) {
        env.validity_duration_s = static_cast<std::uint32_t>(*mgmt.validityDuration);
    } else {
        env.validity_duration_s = 0U; // Advisor defaults omitted validity to 600s
    }

    if (mgmt.termination != nullptr) {
        if (*mgmt.termination == Termination_isCancellation) {
            env.denm_termination = static_cast<std::uint8_t>(ipc::DenmTermination::Cancellation);
        } else if (*mgmt.termination == Termination_isNegation) {
            env.denm_termination = static_cast<std::uint8_t>(ipc::DenmTermination::Negation);
        } else {
            env.denm_termination = static_cast<std::uint8_t>(ipc::DenmTermination::Active);
        }
    } else {
        env.denm_termination = static_cast<std::uint8_t>(ipc::DenmTermination::Active);
    }

    const auto lat = static_cast<std::int32_t>(mgmt.eventPosition.latitude);
    const auto lon = static_cast<std::int32_t>(mgmt.eventPosition.longitude);
    if (plausibility::is_etsi_position_valid(lat, lon)) {
        env.latitude_1e7 = lat;
        env.longitude_1e7 = lon;
        env.valid_mask |= ipc::kValidPosition;
    }

    if (denm->denm.situation != nullptr) {
        const auto& sit = *denm->denm.situation;
        env.denm_cause_code = static_cast<std::uint8_t>(sit.eventType.causeCode);
        env.denm_sub_cause = static_cast<std::uint8_t>(sit.eventType.subCauseCode);
    }

    if (denm->denm.location != nullptr) {
        const auto& loc = *denm->denm.location;
        if (loc.eventSpeed != nullptr) {
            const auto spd = static_cast<std::int32_t>(loc.eventSpeed->speedValue);
            if (plausibility::is_etsi_speed_valid(spd)) {
                env.speed_cmps = spd;
                env.valid_mask |= ipc::kValidSpeed;
            }
        }
        if (loc.eventPositionHeading != nullptr) {
            const auto hdg_raw = static_cast<std::int32_t>(loc.eventPositionHeading->headingValue);
            if (plausibility::is_etsi_heading_raw_valid(hdg_raw)) {
                env.heading_cdeg = hdg_raw * 10;
                env.valid_mask |= ipc::kValidHeading;
            }
        }
    }

    ipc::stamp_crc(env);
}

// Parses GeoNetworking Common header + SHB/GBC + BTP-B + CAM/DENM starting at buf[pos].
void decode_gn_payload(const vanetza::ByteBuffer& buf,
                       std::size_t pos,
                       std::uint32_t parser_epoch,
                       std::uint32_t seq_no,
                       std::uint64_t rx_mono_ns,
                       ipc::SigStatus sig,
                       DecodeResult& out) {
    using namespace vanetza;
    if (buf.size() < pos + geonet::CommonHeader::length_bytes) {
        out.outcome = DecodeOutcome::DroppedTooShort;
        return;
    }

    byte_buffer_source src(buf.begin() + static_cast<std::ptrdiff_t>(pos), buf.end());
    boost::iostreams::stream_buffer<byte_buffer_source> stream(src);
    InputArchive ar(stream);

    geonet::CommonHeader common{};
    geonet::deserialize(common, ar);
    const std::size_t common_end = pos + geonet::CommonHeader::length_bytes;

    std::size_t ext_len = 0U;
    if (common.header_type == geonet::HeaderType::TSB_Single_Hop) {
        ext_len = geonet::ShbHeader::length_bytes;
        if (buf.size() < common_end + ext_len + btp::HeaderB::length_bytes) {
            out.outcome = DecodeOutcome::DroppedTooShort;
            return;
        }
        geonet::ShbHeader shb{};
        geonet::deserialize(shb, ar);
    } else if (common.header_type == geonet::HeaderType::GeoBroadcast_Circle ||
               common.header_type == geonet::HeaderType::GeoBroadcast_Rect ||
               common.header_type == geonet::HeaderType::GeoBroadcast_Elip) {
        ext_len = geonet::GeoBroadcastHeader::length_bytes;
        if (buf.size() < common_end + ext_len + btp::HeaderB::length_bytes) {
            out.outcome = DecodeOutcome::DroppedTooShort;
            return;
        }
        geonet::GeoBroadcastHeader gbc{};
        geonet::deserialize(gbc, ar);
    } else {
        out.outcome = DecodeOutcome::DroppedUnsupportedGeoNet;
        return;
    }

    if (common.next_header != geonet::NextHeaderCommon::BTP_B) {
        out.outcome = DecodeOutcome::DroppedUnsupportedGeoNet;
        return;
    }

    btp::HeaderB btp_hdr{};
    btp::deserialize(ar, btp_hdr);

    const std::size_t offset = common_end + ext_len + btp::HeaderB::length_bytes;
    if (offset >= buf.size()) {
        out.outcome = DecodeOutcome::DroppedTooShort;
        return;
    }

    const std::size_t declared_payload = common.payload;
    if (declared_payload < btp::HeaderB::length_bytes) {
        out.outcome = DecodeOutcome::DroppedTooShort;
        return;
    }
    const std::size_t declared_app = declared_payload - btp::HeaderB::length_bytes;
    if (declared_app == 0U || (offset + declared_app) > buf.size()) {
        out.outcome = DecodeOutcome::DroppedTooShort;
        return;
    }

    ByteBuffer app_bytes(buf.begin() + static_cast<std::ptrdiff_t>(offset),
                         buf.begin() + static_cast<std::ptrdiff_t>(offset + declared_app));

    const std::uint16_t port = btp_hdr.destination_port.host();
    if (port == btp::ports::CAM.host()) {
        asn1::Cam cam;
        if (!cam.decode(app_bytes)) {
            out.outcome = DecodeOutcome::DroppedAsn1Error;
            return;
        }
        fill_cam_envelope(cam, parser_epoch, seq_no, rx_mono_ns, sig, out.envelope);
        // Drop unavailable-position CAMs before IPC so remote floods cannot burn advisor tick slots!
        if ((out.envelope.valid_mask & ipc::kValidPosition) == 0U) {
            out.outcome = DecodeOutcome::DroppedAsn1Error;
            return;
        }
        out.outcome = DecodeOutcome::DecodedCam;
        return;
    }

    if (port == btp::ports::DENM.host()) {
        asn1::Denm denm;
        if (!denm.decode(app_bytes)) {
            out.outcome = DecodeOutcome::DroppedAsn1Error;
            return;
        }
        fill_denm_envelope(denm, parser_epoch, seq_no, rx_mono_ns, sig, out.envelope);
        if ((out.envelope.valid_mask & ipc::kValidPosition) == 0U) {
            out.outcome = DecodeOutcome::DroppedAsn1Error;
            return;
        }
        out.outcome = DecodeOutcome::DecodedDenm;
        return;
    }

    out.outcome = DecodeOutcome::DroppedUnsupportedBtpPort;
}

} // namespace

DecodeResult decode_udp_frame(
    std::span<const std::byte> frame,
    std::uint32_t parser_epoch,
    std::uint32_t seq_no,
    std::uint64_t rx_mono_ns,
    bool allow_fault_inject,
    const SecurityPolicy& security) noexcept {
    DecodeResult out{};

    // Explicitly disclosed opt-in fault injection triggers for A/B crash/hang verification.
    if (allow_fault_inject && frame.size() >= kInjectHangMagic.size()) {
        const std::string_view prefix(reinterpret_cast<const char*>(frame.data()),
                                      frame.size() < 32U ? frame.size() : 32U);
        if (prefix.starts_with(kInjectSigsegvMagic)) {
            out.outcome = DecodeOutcome::InjectedSigsegv;
            return out;
        }
        if (prefix.starts_with(kInjectHangMagic)) {
            out.outcome = DecodeOutcome::InjectedHang;
            return out;
        }
    }

    using namespace vanetza;
    constexpr std::size_t kEthBasic = EthernetHeader::length_bytes + geonet::BasicHeader::length_bytes;
    // Shortest valid unsigned frame; any signed frame is far longer.
    if (frame.size() < kEthBasic + geonet::CommonHeader::length_bytes) {
        out.outcome = DecodeOutcome::DroppedTooShort;
        return out;
    }

    try {
        ByteBuffer raw(frame.size());
        std::memcpy(raw.data(), frame.data(), frame.size());

        const EthernetHeader eth =
            decode_ethernet_header(raw.begin(), raw.begin() + EthernetHeader::length_bytes);
        if (eth.type != access::ethertype::GeoNetworking) {
            out.outcome = DecodeOutcome::DroppedBadEtherType;
            return out;
        }

        geonet::BasicHeader basic{};
        {
            byte_buffer_source src(raw.begin() + EthernetHeader::length_bytes,
                                   raw.begin() + static_cast<std::ptrdiff_t>(kEthBasic));
            boost::iostreams::stream_buffer<byte_buffer_source> stream(src);
            InputArchive ar(stream);
            geonet::deserialize(basic, ar);
        }

        if (basic.next_header == geonet::NextHeaderBasic::Secured) {
            if (security.verifier == nullptr) {
                out.outcome = DecodeOutcome::DroppedSignature;
                out.sig = v2x::SigVerdict::NoTrustConfigured;
                return out;
            }
            const auto secured = std::span<const std::uint8_t>(raw).subspan(kEthBasic);
            v2x::VerifyResult vr = security.verifier->verify(secured, v2x::its_now_us());
            out.sig = vr.verdict;
            if (vr.verdict != v2x::SigVerdict::Verified) {
                out.outcome = DecodeOutcome::DroppedSignature;
                return out;
            }
            decode_gn_payload(vr.plaintext, 0U, parser_epoch, seq_no, rx_mono_ns,
                              ipc::SigStatus::ParserClaimedValid, out);
            // The ITS-AID is signed, the BTP port is inside the signed payload: they must agree.
            if ((out.outcome == DecodeOutcome::DecodedCam && vr.its_aid != aid::CA) ||
                (out.outcome == DecodeOutcome::DecodedDenm && vr.its_aid != aid::DEN)) {
                out.outcome = DecodeOutcome::DroppedSignature;
                out.sig = v2x::SigVerdict::AidPortMismatch;
            }
            return out;
        }

        if (basic.next_header != geonet::NextHeaderBasic::Common) {
            out.outcome = DecodeOutcome::DroppedUnsupportedGeoNet;
            return out;
        }
        if (security.require_signed) {
            out.outcome = DecodeOutcome::DroppedUnsigned;
            return out;
        }
        decode_gn_payload(raw, kEthBasic, parser_epoch, seq_no, rx_mono_ns,
                          ipc::SigStatus::UnsignedTestProfile, out);
        return out;
    } catch (const std::exception&) {
        out.outcome = DecodeOutcome::DroppedAsn1Error;
        return out;
    } catch (...) {
        out.outcome = DecodeOutcome::DroppedAsn1Error;
        return out;
    }
}

} // namespace cits::parser
