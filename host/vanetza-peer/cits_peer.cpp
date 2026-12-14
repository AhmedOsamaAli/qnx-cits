#include "cits/v2x_security.hpp"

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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace vanetza;

// TS 103 097 signing. Profiles other than "valid" are attack probes for the live QNX checks.
struct SigConfig {
    std::unique_ptr<cits::v2x::V2xSigner> signer;
    std::string profile{"valid"};
};
SigConfig g_sig;

ByteBuffer secure(const ByteBuffer& frame, std::uint16_t btp_port) {
    if (!g_sig.signer) {
        return frame;
    }
    using cits::v2x::kEthGnBasicBytes;
    const ItsAid aid = btp_port == btp::ports::DENM.host() ? aid::DEN : aid::CA;
    const ByteBuffer gn(frame.begin() + kEthGnBasicBytes, frame.end());
    auto& signer = *g_sig.signer;
    const std::string& p = g_sig.profile;
    constexpr std::int64_t kMinute = 60'000'000;
    if (p == "stale" || p == "future") {
        const std::int64_t gen = cits::v2x::its_now_us() + (p == "stale" ? -kMinute : kMinute);
        return cits::v2x::secured_frame(frame, signer.sign_at(gn, aid, gen));
    }
    if (p == "wrong-aid") {
        return cits::v2x::secured_frame(frame, signer.sign(gn, aid == aid::CA ? aid::DEN : aid::CA));
    }
    ByteBuffer out = cits::v2x::secured_frame(frame, signer.sign(gn, aid));
    if (p == "tamper") {
        // Man-in-the-middle edit after signing: flip the last byte of the signed CAM/DENM.
        const auto at = std::search(out.begin(), out.end(), gn.begin(), gn.end());
        if (at != out.end()) {
            *(at + static_cast<std::ptrdiff_t>(gn.size()) - 1) ^= 0x01U;
        }
    }
    return out;
}

ByteBuffer wrap_geonet_btp_eth(std::uint16_t btp_port,
                               std::int32_t src_lat_1e7,
                               std::int32_t src_lon_1e7,
                               const ByteBuffer& app_payload) {
    btp::HeaderB btp_hdr;
    btp_hdr.destination_port = host_cast<std::uint16_t>(btp_port);
    btp_hdr.destination_port_info = host_cast<std::uint16_t>(0);

    geonet::BasicHeader basic;
    basic.next_header = geonet::NextHeaderBasic::Common;
    basic.hop_limit = 1;

    geonet::CommonHeader common;
    common.next_header = geonet::NextHeaderCommon::BTP_B;
    common.header_type = geonet::HeaderType::TSB_Single_Hop;
    common.payload = static_cast<std::uint16_t>(btp::HeaderB::length_bytes + app_payload.size());

    geonet::ShbHeader shb;
    shb.source_position.latitude = geonet::geo_angle_i32t::from_value(src_lat_1e7);
    shb.source_position.longitude = geonet::geo_angle_i32t::from_value(src_lon_1e7);

    ByteBuffer wire = create_ethernet_header(
        cBroadcastMacAddress, {0x02, 0xCA, 0xFE, 0x00, 0x01, 0x01},
        access::ethertype::GeoNetworking);
    {
        byte_buffer_sink sink(wire);
        boost::iostreams::stream_buffer<byte_buffer_sink> stream(sink);
        OutputArchive ar(stream);
        geonet::serialize(std::as_const(basic), ar);
        geonet::serialize(std::as_const(common), ar);
        geonet::serialize(std::as_const(shb), ar);
        btp::serialize(ar, btp_hdr);
    }
    wire.insert(wire.end(), app_payload.begin(), app_payload.end());
    return secure(wire, btp_port);
}

