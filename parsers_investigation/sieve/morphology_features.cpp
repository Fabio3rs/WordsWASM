#include "morphology_features.hpp"

#include <type_traits>
#include <variant>

namespace parsers {

MorphologyFeatures
morphology_features(const words::Morphology &morphology) noexcept {
    return std::visit(
        []<typename T>(const T &value) {
            using Morphology = std::remove_cvref_t<T>;
            MorphologyFeatures result;
            if constexpr (std::is_same_v<Morphology, words::NounMorphology> ||
                          std::is_same_v<Morphology,
                                         words::PronounMorphology> ||
                          std::is_same_v<Morphology,
                                         words::NumeralMorphology>) {
                result.grammatical_case = value.grammatical_case;
                result.number = value.number;
                result.gender = value.gender;
                result.set_applicable(MorphologyFeatureKind::grammatical_case);
                result.set_applicable(MorphologyFeatureKind::number);
                result.set_applicable(MorphologyFeatureKind::gender);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::AdjectiveMorphology>) {
                result.grammatical_case = value.grammatical_case;
                result.number = value.number;
                result.gender = value.gender;
                result.degree = value.degree;
                result.set_applicable(MorphologyFeatureKind::grammatical_case);
                result.set_applicable(MorphologyFeatureKind::number);
                result.set_applicable(MorphologyFeatureKind::gender);
                result.set_applicable(MorphologyFeatureKind::degree);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::VerbMorphology>) {
                result.number = value.number;
                result.tense = value.tense;
                result.voice = value.voice;
                result.mood = value.mood;
                result.person = value.person;
                result.set_applicable(MorphologyFeatureKind::number);
                result.set_applicable(MorphologyFeatureKind::tense);
                result.set_applicable(MorphologyFeatureKind::voice);
                result.set_applicable(MorphologyFeatureKind::mood);
                result.set_applicable(MorphologyFeatureKind::person);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::ParticipleMorphology>) {
                result.grammatical_case = value.grammatical_case;
                result.number = value.number;
                result.gender = value.gender;
                result.tense = value.tense;
                result.voice = value.voice;
                result.set_applicable(MorphologyFeatureKind::grammatical_case);
                result.set_applicable(MorphologyFeatureKind::number);
                result.set_applicable(MorphologyFeatureKind::gender);
                result.set_applicable(MorphologyFeatureKind::tense);
                result.set_applicable(MorphologyFeatureKind::voice);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::SupineMorphology>) {
                result.grammatical_case = value.grammatical_case;
                result.number = value.number;
                result.gender = value.gender;
                result.set_applicable(MorphologyFeatureKind::grammatical_case);
                result.set_applicable(MorphologyFeatureKind::number);
                result.set_applicable(MorphologyFeatureKind::gender);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::PrepositionMorphology>) {
                result.governs_case = value.governs;
                result.set_applicable(MorphologyFeatureKind::governs_case);
            } else if constexpr (std::is_same_v<Morphology,
                                                words::AdverbMorphology>) {
                result.degree = value.degree;
                result.set_applicable(MorphologyFeatureKind::degree);
            }
            return result;
        },
        morphology);
}

words::PartOfSpeech
surface_part(const words::Morphology &morphology,
             const words::PartOfSpeech lexical_part) noexcept {
    return std::visit(
        [lexical_part]<typename T>(const T &) {
            using Morphology = std::remove_cvref_t<T>;
            if constexpr (std::is_same_v<Morphology, words::NounMorphology>) {
                return words::PartOfSpeech::noun;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::PronounMorphology>) {
                return lexical_part == words::PartOfSpeech::pack
                           ? lexical_part
                           : words::PartOfSpeech::pronoun;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::AdjectiveMorphology>) {
                return words::PartOfSpeech::adjective;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::NumeralMorphology>) {
                return words::PartOfSpeech::numeral;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::AdverbMorphology>) {
                return words::PartOfSpeech::adverb;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::VerbMorphology>) {
                return words::PartOfSpeech::verb;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::ParticipleMorphology>) {
                return words::PartOfSpeech::participle;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::SupineMorphology>) {
                return words::PartOfSpeech::supine;
            } else if constexpr (std::is_same_v<Morphology,
                                                words::PrepositionMorphology>) {
                return words::PartOfSpeech::preposition;
            } else {
                return lexical_part;
            }
        },
        morphology);
}

bool is_finite(const words::Morphology &morphology) noexcept {
    const auto *verb = std::get_if<words::VerbMorphology>(&morphology);
    return verb != nullptr && verb->mood != words::Mood::unknown &&
           verb->mood != words::Mood::infinitive &&
           verb->mood != words::Mood::participle;
}

} // namespace parsers
