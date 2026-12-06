#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

namespace cits {

enum class Err : std::uint8_t {
    Ok = 0,
    InvalidLength,
    InvalidMagic,
    UnsupportedVersion,
    NonZeroReserved,
    CrcMismatch,
    InvalidKind,
    InvalidSignature,
    StaleEpoch,
    FutureTimestamp,
    StaleMessage,
    InvalidFieldMask,
    OutOfBounds,
    RateLimited,
    BufferFull,
    NotFound,
    PermissionDenied,
    OsError,
};

[[nodiscard]] constexpr const char* err_name(Err e) noexcept {
    switch (e) {
        case Err::Ok: return "OK";
        case Err::InvalidLength: return "INVALID_LENGTH";
        case Err::InvalidMagic: return "INVALID_MAGIC";
        case Err::UnsupportedVersion: return "UNSUPPORTED_VERSION";
        case Err::NonZeroReserved: return "NON_ZERO_RESERVED";
        case Err::CrcMismatch: return "CRC_MISMATCH";
        case Err::InvalidKind: return "INVALID_KIND";
        case Err::InvalidSignature: return "INVALID_SIGNATURE";
        case Err::StaleEpoch: return "STALE_EPOCH";
        case Err::FutureTimestamp: return "FUTURE_TIMESTAMP";
        case Err::StaleMessage: return "STALE_MESSAGE";
        case Err::InvalidFieldMask: return "INVALID_FIELD_MASK";
        case Err::OutOfBounds: return "OUT_OF_BOUNDS";
        case Err::RateLimited: return "RATE_LIMITED";
        case Err::BufferFull: return "BUFFER_FULL";
        case Err::NotFound: return "NOT_FOUND";
        case Err::PermissionDenied: return "PERMISSION_DENIED";
        case Err::OsError: return "OS_ERROR";
    }
    return "UNKNOWN";
}

template <typename T, typename E = Err>
class [[nodiscard]] Result {
    static_assert(std::is_nothrow_move_constructible_v<T>, "Result<T> requires nothrow move");
    static_assert(std::is_trivially_copyable_v<E>, "Result<T, E> error type must be trivially copyable");

public:
    static constexpr Result ok(T value) noexcept {
        return Result(std::move(value), true);
    }

    static constexpr Result err(E error) noexcept {
        return Result(error);
    }

    constexpr Result(const Result&) = default;
    constexpr Result(Result&&) noexcept = default;
    constexpr Result& operator=(const Result&) = default;
    constexpr Result& operator=(Result&&) noexcept = default;
    ~Result() = default;

    [[nodiscard]] constexpr bool has_value() const noexcept { return ok_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return ok_; }
    [[nodiscard]] constexpr const T& value() const noexcept { return value_; }
    [[nodiscard]] constexpr T& value() noexcept { return value_; }
    [[nodiscard]] constexpr E error() const noexcept { return error_; }

private:
    constexpr Result(T val, bool) noexcept : value_(std::move(val)), error_{}, ok_(true) {}
    constexpr explicit Result(E e) noexcept : value_{}, error_(e), ok_(false) {}

    T value_;
    E error_;
    bool ok_;
};

} // namespace cits