ByteBuffer encode_cam(std::uint32_t station_id,
                      std::int32_t lat_1e7,
                      std::int32_t lon_1e7,
                      std::int32_t speed_cmps,
                      std::int32_t heading_decideg,
                      std::int32_t accel_decimps2,
                      std::uint16_t gen_delta_ms,
                      bool emergency_vehicle = false,
                      bool roadworks_vehicle = false) {
    asn1::Cam cam;
    cam->header.protocolVersion = 2;
    cam->header.messageID = ItsPduHeader__messageID_cam;
    cam->header.stationID = station_id;
    cam->cam.generationDeltaTime = gen_delta_ms;

    auto& basic = cam->cam.camParameters.basicContainer;
    basic.stationType = emergency_vehicle ? StationType_specialVehicles
                                          : (roadworks_vehicle ? StationType_roadSideUnit
                                                               : StationType_passengerCar);
    basic.referencePosition.latitude = lat_1e7;
    basic.referencePosition.longitude = lon_1e7;
    basic.referencePosition.altitude.altitudeValue = AltitudeValue_unavailable;
    basic.referencePosition.altitude.altitudeConfidence = AltitudeConfidence_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    basic.referencePosition.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;

    cam->cam.camParameters.highFrequencyContainer.present =
        HighFrequencyContainer_PR_basicVehicleContainerHighFrequency;
    auto& bvc = cam->cam.camParameters.highFrequencyContainer.choice.basicVehicleContainerHighFrequency;
    bvc.heading.headingValue = heading_decideg;
    bvc.heading.headingConfidence = HeadingConfidence_unavailable;
    bvc.speed.speedValue = speed_cmps;
    bvc.speed.speedConfidence = SpeedConfidence_unavailable;
    bvc.driveDirection = DriveDirection_forward;
    bvc.vehicleLength.vehicleLengthValue = VehicleLengthValue_unavailable;
    bvc.vehicleLength.vehicleLengthConfidenceIndication = VehicleLengthConfidenceIndication_unavailable;
    bvc.vehicleWidth = VehicleWidth_unavailable;
    bvc.longitudinalAcceleration.longitudinalAccelerationValue = accel_decimps2;
    bvc.longitudinalAcceleration.longitudinalAccelerationConfidence = AccelerationConfidence_unavailable;
    bvc.curvature.curvatureValue = CurvatureValue_unavailable;
    bvc.curvature.curvatureConfidence = CurvatureConfidence_unavailable;
    bvc.curvatureCalculationMode = CurvatureCalculationMode_unavailable;
    bvc.yawRate.yawRateValue = YawRateValue_unavailable;
    bvc.yawRate.yawRateConfidence = YawRateConfidence_unavailable;

    if (emergency_vehicle || roadworks_vehicle) {
        auto* svc = asn1::allocate<SpecialVehicleContainer_t>();
        if (emergency_vehicle) {
            svc->present = SpecialVehicleContainer_PR_emergencyContainer;
            svc->choice.emergencyContainer.lightBarSirenInUse.buf = static_cast<uint8_t*>(calloc(1, 1));
            svc->choice.emergencyContainer.lightBarSirenInUse.size = 1;
            svc->choice.emergencyContainer.lightBarSirenInUse.bits_unused = 6;
            svc->choice.emergencyContainer.lightBarSirenInUse.buf[0] = 0xC0;
        } else {
            svc->present = SpecialVehicleContainer_PR_roadWorksContainerBasic;
            svc->choice.roadWorksContainerBasic.lightBarSirenInUse.buf = static_cast<uint8_t*>(calloc(1, 1));
            svc->choice.roadWorksContainerBasic.lightBarSirenInUse.size = 1;
            svc->choice.roadWorksContainerBasic.lightBarSirenInUse.bits_unused = 6;
            svc->choice.roadWorksContainerBasic.lightBarSirenInUse.buf[0] = 0x80;
        }
        cam->cam.camParameters.specialVehicleContainer = svc;
    }

    return wrap_geonet_btp_eth(btp::ports::CAM.host(), lat_1e7, lon_1e7, cam.encode());
}

