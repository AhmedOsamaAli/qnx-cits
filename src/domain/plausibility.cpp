#include "cits/plausibility.hpp"

#include <cstring>

namespace cits::plausibility {

namespace {

[[nodiscard]] bool all_zero(std::span<const std::uint8_t> bytes) noexcept {
    for (const std::uint8_t b : bytes) {
        if (b != 0U) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool is_valid_sig_status(std::uint8_t s) noexcept {
    return s <= static_cast<std::uint8_t>(ipc::SigStatus::UnknownCert);
}

[[nodiscard]] bool is_valid_special_role(std::uint8_t r) noexcept {
    return r <= static_cast<std::uint8_t>(ipc::SpecialVehicleRole::Rescue);
}

[[nodiscard]] bool is_valid_denm_term(std::uint8_t t) noexcept {
    return t <= static_cast<std::uint8_t>(ipc::DenmTermination::Negation);
}

} // namespace

Result<ipc::CitsEventEnvelope> validate_envelope(
    std::span<const std::byte> raw_bytes,
    std::uint32_t expected_epoch,
    std::uint64_t now_mono_ns) noexcept {
    if (raw_bytes.size() != sizeof(ipc::CitsEventEnvelope)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidLength);
    }

    ipc::CitsEventEnvelope env{};
    std::memcpy(&env, raw_bytes.data(), sizeof(env));

    if (env.magic != ipc::kContractMagic) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidMagic);
    }
    if (env.version != ipc::kContractVersion) {
        return Result<ipc::CitsEventEnvelope>::err(Err::UnsupportedVersion);
    }
    if (!all_zero(env.reserved)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::NonZeroReserved);
    }
    if (!ipc::verify_crc(env)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::CrcMismatch);
    }

    if ((env.valid_mask & static_cast<std::uint16_t>(~ipc::kValidAllKnown)) != 0U) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidFieldMask);
    }

    if (env.kind < static_cast<std::uint8_t>(ipc::MsgKind::CamEvent) ||
        env.kind > static_cast<std::uint8_t>(ipc::MsgKind::ParserHeartbeat)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidKind);
    }

    if (!is_valid_sig_status(env.sig_status)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidSignature);
    }
    if (env.sig_status == static_cast<std::uint8_t>(ipc::SigStatus::Invalid) ||
        env.sig_status == static_cast<std::uint8_t>(ipc::SigStatus::UnknownCert)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidSignature);
    }

    if (expected_epoch == 0U || env.parser_epoch != expected_epoch) {
        return Result<ipc::CitsEventEnvelope>::err(Err::StaleEpoch);
    }
    if (env.seq_no == 0U) {
        return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
    }
    if (env.rx_mono_ns > now_mono_ns) {
        return Result<ipc::CitsEventEnvelope>::err(Err::FutureTimestamp);
    }

    const std::uint64_t age_ns = now_mono_ns - env.rx_mono_ns;
    const auto kind = static_cast<ipc::MsgKind>(env.kind);

    if (kind == ipc::MsgKind::ParserHeartbeat) {
        if (age_ns > kMaxHeartbeatReceiveAgeNs) {
            return Result<ipc::CitsEventEnvelope>::err(Err::StaleMessage);
        }
        return Result<ipc::CitsEventEnvelope>::ok(env);
    }

    if (kind == ipc::MsgKind::CamEvent && age_ns > kMaxCamReceiveAgeNs) {
        return Result<ipc::CitsEventEnvelope>::err(Err::StaleMessage);
    }
    if (kind == ipc::MsgKind::DenmEvent && age_ns > kMaxDenmReceiveAgeNs) {
        return Result<ipc::CitsEventEnvelope>::err(Err::StaleMessage);
    }

    // Both CAM and DENM require a valid WGS84 position (never unavailable sentinel).
    if ((env.valid_mask & ipc::kValidPosition) == 0U) {
        return Result<ipc::CitsEventEnvelope>::err(Err::InvalidFieldMask);
    }
    if (!is_etsi_position_valid(env.latitude_1e7, env.longitude_1e7)) {
        return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
    }

    // Optional kinematic fields validated strictly whenever declared valid.
    if ((env.valid_mask & ipc::kValidSpeed) != 0U) {
        if (!is_etsi_speed_valid(env.speed_cmps)) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
    }
    if ((env.valid_mask & ipc::kValidHeading) != 0U) {
        if (env.heading_cdeg < 0 || env.heading_cdeg > ipc::kMaxHeadingCdeg) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
    }
    if ((env.valid_mask & ipc::kValidLongAccel) != 0U) {
        if (env.long_accel_cmps2 < ipc::kMinAccelCmps2 ||
            env.long_accel_cmps2 > ipc::kMaxAccelCmps2) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
    }
    if ((env.valid_mask & ipc::kValidSpecialRole) != 0U) {
        if (!is_valid_special_role(env.special_vehicle_role)) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
    }

    if (kind == ipc::MsgKind::DenmEvent) {
        if ((env.valid_mask & ipc::kValidDenmAction) == 0U) {
            return Result<ipc::CitsEventEnvelope>::err(Err::InvalidFieldMask);
        }
        if (!is_valid_denm_term(env.denm_termination)) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
        if (env.validity_duration_s > ipc::kMaxDenmValiditySec) {
            return Result<ipc::CitsEventEnvelope>::err(Err::OutOfBounds);
        }
    }

    return Result<ipc::CitsEventEnvelope>::ok(env);
}

