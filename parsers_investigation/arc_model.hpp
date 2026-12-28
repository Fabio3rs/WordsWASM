#pragma once

#include "sieve/hashed_weights.hpp"
#include "sieve/lattice_crf.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Log-linear head selection: P(head | dependent) over every other token and
// the root, given one morphological assignment. A second classifier names the
// relation of a chosen arc. Tree decoding stays with the parser.
namespace parsers::arcs {

struct GoldArc final {
    bool known{};
    std::optional<std::size_t> head; // empty: root
    std::string label;
};

struct Example final {
    crf::Sentence sentence;
    std::vector<std::size_t> choice; // candidate per token
    std::vector<GoldArc> gold;
};

struct TrainingOptions final {
    std::size_t epochs{3U};
    double learning_rate{0.1};
    double l2{1.0e-4};
    double minimum_weight{0.15};
    std::uint32_t seed{1U};
};

class Model final {
  public:
    [[nodiscard]] static Model train(std::span<const Example> examples,
                                     const TrainingOptions &options);
    [[nodiscard]] static Model load(const std::filesystem::path &path);
    void save(const std::filesystem::path &path) const;

    [[nodiscard]] std::size_t weight_count() const noexcept {
        return weights_.size();
    }
    void set_provenance(std::vector<std::string> sources) {
        provenance_ = std::move(sources);
    }

  private:
    friend class Scorer;
    Model();

    hashing::Weights weights_;
    std::vector<std::string> labels_;
    std::vector<std::string> provenance_;
};

struct Node;

// Scores one sentence. `context` is the reading assumed for the words around
// an arc, so each pair of candidates is scored once however many assignments
// share it. Not thread-safe: it caches.
class Scorer final {
  public:
    Scorer(const Model &model, crf::Sentence sentence,
           const std::vector<std::size_t> &context);
    ~Scorer();
    Scorer(const Scorer &) = delete;
    Scorer &operator=(const Scorer &) = delete;
    Scorer(Scorer &&) = delete;
    Scorer &operator=(Scorer &&) = delete;

    // Row per dependent; column per head, the last one being the root. The
    // diagonal is -infinity and every row is normalized.
    [[nodiscard]] std::vector<std::vector<double>>
    log_probabilities(std::span<const std::size_t> choice);

    [[nodiscard]] std::string_view label(std::span<const std::size_t> choice,
                                         std::size_t dependent,
                                         std::optional<std::size_t> head);

  private:
    [[nodiscard]] std::size_t slot(std::size_t dependent_node,
                                   std::size_t head_node) const noexcept;

    const Model &model_;
    crf::Sentence sentence_;
    std::vector<std::size_t> offsets_; // first node of each token
    std::vector<Node> nodes_;
    std::vector<Node> context_;
    std::vector<double> scores_;       // NaN until computed
    std::vector<std::uint32_t> names_; // label index + 1, 0 until computed
};

} // namespace parsers::arcs
