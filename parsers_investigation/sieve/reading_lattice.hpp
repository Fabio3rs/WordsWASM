#pragma once

#include "lattice_crf.hpp"
#include "morphology_features.hpp"

#include "words/engine.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The WORDS analyses of a line, one list of distinct readings per word.
namespace parsers {

struct Token final {
    std::string surface;
    std::string lookup;
    std::size_t byte_begin{};
    std::size_t byte_end{};
    words::TextBoundary boundary_after{};
};

struct Candidate final {
    std::size_t source_index{};
    std::string lemma;
    words::PartOfSpeech part{words::PartOfSpeech::unknown};
    words::Morphology morphology;
    words::VerbKind verb_kind{words::VerbKind::unknown};
    words::LexicalFrequency lexical_frequency{words::LexicalFrequency::unknown};
    words::RuleFrequency rule_frequency{words::RuleFrequency::unknown};
    bool has_rule{};
    bool enclitic_que{};
    std::string derivation{"regular"};
    words::MorphologicalAssessmentIR assessment;
    enum class SpanRole : std::uint8_t {
        single,
        compound_head,
        compound_auxiliary
    };
    SpanRole span_role{SpanRole::single};
    std::optional<std::size_t> span_partner;
    std::optional<std::size_t> compound_pair;
    std::optional<double> probability;
    // Where the reading came from, after equivalent ones were merged: indices
    // into the word's analyses followed by its artificial analyses, or, for
    // either half of a compound, into compound_analyses.
    std::vector<std::size_t> origins;
};

struct ReadingLattice {
    std::vector<Token> tokens;
    std::vector<std::vector<Candidate>> candidates;
};

[[nodiscard]] std::vector<Token> tokenize(std::string_view text);

// Dictionary evidence alone, without context: S001, S002 and S012.
constexpr double unique_form_weight{5.5};
constexpr double finite_verb_weight{2.0};
[[nodiscard]] double
frequency_weight(words::LexicalFrequency frequency) noexcept;
[[nodiscard]] double frequency_weight(words::RuleFrequency frequency) noexcept;
[[nodiscard]] double prior_score(const Candidate &candidate) noexcept;

// Distinct lexemes or rules often yield the same analysis for the parser
// ("quae", "loco"). Repeating them multiplies the search space without adding
// a choice, so keep the best-scored provenance of each.
void merge_equivalent_candidates(std::vector<Candidate> &candidates);

// `results` is what analyze_line returned for the text of `tokens`; the text is
// not analyzed again. `replaced` overrides the analyses of single words, which
// then take no part in compounds.
[[nodiscard]] ReadingLattice
make_readings(const words::Database &database, std::vector<Token> tokens,
              std::span<const words::QueryResult> results,
              const std::map<std::size_t, words::QueryResult> &replaced = {});

// Gives each word without readings a wildcard.
void fill_unknown_tokens(ReadingLattice &lattice);

// "Cn. Pompeius": the period belongs to an abbreviated praenomen.
[[nodiscard]] bool is_abbreviation(const Token &token);

namespace crf {

// Every token of `lattice` needs a reading.
[[nodiscard]] Sentence make_sentence(const ReadingLattice &lattice);
[[nodiscard]] Sentence make_sentence(const words::Engine &engine,
                                     std::string_view text,
                                     words::AnalysisOptions options = {});

} // namespace crf
} // namespace parsers
