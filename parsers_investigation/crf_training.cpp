#include "crf_training.hpp"

#include "sieve/crf_lattice.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace parsers::crf {
namespace {

using detail::Expectations;
using detail::expectations;
using detail::Key;
using detail::make_views;
using detail::pair_features;
using detail::score_lattice;
using detail::ViewToken;

// Frequent forms that are never nouns, plus any very frequent form.
[[nodiscard]] std::unordered_set<std::string>
select_function_words(const std::span<const Example> examples,
                      const std::size_t limit) {
    constexpr std::size_t minimum_count{8U};
    constexpr std::size_t always_count{250U};
    struct Entry final {
        std::size_t count{};
        bool closed{};
    };
    std::map<std::string, Entry> entries;
    for (const auto &example : examples) {
        for (const auto &token : example.sentence) {
            auto &entry = entries[token.form];
            ++entry.count;
            entry.closed = std::ranges::none_of(
                token.candidates, [](const Candidate &candidate) {
                    return candidate.part == words::PartOfSpeech::noun ||
                           candidate.part == words::PartOfSpeech::unknown;
                });
        }
    }
    std::vector<std::pair<std::size_t, std::string>> ranked;
    for (const auto &[form, entry] : entries) {
        if (entry.count >= minimum_count &&
            (entry.closed || entry.count > always_count)) {
            ranked.emplace_back(entry.count, form);
        }
    }
    std::ranges::sort(ranked, std::greater{});
    ranked.resize(std::min(ranked.size(), limit));
    std::unordered_set<std::string> result;
    for (auto &[count, form] : ranked) {
        result.insert(std::move(form));
    }
    return result;
}

void accumulate_gradient(const std::vector<ViewToken> &tokens,
                         const Expectations &observed,
                         const Expectations &expected,
                         std::unordered_map<Key, double> &gradient) {
    constexpr double negligible{1.0e-6};
    const auto add = [&](const std::span<const Key> keys, const double delta) {
        if (std::abs(delta) > negligible) {
            for (const auto key : keys) {
                gradient[key] += delta;
            }
        }
    };
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        const auto &current = tokens[token].candidates;
        for (std::size_t index = 0; index < current.size(); ++index) {
            add(current[index].keys,
                observed.nodes[token][index] - expected.nodes[token][index]);
        }
        if (token == 0U) {
            continue;
        }
        const auto &previous = tokens[token - 1U].candidates;
        for (std::size_t left = 0; left < previous.size(); ++left) {
            for (std::size_t right = 0; right < current.size(); ++right) {
                add(pair_features(previous[left], current[right]).values(),
                    observed.edges[token][left][right] -
                        expected.edges[token][left][right]);
            }
        }
    }
}

} // namespace

Model train(const std::span<const Example> examples,
            const TrainingOptions &options) {
    ModelData model;
    model.lexical = options.lexical;
    model.function_words =
        select_function_words(examples, options.function_words);
    // Dense during training only; the finished model keeps nonzero weights.
    std::vector<double> weights(1U << key_bits);
    std::vector<double> squares(1U << key_bits, 1.0e-6);
    // Averaging the weights over all steps makes the model depend less on the
    // order of the sentences and overstate its certainty less. `delayed` sums
    // each change times the step it came in: average = final - delayed / steps.
    std::vector<double> delayed(1U << key_bits);
    double steps{1.0};
    std::vector<std::size_t> order(examples.size());
    std::iota(order.begin(), order.end(), 0U);
    std::mt19937 random{options.seed};
    std::unordered_map<Key, double> gradient;
    for (std::size_t epoch = 0; epoch < options.epochs; ++epoch) {
        // std::shuffle is implementation-defined; keep runs portable.
        for (std::size_t left = order.size(); left > 1U; --left) {
            std::swap(order[left - 1U], order[random() % left]);
        }
        for (const auto index : order) {
            const auto &example = examples[index];
            if (example.gold.size() != example.sentence.size()) {
                throw std::invalid_argument{"gold does not cover the sentence"};
            }
            if (std::ranges::all_of(example.gold, &std::vector<bool>::empty)) {
                continue;
            }
            const auto tokens = make_views(
                example.sentence, model.function_words, options.lexical);
            const auto scores = score_lattice(
                tokens, [&](const Key key) { return weights[key]; });
            const auto observed = expectations(scores, &example.gold, true);
            if (!std::isfinite(observed.log_partition)) {
                continue; // the annotation breaks a compound pair
            }
            const auto expected = expectations(scores, nullptr, true);
            gradient.clear();
            accumulate_gradient(tokens, observed, expected, gradient);
            for (const auto &[key, raw] : gradient) {
                const auto step = raw - options.l2 * weights[key];
                squares[key] += step * step;
                const auto change =
                    options.learning_rate * step / std::sqrt(squares[key]);
                weights[key] += change;
                delayed[key] += steps * change;
            }
            steps += 1.0;
        }
    }
    for (std::size_t key = 0; key < weights.size(); ++key) {
        weights[key] -= delayed[key] / steps;
    }
    model.weights = hashing::Weights::quantize(
        std::span<const double>{weights}, key_bits, options.minimum_weight);
    return Model{std::move(model)};
}

std::vector<std::byte> read_bytes(const std::filesystem::path &path) {
    std::ifstream input{path, std::ios::binary};
    if (!input) {
        throw std::runtime_error{"cannot open " + path.string()};
    }
    const std::vector<char> characters{std::istreambuf_iterator<char>{input},
                                       std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(characters.size());
    std::ranges::transform(characters, bytes.begin(), [](const char value) {
        return static_cast<std::byte>(value);
    });
    return bytes;
}

Model load(const std::filesystem::path &path) {
    auto model = Model::from_bytes(read_bytes(path));
    if (!model) {
        throw std::runtime_error{"cannot load CRF model " + path.string() +
                                 ": " + std::string{describe(model.error())}};
    }
    return std::move(*model);
}

void write_bytes(const std::span<const std::byte> bytes,
                 const std::filesystem::path &path) {
    std::ofstream output{path, std::ios::binary};
    for (const auto value : bytes) {
        output.put(static_cast<char>(value));
    }
    output.close();
    if (!output) {
        throw std::runtime_error{"cannot write " + path.string()};
    }
}

void save(const Model &model, const std::filesystem::path &path) {
    write_bytes(model.to_bytes(), path);
}

} // namespace parsers::crf
