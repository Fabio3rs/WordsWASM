#include "lattice_crf.hpp"

#include "crf_lattice.hpp"

#include "words/semantics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace parsers::crf {

using hashing::code;

std::string normalize(const std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte >= 0x80U) {
            result.push_back(character);
            continue;
        }
        const char lower = character >= 'A' && character <= 'Z'
                               ? static_cast<char>(character - 'A' + 'a')
                               : character;
        if (lower >= 'a' && lower <= 'z') {
            result.push_back(lower == 'v' ? 'u' : lower == 'j' ? 'i' : lower);
        }
    }
    return result;
}

Break classify(const words::BoundaryFlag flags) noexcept {
    using enum words::BoundaryFlag;
    if (words::has_any_flag(flags, period | colon | semicolon | question |
                                       exclamation)) {
        return Break::strong;
    }
    return words::has_any_flag(flags, comma | dash | bracket) ? Break::weak
                                                              : Break::none;
}

bool is_punctuated(const Sentence &sentence) noexcept {
    return !sentence.empty() &&
           std::ranges::any_of(sentence.begin(), std::prev(sentence.end()),
                               [](const Token &token) {
                                   return token.break_after != Break::none;
                               });
}

bool is_finite(const Candidate &candidate) noexcept {
    using enum words::Mood;
    const auto mood = candidate.features.mood;
    return candidate.part == words::PartOfSpeech::verb && mood != unknown &&
           mood != infinitive && mood != participle;
}

std::string describe(const Candidate &candidate) {
    constexpr std::array<std::string_view, 16> parts{
        "unknown",      "noun",    "pronoun",     "pack",
        "adjective",    "numeral", "adverb",      "verb",
        "participle",   "supine",  "preposition", "conjunction",
        "interjection", "tackon",  "prefix",      "suffix",
    };
    const auto &value = candidate.features;
    auto result = candidate.lemma + " (" +
                  std::string{parts.at(static_cast<std::size_t>(
                      std::to_underlying(candidate.part)))};
    const auto append = [&](const std::string_view name) {
        if (!name.empty()) {
            result += ' ';
            result += name;
        }
    };
    append(words::case_name(value.grammatical_case));
    if (value.governs_case != words::GrammaticalCase::unknown) {
        append("+");
        result += words::case_name(value.governs_case);
    }
    append(words::number_name(value.number));
    append(words::gender_name(value.gender));
    append(value.degree == words::Degree::positive
               ? std::string_view{}
               : words::degree_name(value.degree));
    append(words::tense_name(value.tense));
    append(words::voice_name(value.voice));
    append(words::mood_name(value.mood));
    if (value.person != words::Person::unknown) {
        append(std::to_string(code(value.person)));
    }
    if (candidate.span_role != SpanRole::single) {
        append(candidate.span_role == SpanRole::compound_head
                   ? "compound-head"
                   : "compound-auxiliary");
    }
    return result + ')';
}

Model::Model(ModelData data) : data_{std::move(data)} {}

void Model::set_temperature(const double temperature) {
    const auto rounded = std::round(temperature * 100.0) / 100.0;
    if (!(rounded > 0.0) || rounded > 100.0) {
        throw std::invalid_argument{"temperature must be in (0, 100]"};
    }
    data_.temperature = rounded;
}

Posterior Model::infer(const Sentence &sentence,
                       const Evidence *const evidence) const {
    const auto scale =
        (evidence == nullptr ? 1.0 : evidence->own_weight) / data_.temperature;
    const auto tokens =
        detail::make_views(sentence, data_.function_words, data_.lexical);
    auto scores = detail::score_lattice(tokens, [&](const detail::Key key) {
        return data_.weights[key] * scale;
    });
    if (evidence != nullptr) {
        for (std::size_t token = 0; token < tokens.size(); ++token) {
            auto &nodes = scores.nodes[token];
            const auto &extra = evidence->scores.at(token);
            for (std::size_t index = 0; index < nodes.size(); ++index) {
                nodes[index] += extra.at(index);
            }
        }
    }
    auto computed = detail::expectations(scores, nullptr, false);
    if (!sentence.empty() && !std::isfinite(computed.log_partition)) {
        throw std::invalid_argument{"CRF lattice has no coupled path"};
    }
    return {.marginals = std::move(computed.nodes),
            .best = detail::best_path(scores)};
}

double Model::path_score(const Sentence &sentence,
                         const std::span<const std::size_t> path) const {
    const auto tokens =
        detail::make_views(sentence, data_.function_words, data_.lexical);
    const auto scores =
        detail::score_lattice(tokens, [this](const detail::Key key) {
            return data_.weights[key] / data_.temperature;
        });
    double total{};
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        total += scores.nodes[token].at(path[token]);
        if (token != 0U) {
            total += scores.edges[token].at(path[token - 1U]).at(path[token]);
        }
    }
    return total;
}

} // namespace parsers::crf
