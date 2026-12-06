#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace cits {

namespace detail {

inline constexpr std::uint32_t kCrc32cPoly = 0x82F63B78U;

consteval std::array<std::uint32_t, 256> make_crc32c_table() noexcept {
    std::array<std::uint32_t, 256> tbl{};
    for (std::uint32_t i = 0; i < 256U; ++i) {
        std::uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = (c & 1U) ? ((c >> 1U) ^ kCrc32cPoly) : (c >> 1U);
        }
        tbl[i] = c;
    }
    return tbl;
}

inline constexpr std::array<std::uint32_t, 256> kCrc32cTable = make_crc32c_table();

} // namespace detail

[[nodiscard]] constexpr std::uint32_t crc32c(std::span<const std::byte> data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::byte b : data) {
        const auto idx = static_cast<std::uint8_t>((crc ^ static_cast<std::uint8_t>(b)) & 0xFFU);
        crc = (crc >> 8U) ^ detail::kCrc32cTable[idx];
    }
    return ~crc;
}

} // namespace cits