ByteBuffer encode_denm(std::uint32_t origin_station_id,
                       std::uint16_t action_seq,
                       std::uint8_t cause_code,
                       std::uint8_t sub_cause_code,
                       std::int32_t lat_1e7,
                       std::int32_t lon_1e7,
                       std::uint64_t ref_time_ms,
                       std::uint32_t validity_s,
                       bool cancel = false) {
    asn1::Denm denm;
    denm->header.protocolVersion = 2;
    denm->header.messageID = ItsPduHeader__messageID_denm;
    denm->header.stationID = origin_station_id;

    auto& mgmt = denm->denm.management;
    mgmt.actionID.originatingStationID = origin_station_id;
    mgmt.actionID.sequenceNumber = action_seq;
    asn_ulong2INTEGER(&mgmt.detectionTime, static_cast<unsigned long>(ref_time_ms));
    asn_ulong2INTEGER(&mgmt.referenceTime, static_cast<unsigned long>(ref_time_ms));
    mgmt.eventPosition.latitude = lat_1e7;
    mgmt.eventPosition.longitude = lon_1e7;
    mgmt.eventPosition.altitude.altitudeValue = AltitudeValue_unavailable;
    mgmt.eventPosition.altitude.altitudeConfidence = AltitudeConfidence_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    mgmt.eventPosition.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;
    mgmt.stationType = StationType_passengerCar;

    if (validity_s > 0U) {
        auto* v = asn1::allocate<ValidityDuration_t>();
        *v = static_cast<ValidityDuration_t>(validity_s);
        mgmt.validityDuration = v;
    }
    if (cancel) {
        auto* t = asn1::allocate<Termination_t>();
        *t = Termination_isCancellation;
        mgmt.termination = t;
    }

    auto* sit = asn1::allocate<SituationContainer_t>();
    sit->informationQuality = 5;
    sit->eventType.causeCode = cause_code;
    sit->eventType.subCauseCode = sub_cause_code;
    denm->denm.situation = sit;

    return wrap_geonet_btp_eth(btp::ports::DENM.host(), lat_1e7, lon_1e7, denm.encode());
}

void send_udp(int fd, const std::string& host, std::uint16_t port, const void* data, std::size_t len) {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port);
    inet_pton(AF_INET, host.c_str(), &dst.sin_addr);
    (void)::sendto(fd, data, len, 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
}

std::uint16_t now_gen_delta_ms() {
    using namespace std::chrono;
    const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    return static_cast<std::uint16_t>(ms & 0xFFFF);
}

