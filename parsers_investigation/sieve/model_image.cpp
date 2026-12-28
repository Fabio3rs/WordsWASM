#include "crf_lattice.hpp"
#include "lattice_crf.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

// Binary model image. Integers are LEB128 varints:
//   magic, format version, feature version, key bits, lexical (0/1),
//   temperature x100, number of provenance entries, of function words and of
//   weights; then the strings (length, bytes) and the weights in key order
//   (distance from the previous key, one signed byte).
// Damage that keeps the image well formed goes unnoticed: whoever ships the
// file must also ship its hash.
namespace parsers::crf {
namespace {

constexpr std::array<std::uint8_t, 8> magic{'W',   'W',   'C',   'R',
                                            0x0DU, 0x0AU, 0x1AU, 0x0AU};
constexpr std::uint32_t format_version{1U};
constexpr std::uint32_t maximum_temperature{10'000U};

class Reader final {
  public:
    explicit Reader(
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

    [[nodiscard]] std::size_t left() const noexcept { return bytes_.size(); }

  private:
    std::span<const std::byte> bytes_;
};

class Writer final {
  public:
    void byte(const std::uint8_t value) {
        bytes_.push_back(static_cast<std::byte>(value));
    }
    void varint(std::uint32_t value) {
        while (value > 0x7FU) {
            byte(static_cast<std::uint8_t>((value & 0x7FU) | 0x80U));
            value >>= 7U;
        }
        byte(static_cast<std::uint8_t>(value));
    }
    void size(const std::size_t value) {
        varint(static_cast<std::uint32_t>(value));
    }
    void text(const std::string_view value) {
        size(value.size());
        for (const char character : value) {
            byte(static_cast<std::uint8_t>(character));
        }
    }
    [[nodiscard]] std::vector<std::byte> take() { return std::move(bytes_); }

  private:
    std::vector<std::byte> bytes_;
};

} // namespace

std::string_view describe(const LoadError error) noexcept {
    constexpr std::array<std::string_view, 4> names{
        "the model is truncated", "this is not a CRF model",
        "the model was trained for another version", "the model is corrupt"};
    return names.at(static_cast<std::size_t>(std::to_underlying(error)));
}

std::expected<Model, LoadError>
Model::from_bytes(const std::span<const std::byte> bytes) {
    using enum LoadError;
    Reader input{bytes};
    for (const auto expected : magic) {
        const auto actual = input.byte();
        if (!actual) {
            return std::unexpected{truncated};
        }
        if (*actual != expected) {
            return std::unexpected{bad_magic};
        }
    }
    const auto version = input.varint();
    const auto features = input.varint();
    if (!version || !features) {
        return std::unexpected{truncated};
    }
    if (*version != format_version || *features != detail::feature_version) {
        return std::unexpected{unsupported_version};
    }
    std::array<std::uint32_t, 6> header{};
    for (auto &field : header) {
        const auto value = input.varint();
        if (!value) {
            return std::unexpected{truncated};
        }
        field = *value;
    }
    const auto [bits, lexical, temperature, sources, words, weights] = header;
    // Bounds come before any allocation: each item takes at least one byte.
    if (bits != key_bits || lexical > 1U || temperature == 0U ||
        temperature > maximum_temperature || sources > input.left() ||
        words > input.left() || weights > input.left() / 2U) {
        return std::unexpected{corrupt};
    }
    ModelData data;
    data.lexical = lexical == 1U;
    data.temperature = static_cast<double>(temperature) / 100.0;
    for (std::uint32_t index = 0; index < sources; ++index) {
        auto source = input.text();
        if (!source) {
            return std::unexpected{truncated};
        }
        data.provenance.push_back(std::move(*source));
    }
    for (std::uint32_t index = 0; index < words; ++index) {
        auto word = input.text();
        if (!word) {
            return std::unexpected{truncated};
        }
        data.function_words.insert(std::move(*word));
    }
    std::uint64_t key{};
    for (std::uint32_t index = 0; index < weights; ++index) {
        const auto distance = input.varint();
        const auto weight = input.byte();
        if (!distance || !weight) {
            return std::unexpected{truncated};
        }
        key += *distance;
        if ((index != 0U && *distance == 0U) || key >= (1ULL << key_bits)) {
            return std::unexpected{corrupt};
        }
        data.weights.set(static_cast<std::uint32_t>(key),
                         static_cast<std::int8_t>(*weight));
    }
    if (input.left() != 0U) {
        return std::unexpected{corrupt};
    }
    return Model{std::move(data)};
}

std::vector<std::byte> Model::to_bytes() const {
    std::vector<std::string> words(data_.function_words.begin(),
                                   data_.function_words.end());
    std::ranges::sort(words);
    const auto [keys, weights] = data_.weights.pack();
    Writer output;
    std::ranges::for_each(magic, [&](const auto value) { output.byte(value); });
    output.varint(format_version);
    output.varint(detail::feature_version);
    output.varint(key_bits);
    output.varint(data_.lexical ? 1U : 0U);
    output.varint(
        static_cast<std::uint32_t>(std::lround(data_.temperature * 100.0)));
    output.size(data_.provenance.size());
    output.size(words.size());
    output.size(keys.size());
    for (const auto &source : data_.provenance) {
        output.text(source);
    }
    for (const auto &word : words) {
        output.text(word);
    }
    std::uint32_t previous{};
    for (std::size_t index = 0; index < keys.size(); ++index) {
        output.varint(keys[index] - previous);
        output.byte(static_cast<std::uint8_t>(weights[index]));
        previous = keys[index];
    }
    return output.take();
}

} // namespace parsers::crf
