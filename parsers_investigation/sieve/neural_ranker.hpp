#pragma once

#include "lattice_crf.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

// A small network that scores the same candidates as the CRF. Like the CRF it
// can only choose among readings WORDS offers: it writes no text and is not a
// language model. Alone it is no better than the CRF, but it errs elsewhere,
// so it is used as evidence for it. train_network.py trains it.
namespace parsers::neural {

// Bump when `make_inputs` changes: old networks become meaningless.
constexpr std::uint32_t input_version{1U};
constexpr std::uint32_t default_buckets{2048U};
constexpr std::size_t field_count{17U};
constexpr std::size_t field_values{32U};
constexpr std::size_t slot_count{34U};

// Hashes of the letter pairs and triples of a word and of the whole word; zero
// fills the unused places.
using Slots = std::array<std::uint16_t, slot_count>;

struct CandidateInput final {
    std::array<std::uint8_t, field_count> fields{};
    Slots lemma{};
};

struct TokenInput final {
    Slots form{};
    std::vector<CandidateInput> candidates;
};

// Training reads exactly these numbers too, so they are defined only here.
[[nodiscard]] std::vector<TokenInput> make_inputs(const crf::Sentence &sentence,
                                                  std::uint32_t buckets);

struct Shape final {
    std::uint32_t width{};
    std::uint32_t heads{};
    std::uint32_t layers{};
    std::uint32_t hidden{};
    std::uint32_t text_width{};
    std::uint32_t buckets{};
    std::uint32_t reach{};  // relative positions told apart on each side
    std::uint32_t window{}; // words visible on each side
};

// Weights by input, so that one input adds one contiguous run to the output.
struct Linear final {
    std::size_t inputs{};
    std::size_t outputs{};
    std::vector<float> weights;
    std::vector<float> bias; // may be empty
};

struct Norm final {
    std::vector<float> gain;
    std::vector<float> bias;
};

struct Layer final {
    std::vector<float> positions; // heads x (2 reach + 1)
    Norm before_attention;
    Linear projections; // queries, keys and values
    Linear merge;
    Norm before_hidden;
    Linear widen;
    Linear narrow;
};

// How much each model counts, in thousandths; fitted on held-out text.
struct Mixture final {
    std::uint16_t morphology{500U};
    std::uint16_t network{500U};
};

class Network final {
  public:
    [[nodiscard]] static std::expected<Network, crf::LoadError>
    from_bytes(std::span<const std::byte> bytes);

    // Log probability of every candidate of every token.
    [[nodiscard]] std::vector<std::vector<double>>
    log_probabilities(const crf::Sentence &sentence) const;

    // The above, weighted for crf::Model::infer.
    [[nodiscard]] crf::Evidence evidence(const crf::Sentence &sentence) const;

    [[nodiscard]] const Shape &shape() const noexcept WORDS_LIFETIMEBOUND {
        return shape_;
    }
    [[nodiscard]] const std::vector<std::string> &
    provenance() const noexcept WORDS_LIFETIMEBOUND {
        return provenance_;
    }
    [[nodiscard]] Mixture mixture() const noexcept { return mixture_; }
    void set_mixture(const Mixture mixture) noexcept { mixture_ = mixture; }

  private:
    Network() = default;

    Shape shape_;
    Mixture mixture_;
    std::vector<std::string> provenance_;
    std::vector<float> fields_; // field_count * field_values rows
    std::vector<float> text_;   // one row per bucket
    Linear lemma_;
    Linear form_;
    Norm candidate_norm_;
    Linear candidate_widen_;
    Linear candidate_narrow_;
    Linear token_;
    Norm token_norm_;
    std::vector<Layer> layers_;
    Linear score_hidden_;
    Linear score_;
};

// The mixture sits at a fixed place, so fitting it does not touch the weights.
void write_mixture(std::span<std::byte> image, Mixture mixture);

} // namespace parsers::neural
