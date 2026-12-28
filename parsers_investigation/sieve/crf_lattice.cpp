#include "crf_lattice.hpp"

#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <utility>

namespace parsers::crf::detail {
namespace {

using hashing::code;
using hashing::combine;
using hashing::text_hash;

enum class Feature : std::uint8_t {
    lexical_frequency,
    rule_frequency,
    derivation,
    trim,
    span_role,
    finite,
    part,
    part_case,
    part_number,
    part_case_number,
    part_case_gender,
    part_mood_tense,
    part_mood_person_number,
    part_voice_tense,
    part_verb_kind,
    tag,
    part_degree,
    part_frequency,
    part_enclitic,
    boundary,
    neighbour_agrees,
    neighbour_agreement_kind,
    neighbour_parts,
    preposition_licenses,
    preposition_cases,
    other_finite_tokens,
    nominative_has_verb,
    verb_has_nominative,
    word_part_case,
    word_mood_tense,
    word_tag,
    word_before_verb,
    own_word_tag,
    own_word_lemma,
    lemma_part,
    lemma_case,
    lemma_mood_tense,
    form_analysis,
    pair_parts,
    pair_case_mood,
    pair_agreement,
    pair_government,
    pair_tags,
    pair_case_person,
};

template <typename... Values>
[[nodiscard]] Key feature(const Feature name, const Values... values) noexcept {
    return static_cast<Key>(combine({code(name), code(values)...}) >>
                            (64U - key_bits));
}

[[nodiscard]] bool agrees(const View &left, const View &right) noexcept {
    if (!left.nominal || !right.nominal ||
        left.grammatical_case != right.grammatical_case) {
        return false;
    }
    const auto &a = left.source->features;
    const auto &b = right.source->features;
    const auto unknown_number = words::GrammaticalNumber::unknown;
    return a.number == b.number || a.number == unknown_number ||
           b.number == unknown_number;
}

[[nodiscard]] bool gender_agrees(const words::Gender left,
                                 const words::Gender right) noexcept {
    using enum words::Gender;
    return left == unknown || right == unknown || left == right ||
           (left == common && right != neuter) ||
           (right == common && left != neuter);
}

[[nodiscard]] View make_view(const Candidate &candidate) {
    using enum words::PartOfSpeech;
    const auto &value = candidate.features;
    View view;
    view.source = &candidate;
    view.part = code(candidate.part);
    view.mood_tense = combine({view.part, code(value.mood), code(value.tense)});
    view.tag = combine({view.part, code(value.grammatical_case),
                        code(value.governs_case), code(value.number),
                        code(value.gender), code(value.degree),
                        code(value.tense), code(value.voice), code(value.mood),
                        code(value.person), code(candidate.span_role)});
    view.lemma = text_hash(candidate.lemma);
    view.grammatical_case = value.grammatical_case;
    view.nominal = value.grammatical_case != words::GrammaticalCase::unknown;
    view.noun_like = candidate.part == noun || candidate.part == pronoun ||
                     candidate.part == pack || candidate.part == numeral;
    view.finite = is_finite(candidate);
    return view;
}

void add_own_features(View &view, const bool lexical) {
    using enum Feature;
    const auto &source = *view.source;
    const auto &value = source.features;
    auto &keys = view.keys;
    keys.insert(keys.end(),
                {feature(lexical_frequency, source.lexical_frequency),
                 feature(rule_frequency, source.rule_frequency),
                 feature(derivation, text_hash(source.derivation)),
                 feature(trim, source.trim_compatible),
                 feature(span_role, source.span_role),
                 feature(finite, view.finite), feature(part, view.part),
                 feature(part_case, view.part, value.grammatical_case),
                 feature(part_number, view.part, value.number),
                 feature(part_case_number, view.part, value.grammatical_case,
                         value.number),
                 feature(part_case_gender, view.part, value.grammatical_case,
                         value.gender),
                 feature(part_mood_tense, view.mood_tense),
                 feature(part_mood_person_number, view.part, value.mood,
                         value.person, value.number),
                 feature(part_voice_tense, view.part, value.voice, value.tense),
                 feature(part_verb_kind, view.part, source.verb_kind),
                 feature(tag, view.tag),
                 feature(part_degree, view.part, value.degree),
                 feature(part_frequency, view.part, source.lexical_frequency),
                 feature(part_enclitic, view.part, source.enclitic_que)});
    if (lexical) {
        keys.insert(
            keys.end(),
            {feature(lemma_part, view.lemma, view.part),
             feature(lemma_case, view.lemma, view.part, value.grammatical_case),
             feature(lemma_mood_tense, view.lemma, view.mood_tense)});
    }
}

// Agreement and government evidence offered by the neighbours' candidates,
// whichever of them is eventually chosen.
void add_context_features(const std::vector<ViewToken> &tokens,
                          const std::size_t position, View &view) {
    using enum Feature;
    const auto &value = view.source->features;
    for (std::size_t distance = 1U; distance <= 3U; ++distance) {
        for (const bool after : {false, true}) {
            const bool outside = after ? position + distance >= tokens.size()
                                       : position < distance;
            if (outside) {
                if (distance == 1U) {
                    view.keys.push_back(feature(boundary, after,
                                                view.mood_tense,
                                                value.grammatical_case));
                }
                continue;
            }
            const auto &other =
                tokens[after ? position + distance : position - distance];
            if (view.nominal) {
                bool with_noun{};
                bool with_modifier{};
                for (const auto &candidate : other.candidates) {
                    if (agrees(view, candidate) &&
                        gender_agrees(value.gender,
                                      candidate.source->features.gender)) {
                        (candidate.noun_like ? with_noun : with_modifier) =
                            true;
                    }
                }
                view.keys.push_back(feature(neighbour_agrees, after, distance,
                                            view.part,
                                            with_noun || with_modifier));
                view.keys.push_back(feature(neighbour_agreement_kind, after,
                                            distance, view.part, with_noun,
                                            with_modifier));
            }
            if (distance == 1U) {
                view.keys.push_back(feature(neighbour_parts, after, other.parts,
                                            view.part, value.grammatical_case,
                                            value.mood));
            }
        }
    }
    for (std::size_t distance = 1U; distance <= std::min(position, 4UZ);
         ++distance) {
        const auto cases = tokens[position - distance].governed_cases;
        if (cases == 0U) {
            continue;
        }
        const auto licensed =
            !view.nominal ? 2U : (cases >> code(value.grammatical_case)) & 1U;
        view.keys.push_back(
            feature(preposition_licenses, distance, view.part, licensed));
        view.keys.push_back(feature(preposition_cases, distance, cases,
                                    view.part, value.grammatical_case));
        break;
    }
}

void add_clause_features(const std::vector<ViewToken> &tokens,
                         const std::size_t position, View &view) {
    using enum Feature;
    const auto &value = view.source->features;
    const auto others =
        std::ranges::count_if(tokens, &ViewToken::can_be_finite) -
        (tokens[position].can_be_finite ? 1 : 0);
    view.keys.push_back(feature(other_finite_tokens,
                                std::min<std::ptrdiff_t>(others, 2),
                                view.finite, value.mood));
    const auto sentence_has = [&](const auto &predicate) {
        return std::ranges::any_of(tokens, [&](const ViewToken &token) {
            return std::ranges::any_of(token.candidates, predicate);
        });
    };
    if (view.noun_like &&
        view.grammatical_case == words::GrammaticalCase::nominative) {
        view.keys.push_back(feature(
            nominative_has_verb, view.part, sentence_has([&](const View &o) {
                return o.finite &&
                       o.source->features.person == words::Person::third &&
                       o.source->features.number == value.number;
            })));
    }
    if (view.finite && value.person == words::Person::third) {
        view.keys.push_back(feature(
            verb_has_nominative, value.number, sentence_has([&](const View &o) {
                return o.noun_like &&
                       o.grammatical_case ==
                           words::GrammaticalCase::nominative &&
                       o.source->features.number == value.number;
            })));
    }
}

void add_word_features(const std::vector<ViewToken> &tokens,
                       const std::size_t position, const bool lexical,
                       View &view) {
    using enum Feature;
    const auto &value = view.source->features;
    for (std::size_t distance = 1U; distance <= 2U; ++distance) {
        for (const bool after : {false, true}) {
            if (after ? position + distance >= tokens.size()
                      : position < distance) {
                continue;
            }
            const auto &other =
                tokens[after ? position + distance : position - distance];
            if (!other.function_word) {
                continue;
            }
            view.keys.push_back(feature(word_part_case, after, distance,
                                        other.form, view.part,
                                        value.grammatical_case));
            view.keys.push_back(feature(word_mood_tense, after, distance,
                                        other.form, view.mood_tense));
            if (distance == 1U) {
                view.keys.push_back(
                    feature(word_tag, after, other.form, view.tag));
            }
        }
    }
    if (view.source->part == words::PartOfSpeech::verb) {
        for (std::size_t distance = 1U; distance <= std::min(position, 8UZ);
             ++distance) {
            const auto &other = tokens[position - distance];
            if (other.function_word) {
                view.keys.push_back(feature(word_before_verb, other.form,
                                            value.mood, view.finite));
            }
        }
    }
    const auto &own = tokens[position];
    if (own.function_word) {
        view.keys.push_back(feature(own_word_tag, own.form, view.tag));
        view.keys.push_back(
            feature(own_word_lemma, own.form, view.part, view.lemma));
    }
    if (lexical) {
        view.keys.push_back(
            feature(form_analysis, own.form, view.lemma, view.tag));
    }
}

// Running log(sum(exp)) without materializing the terms.
class LogSum final {
  public:
    void add(const double value) noexcept {
        if (!std::isfinite(value)) {
            return;
        }
        if (!std::isfinite(total_)) {
            total_ = value;
            return;
        }
        const auto high = std::max(total_, value);
        total_ = high + std::log1p(std::exp(std::min(total_, value) - high));
    }
    [[nodiscard]] double value() const noexcept { return total_; }

