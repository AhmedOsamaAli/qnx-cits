#pragma once

#include "cits/ipc_contract.hpp"
#include "cits/sig_verdict.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace cits::v2x {
class V2xVerifier;
}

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
    DroppedUnsigned,  // require_signed is set and the frame had no TS 103 097 header
    DroppedSignature, // secured frame failed verification; DecodeResult::sig says why
};

struct DecodeResult {
    DecodeOutcome outcome{DecodeOutcome::DroppedAsn1Error};
    v2x::SigVerdict sig{v2x::SigVerdict::NotChecked};
    ipc::CitsEventEnvelope envelope{};
};

struct SecurityPolicy {
    v2x::V2xVerifier* verifier{nullptr}; // null: every secured frame is dropped
    bool require_signed{false};          // drop frames without a TS 103 097 signature
};

// Decodes a standard Vanetza UdpLink frame (14B Ethernet + GeoNet [+ TS 103 097 SignedData] +
// BTP-B + ETSI CAM/DENM) into a verified, fixed-point CitsEventEnvelope. Signed frames that
// verify are stamped SigStatus::ParserClaimedValid. Exceptions from Vanetza/Boost are caught.
[[nodiscard]] DecodeResult decode_udp_frame(
    std::span<const std::byte> frame,
    std::uint32_t parser_epoch,
    std::uint32_t seq_no,
    std::uint64_t rx_mono_ns,
    bool allow_fault_inject,
    const SecurityPolicy& security = {}) noexcept;

} // namespace cits::parser