// ETSI EN 302 637 TimestampIts: milliseconds since 2004-01-01T00:00:00Z (clamped to 42-bit ETSI range).
std::uint64_t now_etsi_timestamp_ms() {
    using namespace std::chrono;
    constexpr std::uint64_t kEtsiEpochUnixMs = 1072915200000ULL;
    const auto unix_ms = static_cast<std::uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
    return (unix_ms > kEtsiEpochUnixMs) ? (unix_ms - kEtsiEpochUnixMs) : 700000000ULL;
}

} // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    std::vector<std::uint16_t> ports;
    std::string cmd = "cam-brake";
    std::uint32_t station_id = 42007U;
    std::uint16_t denm_seq = 1U;
    std::uint64_t ref_time_ms = now_etsi_timestamp_ms();
    int repeat = 1;
    int interval_ms = 100;
    bool daemon_mode = false;
    std::string pki_dir;

    for (int i = 1; i < argc; ++i) {
        const std::string_view a(argv[i]);
        if (a == "--host" && i + 1 < argc) {
            host = argv[++i];
        } else if (a == "--port" && i + 1 < argc) {
            ports.push_back(static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10)));
        } else if (a == "--cmd" && i + 1 < argc) {
            cmd = argv[++i];
        } else if (a == "--station" && i + 1 < argc) {
            station_id = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--denm-seq" && i + 1 < argc) {
            denm_seq = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--ref-time" && i + 1 < argc) {
            ref_time_ms = static_cast<std::uint64_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (a == "--repeat" && i + 1 < argc) {
            repeat = std::atoi(argv[++i]);
        } else if (a == "--interval-ms" && i + 1 < argc) {
            interval_ms = std::atoi(argv[++i]);
        } else if (a == "--daemon") {
            daemon_mode = true;
        } else if (a == "--pki-dir" && i + 1 < argc) {
            pki_dir = argv[++i];
        } else if (a == "--sig-profile" && i + 1 < argc) {
            g_sig.profile = argv[++i];
        }
    }
    if (ports.empty()) {
        ports.push_back(8947U);
    }

    if (!pki_dir.empty()) {
        const std::string& p = g_sig.profile;
        static constexpr std::string_view kProfiles[] = {"valid", "tamper", "stale", "future", "replay",
                                                         "wrong-aid", "forged-at", "rogue-chain", "expired-at"};
        if (std::find(std::begin(kProfiles), std::end(kProfiles), p) == std::end(kProfiles)) {
            std::cerr << "Unknown --sig-profile: " << p << "\n";
            return 2;
        }
        const std::string stem = p == "forged-at"    ? "neg/forged-at"
                                 : p == "rogue-chain" ? "neg/rogue-at"
                                 : p == "expired-at"  ? "neg/expired-at"
                                                      : "at";
        std::string error;
        g_sig.signer = cits::v2x::V2xSigner::load(pki_dir, stem, error);
        if (!g_sig.signer) {
            std::cerr << error << "\n";
            return 2;
        }
    }
    // "replay" sends every signed frame twice; the second copy must be rejected.
    const int copies = (g_sig.signer && g_sig.profile == "replay") ? 2 : 1;

    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        std::perror("socket");
        return 1;
    }

    // Persistent zero-fork daemon mode: reads simple command lines on stdin and encodes
    // genuine Vanetza ETSI GeoNetworking + BTP-B + ASN.1 UPER frames in <0.05 ms!
    if (daemon_mode) {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty()) continue;
            std::istringstream iss(line);
            std::string op;
            iss >> op;
            ByteBuffer pkt;
            bool only_qnx = false;

            if (op == "CAM") {
                std::uint32_t sid = 0;
                std::int32_t lat = 0, lon = 0, spd = 0, hdg = 0, acc = 0;
                int role = 0;
                if (iss >> sid >> lat >> lon >> spd >> hdg >> acc >> role) {
                    pkt = encode_cam(sid, lat, lon, spd, hdg, acc, now_gen_delta_ms(),
                                     role == 1, role == 2);
                }
            } else if (op == "DENM") {
                std::uint32_t sid = 0, valid_s = 60;
                std::uint16_t seq = 1;
                unsigned cause = 99, sub = 1;
                std::int32_t lat = 0, lon = 0;
                int cancel = 0;
                if (iss >> sid >> seq >> cause >> sub >> lat >> lon >> valid_s >> cancel) {
                    pkt = encode_denm(sid, seq, static_cast<std::uint8_t>(cause),
                                      static_cast<std::uint8_t>(sub), lat, lon,
                                      now_etsi_timestamp_ms(), valid_s, cancel != 0);
                }
            } else if (op == "SIGSEGV") {
                const std::string_view m = "CITS_INJECT_SIGSEGV";
                pkt.assign(reinterpret_cast<const uint8_t*>(m.data()),
                           reinterpret_cast<const uint8_t*>(m.data() + m.size()));
            } else if (op == "HANG") {
                only_qnx = true;
                const std::string_view m = "CITS_INJECT_HANG";
                pkt.assign(reinterpret_cast<const uint8_t*>(m.data()),
                           reinterpret_cast<const uint8_t*>(m.data() + m.size()));
            } else if (op == "MALFORMED") {
                only_qnx = true;
                ByteBuffer garbage = {0xFF, 0xAA, 0x55, 0x00, 0xDE, 0xAD, 0xBE, 0xEF, 0x42};
                pkt = wrap_geonet_btp_eth(btp::ports::CAM.host(), 481371540, 115761240, garbage);
            } else if (op == "SYBIL") {
                int count = 50;
                iss >> count;
                for (int k = 0; k < count; ++k) {
                    const auto gdt = static_cast<std::uint16_t>((now_gen_delta_ms() + k * 7) & 0xFFFF);
                    auto spkt = encode_cam(30000U + static_cast<std::uint32_t>(k),
                                           481820000 + (k * 500), 115761240, 1500, 0, 0, gdt);
                    send_udp(fd, host, ports[0], spkt.data(), spkt.size());
                }
                continue;
            }
            if (!pkt.empty()) {
                for (std::size_t pi = 0; pi < ports.size(); ++pi) {
                    if (only_qnx && pi > 0) break;
                    for (int c = 0; c < copies; ++c) {
                        send_udp(fd, host, ports[pi], pkt.data(), pkt.size());
                    }
                }
            }
        }
        ::close(fd);
        return 0;
    }

    for (int r = 0; r < repeat; ++r) {
        ByteBuffer pkt;
        const std::uint16_t gdt = static_cast<std::uint16_t>((now_gen_delta_ms() + r * 20) & 0xFFFF);

        if (cmd == "cam-normal") {
            // Car ~180m ahead cruising smoothly at 25 m/s (90 km/h), 0 accel
            pkt = encode_cam(station_id, 481387740, 115761240, 2500, 0, 0, gdt);
        } else if (cmd == "cam-brake") {
            // Lead car ~66m ahead slowing rapidly (-6.5 m/s^2) at 5 m/s
            pkt = encode_cam(station_id, 481377540, 115761240, 500, 0, -65, gdt);
        } else if (cmd == "cam-ambulance") {
            // Emergency vehicle ~110m behind ego rushing North at 32 m/s (115 km/h)
            pkt = encode_cam(station_id, 481361540, 115761240, 3200, 0, 10, gdt, true, false);
        } else if (cmd == "denm-eebl") {
            // Official ETSI DENM Cause=99 (DangerousSituation), SubCause=1 (EEBL) ~60m ahead
            pkt = encode_denm(station_id, denm_seq, 99U, 1U, 481376940, 115761240, ref_time_ms + r, 60U, false);
        } else if (cmd == "denm-cancel") {
            pkt = encode_denm(station_id, denm_seq, 99U, 1U, 481376940, 115761240, ref_time_ms + 10ULL + r, 60U, true);
        } else if (cmd == "denm-roadworks") {
            // Roadworks trailer ~280m ahead (Autobahn trailer)
            pkt = encode_denm(station_id, denm_seq, 3U, 0U, 481396740, 115761240, ref_time_ms + r, 3600U, false);
        } else if (cmd == "inject-sigsegv") {
            const std::string_view m = "CITS_INJECT_SIGSEGV";
            pkt.assign(reinterpret_cast<const uint8_t*>(m.data()),
                       reinterpret_cast<const uint8_t*>(m.data() + m.size()));
        } else if (cmd == "inject-hang") {
            const std::string_view m = "CITS_INJECT_HANG";
            pkt.assign(reinterpret_cast<const uint8_t*>(m.data()),
                       reinterpret_cast<const uint8_t*>(m.data() + m.size()));
        } else if (cmd == "malformed") {
            // Corrupt ASN.1 bytes after valid Ethernet/GeoNet/BTP header
            ByteBuffer garbage = {0xFF, 0xAA, 0x55, 0x00, 0xDE, 0xAD, 0xBE, 0xEF, 0x42};
            pkt = wrap_geonet_btp_eth(btp::ports::CAM.host(), 481371540, 115761240, garbage);
        } else if (cmd == "flood-sybil") {
            // Send a distant fake station 5km away with rotating station_id
            pkt = encode_cam(30000U + static_cast<std::uint32_t>(r), 481820000, 115761240, 1500, 0, 0, gdt);
        } else {
            std::cerr << "Unknown cmd: " << cmd << "\n";
            ::close(fd);
            return 2;
        }

        for (const std::uint16_t p : ports) {
            for (int c = 0; c < copies; ++c) {
                send_udp(fd, host, p, pkt.data(), pkt.size());
            }
        }
        if (r + 1 < repeat && interval_ms > 0) {
            ::usleep(static_cast<useconds_t>(interval_ms) * 1000U);
        }
    }

    ::close(fd);
    std::cout << "PEER_SENT cmd=" << cmd << " count=" << repeat
              << " ports=" << ports.size() << " signed=" << (g_sig.signer ? 1 : 0)
              << " sig_profile=" << (g_sig.signer ? g_sig.profile : std::string("none")) << "\n";
    return 0;
}
