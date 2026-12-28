#include "lattice_crf.hpp"

#include "words/semantics.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace parsers::crf {
namespace {

using Key = std::uint32_t;
using Keys = std::vector<Key>;
using Matrix = std::vector<std::vector<double>>;

constexpr std::uint32_t key_bits{22U};
constexpr double weight_step{0.05};
constexpr double weight_limit{127.0};
constexpr double impossible{-std::numeric_limits<double>::infinity()};
constexpr std::string_view model_schema{"words-lattice-crf"};
// Bump whenever a feature template changes: old weights become meaningless.
constexpr std::uint32_t feature_version{1U};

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

template <typename... Values>
[[nodiscard]] Key feature(const Feature name, const Values... values) noexcept {
    return static_cast<Key>(combine({code(name), code(values)...}) >>
                            (64U - key_bits));
}

// Facts shared by many templates, computed once per candidate.
struct View final {
    const Candidate *source{};
    std::uint64_t part{};
    std::uint64_t mood_tense{};
    std::uint64_t tag{};
    std::uint64_t lemma{};
    words::GrammaticalCase grammatical_case{};
    bool nominal{};
    bool noun_like{};
    bool finite{};
    Keys keys;
};

struct ViewToken final {
    std::uint64_t form{};
    bool function_word{};
    bool can_be_finite{};
    std::uint64_t parts{};          // bit set of parts of speech
    std::uint64_t governed_cases{}; // bit set of prepositional government
    std::vector<View> candidates;
};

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

[[nodiscard]] std::vector<ViewToken>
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

struct PairKeys final {
    std::array<Key, 6> keys{};
    std::size_t count{};

