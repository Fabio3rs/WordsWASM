#pragma once

#include "arc_model.hpp"
#include "sieve/lattice_crf.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Universal Dependencies (CoNLL-U) as gold for the WORDS lattice. The two
// annotation schemes differ, so a token may accept several candidates and a
// token whose reading WORDS lacks accepts none.
namespace parsers::treebank {

enum class VerbForm : std::uint8_t {
    none,
    finite,
    infinitive,
    participle,
    gerundive,
    gerund,
    supine,
    other
};

struct GoldToken final {
    std::string form;
    std::string punctuation; // marks right after the word
    std::string lemma;
    std::string upos;
    VerbForm verb_form{VerbForm::none};
    // Empty means "not annotated"; several values mean "any of these".
    std::vector<words::GrammaticalCase> cases;
    std::vector<words::GrammaticalCase> governed_cases;
    std::vector<words::Gender> genders;
    std::vector<words::Tense> tenses;
    std::optional<words::GrammaticalNumber> number;
    std::optional<words::Degree> degree;
    std::optional<words::Voice> voice;
    std::optional<words::Mood> mood;
    std::optional<words::Person> person;
    // Head in token positions, under the parser's convention: a finite copula
    // heads its clause and the predicate depends on it as "predicative".
    // Unknown when UD attaches the token to punctuation.
    arcs::GoldArc arc;
};

struct GoldSentence final {
    std::string id;
    std::string source;
    std::string text; // with the punctuation the treebank has
    std::vector<GoldToken> tokens;
};

struct Import final {
    std::vector<GoldSentence> sentences;
    std::size_t skipped_length{};
    std::size_t skipped_symbols{};
};

// The same words separated by spaces only.
[[nodiscard]] std::string plain_text(const GoldSentence &sentence);

// `count` words of the sentence as if someone had typed only those: without
// punctuation and without arcs, whose heads may lie outside.
[[nodiscard]] GoldSentence fragment(const GoldSentence &sentence,
                                    std::size_t first, std::size_t count);

[[nodiscard]] Import load_conllu(const std::filesystem::path &path);

// One flag per candidate; empty when the token has no usable gold.
[[nodiscard]] std::vector<bool>
align(const GoldToken &gold, std::span<const crf::Candidate> candidates);

} // namespace parsers::treebank
