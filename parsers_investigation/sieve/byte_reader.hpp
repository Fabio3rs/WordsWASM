#pragma once

#include "words/lifetime.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>

// Bounds-checked reading of the model images; empty results mean the bytes
// ended or a number is out of range.
namespace parsers {

class ByteReader final {
  public:
    explicit ByteReader(
        const std::span<const std::byte> bytes WORDS_LIFETIMEBOUND) noexcept
        : bytes_{bytes} {}

    [[nodiscard]] std::optional<std::uint8_t> byte() noexcept {
        if (bytes_.empty()) {
            return std::nullopt;
        }
        const auto value = std::to_integer<std::uint8_t>(bytes_.front());
        bytes_ = bytes_.subspan(1U);
        return value;
    }

    [[nodiscard]] std::optional<std::uint32_t> varint() noexcept {
        std::uint64_t value{};
        for (std::uint32_t shift = 0U; shift < 35U; shift += 7U) {
            const auto part = byte();
            if (!part) {
                return std::nullopt;
            }
            value |= std::uint64_t{*part & 0x7FU} << shift;
            if ((*part & 0x80U) == 0U) {
                return value <= std::numeric_limits<std::uint32_t>::max()
                           ? std::optional{static_cast<std::uint32_t>(value)}
                           : std::nullopt;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::string> text() {
        const auto size = varint();
        if (!size || *size > bytes_.size()) {
            return std::nullopt;
        }
        std::string result(*size, '\0');
        std::ranges::transform(
            bytes_.first(*size), result.begin(),
            [](const std::byte value) { return static_cast<char>(value); });
        bytes_ = bytes_.subspan(*size);
        return result;
    }

    // IEEE 754 single precision, little endian.
    [[nodiscard]] std::optional<float> real() noexcept {
        std::uint32_t bits{};
        for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
            const auto part = byte();
            if (!part) {
                return std::nullopt;
            }
            bits |= std::uint32_t{*part} << shift;
        }
        return std::bit_cast<float>(bits);
    }

    [[nodiscard]] std::size_t left() const noexcept { return bytes_.size(); }

  private:
    std::span<const std::byte> bytes_;
};

} // namespace parsers