Result<ipc::EgoPoseUpdate> validate_ego_pose(
    std::span<const std::byte> raw_bytes,
    std::uint64_t now_mono_ns) noexcept {
    if (raw_bytes.size() != sizeof(ipc::EgoPoseUpdate)) {
        return Result<ipc::EgoPoseUpdate>::err(Err::InvalidLength);
    }

    ipc::EgoPoseUpdate pose{};
    std::memcpy(&pose, raw_bytes.data(), sizeof(pose));

    if (pose.magic != ipc::kContractMagic) {
        return Result<ipc::EgoPoseUpdate>::err(Err::InvalidMagic);
    }
    if (pose.version != ipc::kContractVersion) {
        return Result<ipc::EgoPoseUpdate>::err(Err::UnsupportedVersion);
    }
    if (pose.reserved0 != 0U || pose.reserved1 != 0U) {
        return Result<ipc::EgoPoseUpdate>::err(Err::NonZeroReserved);
    }
    if (!ipc::verify_crc(pose)) {
        return Result<ipc::EgoPoseUpdate>::err(Err::CrcMismatch);
    }
    if (pose.ts_mono_ns > now_mono_ns) {
        return Result<ipc::EgoPoseUpdate>::err(Err::FutureTimestamp);
    }
    constexpr std::uint64_t kMaxEgoReceiveAgeNs = 2'000'000'000ULL;
    if ((now_mono_ns - pose.ts_mono_ns) > kMaxEgoReceiveAgeNs) {
        return Result<ipc::EgoPoseUpdate>::err(Err::StaleMessage);
    }
    if (!is_etsi_position_valid(pose.latitude_1e7, pose.longitude_1e7) ||
        !is_etsi_speed_valid(pose.speed_cmps) ||
        pose.heading_cdeg < 0 || pose.heading_cdeg > ipc::kMaxHeadingCdeg) {
        return Result<ipc::EgoPoseUpdate>::err(Err::OutOfBounds);
    }

    return Result<ipc::EgoPoseUpdate>::ok(pose);
}

Result<ipc::SupervisorCtlRequest> validate_supervisor_ctl(
    std::span<const std::byte> raw_bytes) noexcept {
    if (raw_bytes.size() != sizeof(ipc::SupervisorCtlRequest)) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::InvalidLength);
    }

    ipc::SupervisorCtlRequest req{};
    std::memcpy(&req, raw_bytes.data(), sizeof(req));

    if (req.magic != ipc::kContractMagic) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::InvalidMagic);
    }
    if (req.version != ipc::kContractVersion) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::UnsupportedVersion);
    }
    if (req.reserved0 != 0U) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::NonZeroReserved);
    }
    if (!ipc::verify_crc(req)) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::CrcMismatch);
    }

    if (req.op != static_cast<std::uint8_t>(ipc::SupervisorCtlOp::SetParserStateAndEpoch) &&
        req.op != static_cast<std::uint8_t>(ipc::SupervisorCtlOp::QueryAdvisorHealth)) {
        return Result<ipc::SupervisorCtlRequest>::err(Err::InvalidKind);
    }

    if (req.op == static_cast<std::uint8_t>(ipc::SupervisorCtlOp::SetParserStateAndEpoch)) {
        if (req.parser_event < static_cast<std::uint8_t>(ipc::SupervisorParserEvent::ParserStarting) ||
            req.parser_event > static_cast<std::uint8_t>(ipc::SupervisorParserEvent::ParserLockedOut)) {
            return Result<ipc::SupervisorCtlRequest>::err(Err::OutOfBounds);
        }
        if (req.new_epoch == 0U) {
            return Result<ipc::SupervisorCtlRequest>::err(Err::OutOfBounds);
        }
    }

    return Result<ipc::SupervisorCtlRequest>::ok(req);
}

} // namespace cits::plausibility
