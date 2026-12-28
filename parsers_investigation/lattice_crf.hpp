#pragma once

#include "hashed_weights.hpp"
#include "parser.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Linear-chain conditional random field over the WORDS lattice. It chooses
// among candidates the dictionary already produced; it cannot invent an
// analysis and it generates no text. Every feature is a discrete fact about
// one candidate, its neighbourhood, or a pair of adjacent candidates.
namespace parsers::crf {

enum class SpanRole : std::uint8_t {
    single,
    compound_head,
    compound_auxiliary
};

struct Candidate final {
    words::PartOfSpeech part{words::PartOfSpeech::unknown};
    MorphologyFeatures features;
    words::VerbKind verb_kind{words::VerbKind::unknown};
    words::LexicalFrequency lexical_frequency{words::LexicalFrequency::unknown};
    words::RuleFrequency rule_frequency{words::RuleFrequency::unknown};
    SpanRole span_role{SpanRole::single};
    std::optional<std::size_t> compound_pair;
    bool enclitic_que{};
    bool trim_compatible{true};
    std::string derivation;
    std::string lemma;     // normalized
    double manual_score{}; // S001/S002/S012 only; a baseline, not a feature
};

// Punctuation as a clause hint for the arc model. The CRF ignores it: in the
// training treebanks only one source is punctuated, and the CRF then learned
// that source's habits instead (worse on Perseus, no better elsewhere).
// Quotes and apostrophes say nothing here.
enum class Break : std::uint8_t {
    none,
    weak,  // comma, dash, bracket
    strong // period, colon, semicolon, question or exclamation mark
};

struct Token final {
    std::string form; // normalized
    Break break_after{Break::none};
    std::vector<Candidate> candidates;
};

using Sentence = std::vector<Token>;

[[nodiscard]] Break classify(words::BoundaryFlag flags) noexcept;

// Many editions and treebanks carry no punctuation. Without a break inside the
// sentence its absence means nothing, so no punctuation feature is used.
[[nodiscard]] bool is_punctuated(const Sentence &sentence) noexcept;

// `gold[token][candidate]`; an empty row marks a token without annotation.
struct Example final {
    Sentence sentence;
    std::vector<std::vector<bool>> gold;
};

struct TrainingOptions final {
    std::size_t epochs{4U};
    double learning_rate{0.2};
    double l2{1.0e-4};
    // Adds lemma and word-form features. Without them the model sees only
    // grammar and a short list of function words.
    bool lexical{true};
    std::size_t function_words{250U};
    double minimum_weight{0.05};
    std::uint32_t seed{1U};
};

struct Posterior final {
    std::vector<std::vector<double>> marginals; // per token, sums to one
    std::vector<std::size_t> best;              // most probable sequence
};

// Case, u/v and i/j are not distinctive across editions.
[[nodiscard]] std::string normalize(std::string_view text);

// The parser's own lattice for `text`, one entry per token. Defined in
// parser.cpp, which owns lattice construction.
[[nodiscard]] Sentence make_sentence(const words::Engine &engine,
                                     std::string_view text,
                                     words::AnalysisOptions options = {});

[[nodiscard]] bool is_finite(const Candidate &candidate) noexcept;

// Lemma, part of speech and inflection for people.
[[nodiscard]] std::string describe(const Candidate &candidate);

class Model final {
  public:
    [[nodiscard]] static Model train(std::span<const Example> examples,
                                     const TrainingOptions &options);
    [[nodiscard]] static Model load(const std::filesystem::path &path);
    void save(const std::filesystem::path &path) const;

    // Every token needs at least one candidate.
    [[nodiscard]] Posterior infer(const Sentence &sentence) const;
    // Unnormalized log score; -infinity when a compound is uncoupled.
    [[nodiscard]] double path_score(const Sentence &sentence,
                                    std::span<const std::size_t> path) const;

    [[nodiscard]] std::size_t weight_count() const noexcept {
        return weights_.size();
    }
    [[nodiscard]] const std::vector<std::string> &provenance() const noexcept {
        return provenance_;
    }
    void set_provenance(std::vector<std::string> sources) {
        provenance_ = std::move(sources);
    }

  private:
    Model();

    bool lexical_{true};
    std::unordered_set<std::string> function_words_;
    hashing::Weights weights_;
    std::vector<std::string> provenance_;
};

} // namespace parsers::crf