  private:
    double total_{impossible};
};

} // namespace

std::vector<ViewToken>
make_views(const Sentence &sentence,
           const std::unordered_set<std::string> &function_words,
           const bool lexical) {
    std::vector<ViewToken> tokens;
    tokens.reserve(sentence.size());
    for (const auto &token : sentence) {
        if (token.candidates.empty()) {
            throw std::invalid_argument{"CRF token without candidates: " +
                                        token.form};
        }
        ViewToken view;
        view.form = text_hash(token.form);
        view.function_word = function_words.contains(token.form);
        view.candidates.reserve(token.candidates.size());
        for (const auto &candidate : token.candidates) {
            view.candidates.push_back(make_view(candidate));
            view.can_be_finite =
                view.can_be_finite || view.candidates.back().finite;
            view.parts |= 1ULL << code(candidate.part);
            if (candidate.part == words::PartOfSpeech::preposition) {
                view.governed_cases |= 1ULL
                                       << code(candidate.features.governs_case);
            }
        }
        tokens.push_back(std::move(view));
    }
    for (std::size_t position = 0; position < tokens.size(); ++position) {
        for (auto &view : tokens[position].candidates) {
            view.keys.reserve(64U);
            add_own_features(view, lexical);
            add_context_features(tokens, position, view);
            add_clause_features(tokens, position, view);
            add_word_features(tokens, position, lexical, view);
        }
    }
    return tokens;
}

PairKeys pair_features(const View &left, const View &right) {
    using enum Feature;
    const auto &a = left.source->features;
    const auto &b = right.source->features;
    PairKeys result;
    result.add(feature(pair_parts, left.part, right.part));
    result.add(feature(pair_case_mood, left.part, right.part,
                       a.grammatical_case, b.grammatical_case, a.mood, b.mood));
    if (left.nominal && right.nominal) {
        result.add(feature(pair_agreement, left.part, right.part,
                           a.grammatical_case == b.grammatical_case,
                           a.number == b.number,
                           gender_agrees(a.gender, b.gender)));
    }
    if (left.source->part == words::PartOfSpeech::preposition) {
        result.add(feature(
            pair_government, right.part,
            right.nominal ? (a.governs_case == b.grammatical_case ? 1U : 0U)
                          : 2U));
    }
    result.add(feature(pair_tags, left.tag, right.tag));
    result.add(feature(pair_case_person, left.part, right.part,
                       a.grammatical_case, b.mood, b.person,
                       a.number == b.number));
    return result;
}

bool may_follow(const Candidate &left, const Candidate &right) noexcept {
    const bool head = left.span_role == SpanRole::compound_head;
    const bool auxiliary = right.span_role == SpanRole::compound_auxiliary;
    return head == auxiliary &&
           (!head || left.compound_pair == right.compound_pair);
}

Expectations expectations(const Scores &scores, const Gold *const gold,
                          const bool with_edges) {
    const auto length = scores.nodes.size();
    const auto allowed = [&](const std::size_t token,
                             const std::size_t candidate) {
        return gold == nullptr || (*gold)[token].empty() ||
               (*gold)[token][candidate];
    };
    Expectations result;
    Matrix forward(length);
    Matrix backward(length);
    for (std::size_t token = 0; token < length; ++token) {
        for (std::size_t current = 0; current < scores.nodes[token].size();
             ++current) {
            LogSum sum;
            if (token == 0U) {
                sum.add(0.0);
            } else {
                for (std::size_t previous = 0;
                     previous < forward[token - 1U].size(); ++previous) {
                    sum.add(forward[token - 1U][previous] +
                            scores.edges[token][previous][current]);
                }
            }
            forward[token].push_back(allowed(token, current)
                                         ? sum.value() +
                                               scores.nodes[token][current]
                                         : impossible);
        }
    }
    LogSum partition;
    if (length != 0U) {
        std::ranges::for_each(
            forward.back(), [&](const double value) { partition.add(value); });
    }
    result.log_partition = partition.value();
    for (std::size_t token = length; token-- > 0U;) {
        backward[token].resize(scores.nodes[token].size());
        if (token + 1U == length) {
            continue; // log(1)
        }
        for (std::size_t current = 0; current < backward[token].size();
             ++current) {
            LogSum sum;
            for (std::size_t next = 0; next < scores.nodes[token + 1U].size();
                 ++next) {
                if (allowed(token + 1U, next)) {
                    sum.add(scores.edges[token + 1U][current][next] +
                            scores.nodes[token + 1U][next] +
                            backward[token + 1U][next]);
                }
            }
            backward[token][current] = sum.value();
        }
    }
    result.nodes.resize(length);
    result.edges.resize(length);
    for (std::size_t token = 0; token < length; ++token) {
        for (std::size_t current = 0; current < forward[token].size();
             ++current) {
            // Rounding can push a certain reading just above one.
            result.nodes[token].push_back(
                std::min(1.0, std::exp(forward[token][current] +
                                       backward[token][current] -
                                       result.log_partition)));
        }
        if (!with_edges || token == 0U) {
            continue;
        }
        for (std::size_t previous = 0; previous < forward[token - 1U].size();
             ++previous) {
            auto &row = result.edges[token].emplace_back();
            for (std::size_t current = 0; current < forward[token].size();
                 ++current) {
                row.push_back(
                    allowed(token, current)
                        ? std::exp(forward[token - 1U][previous] +
                                   scores.edges[token][previous][current] +
                                   scores.nodes[token][current] +
                                   backward[token][current] -
                                   result.log_partition)
                        : 0.0);
            }
        }
    }
    return result;
}

std::vector<std::size_t> best_path(const Scores &scores) {
    const auto length = scores.nodes.size();
    Matrix best(length);
    std::vector<std::vector<std::size_t>> origin(length);
    for (std::size_t token = 0; token < length; ++token) {
        for (std::size_t current = 0; current < scores.nodes[token].size();
             ++current) {
            double value{token == 0U ? 0.0 : impossible};
            std::size_t from{};
            if (token != 0U) {
                for (std::size_t previous = 0;
                     previous < best[token - 1U].size(); ++previous) {
                    const auto candidate =
                        best[token - 1U][previous] +
                        scores.edges[token][previous][current];
                    if (candidate > value) {
                        value = candidate;
                        from = previous;
                    }
                }
            }
            best[token].push_back(value + scores.nodes[token][current]);
            origin[token].push_back(from);
        }
    }
    std::vector<std::size_t> path(length);
    for (std::size_t token = length; token-- > 0U;) {
        path[token] = token + 1U == length
                          ? static_cast<std::size_t>(std::ranges::distance(
                                best[token].begin(),
                                std::ranges::max_element(best[token])))
                          : origin[token + 1U][path[token + 1U]];
    }
    return path;
}

} // namespace parsers::crf::detail
