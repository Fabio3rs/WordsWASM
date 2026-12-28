#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Feature hashing shared by the linear models of this investigation.
namespace parsers::hashing {

[[nodiscard]] constexpr std::uint64_t mix(std::uint64_t value) noexcept {
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

[[nodiscard]] constexpr std::uint64_t
combine(const std::initializer_list<std::uint64_t> values) noexcept {
    std::uint64_t hash{0x9e3779b97f4a7c15ULL};
    for (const auto value : values) {
        hash = mix(hash ^ (value + 0x9e3779b97f4a7c15ULL));
    }
    return hash;
}

[[nodiscard]] constexpr std::uint64_t
text_hash(const std::string_view text) noexcept {
    std::uint64_t hash{text.size()};
    for (const char character : text) {
        hash = mix(hash ^ static_cast<unsigned char>(character));
    }
    return hash;
}

template <typename T>
    requires std::is_enum_v<T>
[[nodiscard]] constexpr std::uint64_t code(const T value) noexcept {
    return static_cast<std::uint64_t>(std::to_underlying(value));
}

template <std::integral T>
[[nodiscard]] constexpr std::uint64_t code(const T value) noexcept {
    return static_cast<std::uint64_t>(value);
}

// Finished weights: one signed byte per slot, so a lookup is one load. Models
// are stored sparsely as (key, weight) pairs.
class Weights final {
  public:
    static constexpr double step{0.05};

    explicit Weights(const std::uint32_t bits)
        : table_(std::size_t{1U} << bits) {}

    template <std::floating_point T>
    [[nodiscard]] static Weights quantize(const std::span<const T> trained,
                                          const std::uint32_t bits,
                                          const double minimum) {
        constexpr double limit{127.0};
        Weights result{bits};
        for (std::size_t key = 0; key < trained.size(); ++key) {
            const auto value = static_cast<double>(trained[key]);
            if (std::abs(value) >= minimum) {
                result.table_[key] = static_cast<std::int8_t>(
                    std::clamp(std::round(value / step), -limit, limit));
            }
        }
        return result;
    }

    [[nodiscard]] static Weights
    unpack(const std::span<const std::uint32_t> keys,
           const std::span<const std::int8_t> values,
           const std::uint32_t bits) {
        Weights result{bits};
        if (keys.size() != values.size()) {
            throw std::runtime_error{"model keys and weights do not match"};
        }
        for (std::size_t index = 0; index < keys.size(); ++index) {
            if (keys[index] >= result.table_.size()) {
                throw std::runtime_error{"model key is out of range"};
            }
            result.table_[keys[index]] = values[index];
        }
        return result;
    }

    [[nodiscard]] std::pair<std::vector<std::uint32_t>,
                            std::vector<std::int8_t>>
    pack() const {
        std::pair<std::vector<std::uint32_t>, std::vector<std::int8_t>> result;
        for (std::size_t key = 0; key < table_.size(); ++key) {
            if (table_[key] != 0) {
                result.first.push_back(static_cast<std::uint32_t>(key));
                result.second.push_back(table_[key]);
            }
        }
        return result;
    }

    void set(const std::uint32_t key, const std::int8_t value) {
        table_.at(key) = value;
    }

    [[nodiscard]] double operator[](const std::uint32_t key) const noexcept {
        return step * static_cast<double>(table_[key]);
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return table_.size() - static_cast<std::size_t>(
                                   std::ranges::count(table_, std::int8_t{0}));
    }

  private:
    std::vector<std::int8_t> table_;
};

} // namespace parsers::hashing
