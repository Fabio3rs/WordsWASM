#pragma once

#include "sieve/lattice_crf.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

// Everything the runtime in sieve/ must not contain: learning and files.
namespace parsers::crf {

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

[[nodiscard]] Model train(std::span<const Example> examples,
                          const TrainingOptions &options);

[[nodiscard]] std::vector<std::byte>
read_bytes(const std::filesystem::path &path);
void write_bytes(std::span<const std::byte> bytes,
                 const std::filesystem::path &path);
[[nodiscard]] Model load(const std::filesystem::path &path);
void save(const Model &model, const std::filesystem::path &path);

} // namespace parsers::crf
