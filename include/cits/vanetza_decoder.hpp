#pragma once

#include "cits/ipc_contract.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace cits::parser {

enum class DecodeOutcome : std::uint8_t {
    DecodedCam = 0,
    DecodedDenm,
    DroppedTooShort,
    DroppedBadEtherType,
    DroppedUnsupportedGeoNet,
    DroppedUnsupportedBtpPort,
    DroppedAsn1Error,
    InjectedSigsegv,
    InjectedHang,
};

struct DecodeResult {
    DecodeOutcome outcome{DecodeOutcome::DroppedAsn1Error};
    ipc::CitsEventEnvelope envelope{};
};

// Decodes a standard Vanetza UdpLink frame (14B Ethernet + GeoNet + BTP-B + ETSI CAM/DENM)
// into a verified, fixed-point CitsEventEnvelope. Exceptions from Vanetza/Boost are caught internally.
[[nodiscard]] DecodeResult decode_udp_frame(
    std::span<const std::byte> frame,
    std::uint32_t parser_epoch,
    std::uint32_t seq_no,
    std::uint64_t rx_mono_ns,
    bool allow_fault_inject) noexcept;

} // namespace cits::parser
