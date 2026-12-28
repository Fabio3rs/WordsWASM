#pragma once

#include "lattice_crf.hpp"
#include "neural_ranker.hpp"
#include "reading_lattice.hpp"

#include "words/engine.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Orders the readings of a line by their probability in context. Nothing is
// removed: what to do with unlikely readings is the caller's decision.
namespace parsers {

// The CRF alone, or together with a network trained on the same readings.
struct Rankers final {
    const crf::Model &morphology;
    const neural::Network *network{};

    [[nodiscard]] crf::Posterior infer(const crf::Sentence &sentence) const;
};

struct RankedReading final {
    double probability{};
    bool compound{};
    // Into the word's analyses followed by its artificial analyses; for a
    // compound, into the result's compound_analyses.
    std::vector<std::size_t> origins;
};

struct RankedWord final {
    std::size_t result{};                // into the results of analyze_line
    std::optional<std::size_t> token;    // into its independent_tokens
    std::vector<RankedReading> readings; // best first; empty when unknown
};

// One past the last token of each sentence.
[[nodiscard]] std::vector<std::size_t>
sentence_ends(const ReadingLattice &lattice);

// Probability of every reading, sentence by sentence. Every token needs one.
[[nodiscard]] std::vector<std::vector<double>>
line_marginals(const Rankers &models, const ReadingLattice &lattice);

// `results` is what analyze_line returned for `text`. Empty for a text without
// words.
[[nodiscard]] std::vector<RankedWord>
rank_line(const words::Database &database, const Rankers &models,
          std::string_view text, std::span<const words::QueryResult> results);

} // namespace parsers
