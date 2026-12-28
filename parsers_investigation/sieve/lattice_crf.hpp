#pragma once

#include "hashed_weights.hpp"
#include "morphology_features.hpp"

#include "words/lexer.hpp"
#include "words/lifetime.hpp"
#include "words/model.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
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

struct Posterior final {
    std::vector<std::vector<double>> marginals; // per token, sums to one
    std::vector<std::size_t> best;              // most probable sequence
};

// Case, u/v and i/j are not distinctive across editions.
[[nodiscard]] std::string normalize(std::string_view text);

[[nodiscard]] bool is_finite(const Candidate &candidate) noexcept;

// Lemma, part of speech and inflection for people.
[[nodiscard]] std::string describe(const Candidate &candidate);

// What another model says about the same candidates. The result is proportional
// to exp(own_weight * CRF score + scores).
struct Evidence final {
    double own_weight{1.0};
    std::vector<std::vector<double>> scores; // per token, per candidate
};

enum class LoadError : std::uint8_t {
    truncated,
    bad_magic,
    unsupported_version,
    corrupt
};
[[nodiscard]] std::string_view describe(LoadError error) noexcept;

constexpr std::uint32_t key_bits{22U};

struct ModelData final {
    bool lexical{true};
    // Divides every score: above one, the model claims less certainty. It
    // changes no ranking of whole sentences.
    double temperature{1.0};
    std::unordered_set<std::string> function_words;
    hashing::Weights weights{key_bits};
    std::vector<std::string> provenance;
};

class Model final {
  public:
    explicit Model(ModelData data);

    // The model travels as bytes; who reads files is the caller's business.
    [[nodiscard]] static std::expected<Model, LoadError>
    from_bytes(std::span<const std::byte> bytes);
    [[nodiscard]] std::vector<std::byte> to_bytes() const;

    // Every token needs at least one candidate.
    [[nodiscard]] Posterior infer(const Sentence &sentence,
                                  const Evidence *evidence = nullptr) const;
    // Unnormalized log score; -infinity when a compound is uncoupled.
    [[nodiscard]] double path_score(const Sentence &sentence,
                                    std::span<const std::size_t> path) const;

    [[nodiscard]] std::size_t weight_count() const noexcept {
        return data_.weights.size();
    }
    [[nodiscard]] const std::vector<std::string> &
    provenance() const noexcept WORDS_LIFETIMEBOUND {
        return data_.provenance;
    }
    [[nodiscard]] double temperature() const noexcept {
        return data_.temperature;
    }
    void set_provenance(std::vector<std::string> sources) {
        data_.provenance = std::move(sources);
    }
    // Stored in hundredths; must be positive.
    void set_temperature(double temperature);

  private:
    ModelData data_;
};

} // namespace parsers::crf
