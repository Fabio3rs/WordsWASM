#pragma once

#include "lattice_crf.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

// Features and exact recursions of the CRF, shared by inference and training.
namespace parsers::crf::detail {

using Key = std::uint32_t;
using Keys = std::vector<Key>;
using Matrix = std::vector<std::vector<double>>;

constexpr double impossible{-std::numeric_limits<double>::infinity()};
// Bump whenever a feature template changes: old weights become meaningless.
constexpr std::uint32_t feature_version{3U};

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
    bool coordinator{};
    std::uint64_t parts{};          // bit set of parts of speech
    std::uint64_t governed_cases{}; // bit set of prepositional government
    // What the finite readings allow; `only_finite` when there are no others.
    bool can_be_finite{};
    bool only_finite{true};
    bool can_be_active{};
    bool can_be_passive{};
    bool third_person{};
    std::uint64_t verb_kinds{}; // bit set
    // The cases of the nominal readings, as a bit set.
    std::uint64_t cases{};
    bool only_nominal{true};
    std::vector<View> candidates;
};

[[nodiscard]] std::vector<ViewToken>
make_views(const Sentence &sentence,
           const std::unordered_set<std::string> &function_words,
           const bool lexical);

struct PairKeys final {
    std::array<Key, 6> keys{};
    std::size_t count{};

    void add(const Key key) noexcept { keys.at(count++) = key; }
    [[nodiscard]] std::span<const Key> values() const noexcept {
        return std::span<const Key>{keys}.first(count);
    }
};

[[nodiscard]] PairKeys pair_features(const View &left, const View &right);

// The two halves of a verbal compound stand or fall together (H012).
[[nodiscard]] bool may_follow(const Candidate &left,
                              const Candidate &right) noexcept;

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

struct Expectations final {
    double log_partition{impossible};
    Matrix nodes;
    std::vector<Matrix> edges;
};

using Gold = std::vector<std::vector<bool>>;

// Forward-backward; `gold` restricts the paths to annotated candidates.
[[nodiscard]] Expectations expectations(const Scores &scores, const Gold *gold,
                                        bool with_edges);

[[nodiscard]] std::vector<std::size_t> best_path(const Scores &scores);

} // namespace parsers::crf::detail
