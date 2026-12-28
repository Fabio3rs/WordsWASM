#pragma once

#include "lattice_crf.hpp"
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
line_marginals(const crf::Model &model, const ReadingLattice &lattice);

// `results` is what analyze_line returned for `text`.
[[nodiscard]] std::vector<RankedWord>
rank_line(const words::Database &database, const crf::Model &model,
          std::string_view text, std::span<const words::QueryResult> results);

} // namespace parsers