    void add(const Key key) noexcept { keys.at(count++) = key; }
    [[nodiscard]] std::span<const Key> values() const noexcept {
        return std::span<const Key>{keys}.first(count);
    }
};

[[nodiscard]] PairKeys pair_features(const View &left, const View &right) {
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

// The two halves of a verbal compound stand or fall together (H012).
[[nodiscard]] bool may_follow(const Candidate &left,
                              const Candidate &right) noexcept {
    const bool head = left.span_role == SpanRole::compound_head;
    const bool auxiliary = right.span_role == SpanRole::compound_auxiliary;
    return head == auxiliary &&
           (!head || left.compound_pair == right.compound_pair);
}

struct Scores final {
    Matrix nodes;
    std::vector<Matrix> edges; // edges[token][previous][current]
};

template <typename WeightOf>
[[nodiscard]] Scores score_lattice(const std::vector<ViewToken> &tokens,
                                   const WeightOf &weight_of) {
    const auto sum = [&](const std::span<const Key> keys) {
        return std::accumulate(keys.begin(), keys.end(), 0.0,
                               [&](const double total, const Key key) {
                                   return total + weight_of(key);
                               });
    };
    Scores scores;
    scores.nodes.resize(tokens.size());
    scores.edges.resize(tokens.size());
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        for (const auto &view : tokens[token].candidates) {
            const auto role = view.source->span_role;
            const bool dangling =
                (token == 0U && role == SpanRole::compound_auxiliary) ||
                (token + 1U == tokens.size() &&
                 role == SpanRole::compound_head);
            scores.nodes[token].push_back(dangling ? impossible
                                                   : sum(view.keys));
        }
        if (token == 0U) {
            continue;
        }
        for (const auto &left : tokens[token - 1U].candidates) {
            auto &row = scores.edges[token].emplace_back();
            row.reserve(tokens[token].candidates.size());
            for (const auto &right : tokens[token].candidates) {
                row.push_back(may_follow(*left.source, *right.source)
                                  ? sum(pair_features(left, right).values())
                                  : impossible);
            }
        }
    }
    return scores;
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

struct Expectations final {
    double log_partition{impossible};
    Matrix nodes;
    std::vector<Matrix> edges;
};

using Gold = std::vector<std::vector<bool>>;

// Forward-backward; `gold` restricts the paths to annotated candidates.
[[nodiscard]] Expectations expectations(const Scores &scores,
                                        const Gold *const gold,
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

[[nodiscard]] std::vector<std::size_t> best_path(const Scores &scores) {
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

// Frequent forms that are never nouns, plus any very frequent form.
[[nodiscard]] std::unordered_set<std::string>
select_function_words(const std::span<const Example> examples,
                      const std::size_t limit) {
    constexpr std::size_t minimum_count{8U};
    constexpr std::size_t always_count{250U};
    struct Entry final {
        std::size_t count{};
        bool closed{};
    };
    std::map<std::string, Entry> entries;
    for (const auto &example : examples) {
        for (const auto &token : example.sentence) {
            auto &entry = entries[token.form];
            ++entry.count;
            entry.closed = std::ranges::none_of(
                token.candidates, [](const Candidate &candidate) {
                    return candidate.part == words::PartOfSpeech::noun ||
                           candidate.part == words::PartOfSpeech::unknown;
                });
        }
    }
    std::vector<std::pair<std::size_t, std::string>> ranked;
    for (const auto &[form, entry] : entries) {
        if (entry.count >= minimum_count &&
            (entry.closed || entry.count > always_count)) {
            ranked.emplace_back(entry.count, form);
        }
    }
    std::ranges::sort(ranked, std::greater{});
    ranked.resize(std::min(ranked.size(), limit));
    std::unordered_set<std::string> result;
    for (auto &[count, form] : ranked) {
        result.insert(std::move(form));
    }
    return result;
}

void accumulate_gradient(const std::vector<ViewToken> &tokens,
                         const Expectations &observed,
                         const Expectations &expected,
                         std::unordered_map<Key, double> &gradient) {
    constexpr double negligible{1.0e-6};
    const auto add = [&](const std::span<const Key> keys, const double delta) {
        if (std::abs(delta) > negligible) {
            for (const auto key : keys) {
                gradient[key] += delta;
            }
        }
    };
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        const auto &current = tokens[token].candidates;
        for (std::size_t index = 0; index < current.size(); ++index) {
            add(current[index].keys,
                observed.nodes[token][index] - expected.nodes[token][index]);
        }
        if (token == 0U) {
            continue;
        }
        const auto &previous = tokens[token - 1U].candidates;
        for (std::size_t left = 0; left < previous.size(); ++left) {
            for (std::size_t right = 0; right < current.size(); ++right) {
                add(pair_features(previous[left], current[right]).values(),
                    observed.edges[token][left][right] -
                        expected.edges[token][left][right]);
            }
        }
    }
}

} // namespace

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
    auto result =
        candidate.lemma + " (" + std::string{parts.at(code(candidate.part))};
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

double Model::weight(const std::uint32_t key) const noexcept {
    const auto found = std::ranges::lower_bound(keys_, key);
    if (found == keys_.end() || *found != key) {
        return 0.0;
    }
    const auto index =
        static_cast<std::size_t>(std::ranges::distance(keys_.begin(), found));
    return weight_step * static_cast<double>(weights_[index]);
}

Posterior Model::infer(const Sentence &sentence) const {
    const auto tokens = make_views(sentence, function_words_, lexical_);
    const auto scores =
        score_lattice(tokens, [this](const Key key) { return weight(key); });
    auto computed = expectations(scores, nullptr, false);
    if (!sentence.empty() && !std::isfinite(computed.log_partition)) {
        throw std::invalid_argument{"CRF lattice has no coupled path"};
    }
    return {.marginals = std::move(computed.nodes), .best = best_path(scores)};
}

double Model::path_score(const Sentence &sentence,
                         const std::span<const std::size_t> path) const {
    const auto tokens = make_views(sentence, function_words_, lexical_);
    const auto scores =
        score_lattice(tokens, [this](const Key key) { return weight(key); });
    double total{};
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        total += scores.nodes[token].at(path[token]);
        if (token != 0U) {
            total += scores.edges[token].at(path[token - 1U]).at(path[token]);
        }
    }
    return total;
}

Model Model::train(const std::span<const Example> examples,
                   const TrainingOptions &options) {
    Model model;
    model.lexical_ = options.lexical;
    model.function_words_ =
        select_function_words(examples, options.function_words);
    // Dense during training only; the finished model keeps nonzero weights.
    std::vector<double> weights(1U << key_bits);
    std::vector<double> squares(1U << key_bits, 1.0e-6);
    std::vector<std::size_t> order(examples.size());
    std::iota(order.begin(), order.end(), 0U);
    std::mt19937 random{options.seed};
    std::unordered_map<Key, double> gradient;
    for (std::size_t epoch = 0; epoch < options.epochs; ++epoch) {
        // std::shuffle is implementation-defined; keep runs portable.
        for (std::size_t left = order.size(); left > 1U; --left) {
            std::swap(order[left - 1U], order[random() % left]);
        }
        for (const auto index : order) {
            const auto &example = examples[index];
            if (example.gold.size() != example.sentence.size()) {
                throw std::invalid_argument{"gold does not cover the sentence"};
            }
            if (std::ranges::all_of(example.gold, &std::vector<bool>::empty)) {
                continue;
            }
            const auto tokens = make_views(
                example.sentence, model.function_words_, options.lexical);
            const auto scores = score_lattice(
                tokens, [&](const Key key) { return weights[key]; });
            const auto observed = expectations(scores, &example.gold, true);
            if (!std::isfinite(observed.log_partition)) {
                continue; // the annotation breaks a compound pair
            }
            const auto expected = expectations(scores, nullptr, true);
            gradient.clear();
            accumulate_gradient(tokens, observed, expected, gradient);
            for (const auto &[key, raw] : gradient) {
                const auto step = raw - options.l2 * weights[key];
                squares[key] += step * step;
                weights[key] +=
                    options.learning_rate * step / std::sqrt(squares[key]);
            }
        }
    }
    for (std::size_t key = 0; key < weights.size(); ++key) {
        if (std::abs(weights[key]) < options.minimum_weight) {
            continue;
        }
        const auto quantized =
            std::clamp(std::round(weights[key] / weight_step), -weight_limit,
                       weight_limit);
        if (std::abs(quantized) >= 1.0) {
            model.keys_.push_back(static_cast<Key>(key));
            model.weights_.push_back(static_cast<std::int8_t>(quantized));
        }
    }
    return model;
}

void Model::save(const std::filesystem::path &path) const {
    std::vector<std::string> function_words(function_words_.begin(),
                                            function_words_.end());
    std::ranges::sort(function_words);
    const nlohmann::json document{
        {"schema", model_schema},
        {"schemaVersion", 1U},
        {"featureVersion", feature_version},
        {"lexical", lexical_},
        {"provenance", provenance_},
        {"functionWords", function_words},
        {"keys", keys_},
        {"weights", weights_},
    };
    std::ofstream output{path};
    output << document << '\n';
    if (!output) {
        throw std::runtime_error{"cannot write CRF model: " + path.string()};
    }
}

Model Model::load(const std::filesystem::path &path) {
    std::ifstream input{path};
    if (!input) {
        throw std::runtime_error{"cannot open CRF model: " + path.string()};
    }
    const auto document = nlohmann::json::parse(input);
    if (document.at("schema") != model_schema ||
        document.at("schemaVersion") != 1U ||
        document.at("featureVersion") != feature_version) {
        throw std::runtime_error{"incompatible CRF model: " + path.string()};
    }
    Model model;
    model.lexical_ = document.at("lexical").get<bool>();
    model.provenance_ =
        document.at("provenance").get<std::vector<std::string>>();
    for (const auto &word : document.at("functionWords")) {
        model.function_words_.insert(word.get<std::string>());
    }
    model.keys_ = document.at("keys").get<std::vector<std::uint32_t>>();
    model.weights_ = document.at("weights").get<std::vector<std::int8_t>>();
    if (model.keys_.size() != model.weights_.size() ||
        !std::ranges::is_sorted(model.keys_)) {
        throw std::runtime_error{"corrupt CRF model: " + path.string()};
    }
    return model;
}

} // namespace parsers::crf
