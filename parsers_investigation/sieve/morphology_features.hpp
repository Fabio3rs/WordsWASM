#pragma once

#include "words/model.hpp"

#include <cstdint>
#include <utility>

namespace parsers {

enum class MorphologyFeatureKind : std::uint16_t {
    grammatical_case = 1U << 0U,
    governs_case = 1U << 1U,
    number = 1U << 2U,
    gender = 1U << 3U,
    degree = 1U << 4U,
    tense = 1U << 5U,
    voice = 1U << 6U,
    mood = 1U << 7U,
    person = 1U << 8U,
};

// A cleared applicability bit means that an attribute does not apply. A set
// bit whose one-byte enum is `unknown` remains distinguishable from that case.
// This compact typed projection is intentionally estimator-neutral.
struct MorphologyFeatures final {
    words::GrammaticalCase grammatical_case{words::GrammaticalCase::unknown};
    words::GrammaticalCase governs_case{words::GrammaticalCase::unknown};
    words::GrammaticalNumber number{words::GrammaticalNumber::unknown};
    words::Gender gender{words::Gender::unknown};
    words::Degree degree{words::Degree::unknown};
    words::Tense tense{words::Tense::unknown};
    words::Voice voice{words::Voice::unknown};
    words::Mood mood{words::Mood::unknown};
    words::Person person{words::Person::unknown};
    std::uint16_t applicable{};

    [[nodiscard]] constexpr bool
    applies(const MorphologyFeatureKind feature) const noexcept {
        return (applicable & std::to_underlying(feature)) != 0U;
    }

    constexpr void
    set_applicable(const MorphologyFeatureKind feature) noexcept {
        applicable |= std::to_underlying(feature);
    }

    bool operator==(const MorphologyFeatures &) const = default;
};

static_assert(sizeof(MorphologyFeatures) <= 16U);

[[nodiscard]] MorphologyFeatures
morphology_features(const words::Morphology &morphology) noexcept;

// The part of speech of this form: a participle of a verb is a participle.
[[nodiscard]] words::PartOfSpeech
surface_part(const words::Morphology &morphology,
             words::PartOfSpeech lexical_part) noexcept;

[[nodiscard]] bool is_finite(const words::Morphology &morphology) noexcept;

} // namespace parsers
