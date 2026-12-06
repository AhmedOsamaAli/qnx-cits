#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>

namespace cits {

template <typename T, std::size_t Capacity>
class FixedVector {
    static_assert(Capacity > 0);
    static_assert(std::is_trivially_copyable_v<T>);

public:
    constexpr void clear() noexcept { size_ = 0; }
    [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
    [[nodiscard]] constexpr std::size_t capacity() const noexcept { return Capacity; }
    [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] constexpr bool full() const noexcept { return size_ == Capacity; }

    [[nodiscard]] constexpr bool push_back(const T& item) noexcept {
        if (size_ >= Capacity) {
            return false;
        }
        data_[size_++] = item;
        return true;
    }

    constexpr void swap_erase(std::size_t idx) noexcept {
        if (idx >= size_) {
            return;
        }
        if (idx + 1U < size_) {
            data_[idx] = data_[size_ - 1U];
        }
        --size_;
    }

    [[nodiscard]] constexpr T& operator[](std::size_t idx) noexcept { return data_[idx]; }
    [[nodiscard]] constexpr const T& operator[](std::size_t idx) const noexcept { return data_[idx]; }

    [[nodiscard]] constexpr T* begin() noexcept { return data_.data(); }
    [[nodiscard]] constexpr T* end() noexcept { return data_.data() + size_; }
    [[nodiscard]] constexpr const T* begin() const noexcept { return data_.data(); }
    [[nodiscard]] constexpr const T* end() const noexcept { return data_.data() + size_; }

private:
    std::array<T, Capacity> data_{};
    std::size_t size_{0};
};

// Zero-allocation, locale-independent bounded JSON builder (no snprintf, no heap).
class FixedJsonWriter {
public:
    explicit FixedJsonWriter(std::span<char> buffer) noexcept : buf_(buffer) {}

    [[nodiscard]] bool overflowed() const noexcept { return overflow_; }
    [[nodiscard]] std::size_t size() const noexcept { return pos_; }
    [[nodiscard]] std::string_view view() const noexcept {
        return std::string_view(buf_.data(), pos_);
    }

    void raw(std::string_view sv) noexcept {
        if (overflow_) {
            return;
        }
        if (sv.size() > remaining_writable()) {
            overflow_ = true;
            return;
        }
        if (!sv.empty()) {
            std::memcpy(buf_.data() + pos_, sv.data(), sv.size());
            pos_ += sv.size();
        }
    }

    void ch(char c) noexcept {
        if (overflow_) {
            return;
        }
        if (1U > remaining_writable()) {
            overflow_ = true;
            return;
        }
        buf_[pos_++] = c;
    }

    void quoted(std::string_view sv) noexcept {
        ch('"');
        for (const char c : sv) {
            if (c == '"' || c == '\\') {
                ch('\\');
                ch(c);
            } else if (static_cast<unsigned char>(c) < 0x20U) {
                ch(' ');
            } else {
                ch(c);
            }
        }
        ch('"');
    }

    void key(std::string_view k) noexcept {
        quoted(k);
        ch(':');
    }

    void boolean(bool v) noexcept {
        raw(v ? "true" : "false");
    }

    void null_val() noexcept {
        raw("null");
    }

    void i64(std::int64_t v) noexcept {
        std::array<char, 24> tmp{};
        const auto res = std::to_chars(tmp.data(), tmp.data() + tmp.size(), v);
        if (res.ec != std::errc{}) {
            overflow_ = true;
            return;
        }
        raw(std::string_view(tmp.data(), static_cast<std::size_t>(res.ptr - tmp.data())));
    }

    void u64(std::uint64_t v) noexcept {
        std::array<char, 24> tmp{};
        const auto res = std::to_chars(tmp.data(), tmp.data() + tmp.size(), v);
        if (res.ec != std::errc{}) {
            overflow_ = true;
            return;
        }
        raw(std::string_view(tmp.data(), static_cast<std::size_t>(res.ptr - tmp.data())));
    }

    void fixed_decimal(std::int64_t scaled, std::int64_t scale, int frac_digits) noexcept {
        if (scaled < 0) {
            ch('-');
            const auto mag = static_cast<std::uint64_t>(-(scaled + 1)) + 1ULL;
            const auto uscale = static_cast<std::uint64_t>(scale);
            u64(mag / uscale);
            write_frac(mag % uscale, frac_digits);
            return;
        }
        const auto mag = static_cast<std::uint64_t>(scaled);
        const auto uscale = static_cast<std::uint64_t>(scale);
        u64(mag / uscale);
        write_frac(mag % uscale, frac_digits);
    }

    void finish_null_terminated() noexcept {
        if (!buf_.empty()) {
            const std::size_t idx = (pos_ < buf_.size()) ? pos_ : (buf_.size() - 1U);
            buf_[idx] = '\0';
        }
    }

private:
    [[nodiscard]] std::size_t remaining_writable() const noexcept {
        if (buf_.size() <= 1U || pos_ >= buf_.size() - 1U) {
            return 0U;
        }
        return (buf_.size() - 1U) - pos_;
    }

    void write_frac(std::uint64_t rem, int frac_digits) noexcept {
        if (frac_digits <= 0) {
            return;
        }
        ch('.');
        std::array<char, 16> digits{};
        const int count = (frac_digits > 15) ? 15 : frac_digits;
        for (int i = count - 1; i >= 0; --i) {
            digits[static_cast<std::size_t>(i)] = static_cast<char>('0' + (rem % 10ULL));
            rem /= 10ULL;
        }
        raw(std::string_view(digits.data(), static_cast<std::size_t>(count)));
    }

    std::span<char> buf_;
    std::size_t pos_{0};
    bool overflow_{false};
};

} // namespace cits
