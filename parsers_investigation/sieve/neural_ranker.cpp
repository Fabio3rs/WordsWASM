#include "neural_ranker.hpp"

#include "byte_reader.hpp"
#include "hashed_weights.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

// Network image:
//   magic, mixture (two little-endian 16-bit numbers), then varints: format
//   version, input version, the fields of Shape, number of provenance entries;
//   the entries (length, bytes); the tensors in the order of `from_bytes`.
// A matrix is stored by rows, each a float scale and one signed byte per value;
// vectors are plain floats.
namespace parsers::neural {
namespace {

constexpr std::array<std::uint8_t, 8> magic{'W',   'W',   'N',   'R',
                                            0x0DU, 0x0AU, 0x1AU, 0x0AU};
constexpr std::uint32_t format_version{1U};
constexpr double mixture_unit{1000.0};

[[nodiscard]] Slots hash_text(const std::string_view word,
                              const std::uint32_t buckets) {
    constexpr std::size_t longest{16U};
    // Latin inflects at the end: keep that part of a very long word.
    const auto kept = word.substr(word.size() - std::min(word.size(), longest));
    const auto framed = '^' + std::string{kept} + '$';
    const auto bucket = [&](const std::string_view piece) {
        const auto hash =
            hashing::combine({piece.size(), hashing::text_hash(piece)});
        return static_cast<std::uint16_t>(1U + hash % (buckets - 1U));
    };
    Slots slots{};
    std::size_t used{};
    for (const std::size_t length : {2UZ, 3UZ}) {
        for (std::size_t begin = 0; begin + length <= framed.size(); ++begin) {
            slots.at(used++) =
                bucket(std::string_view{framed}.substr(begin, length));
        }
    }
    // Marked so that a short word is not confused with a piece of a longer one.
    slots.at(used) = bucket('=' + std::string{word});
    return slots;
}

[[nodiscard]] CandidateInput make_input(const crf::Candidate &candidate,
                                        const std::uint32_t buckets) {
    using hashing::code;
    constexpr std::uint64_t derivations{field_values - 1U};
    const auto &value = candidate.features;
    const std::array<std::uint64_t, field_count> codes{
        code(candidate.part),
        code(value.grammatical_case),
        code(value.governs_case),
        code(value.number),
        code(value.gender),
        code(value.degree),
        code(value.tense),
        code(value.voice),
        code(value.mood),
        code(value.person),
        code(candidate.span_role),
        code(candidate.verb_kind),
        code(candidate.lexical_frequency),
        code(candidate.rule_frequency),
        code(candidate.enclitic_que),
        code(candidate.trim_compatible),
        candidate.derivation.empty()
            ? 0U
            : 1U + hashing::text_hash(candidate.derivation) % derivations,
    };
    CandidateInput input;
    std::ranges::transform(codes, input.fields.begin(), [](const auto value_) {
        if (value_ >= field_values) {
            throw std::out_of_range{"candidate field does not fit"};
        }
        return static_cast<std::uint8_t>(value_);
    });
    input.lemma = hash_text(candidate.lemma, buckets);
    return input;
}

using Row = std::span<const float>;

[[nodiscard]] Row row(const std::vector<float> &values, const std::size_t width,
                      const std::size_t index) noexcept {
    return Row{values}.subspan(index * width, width);
}

void add(const Row values, const std::span<float> target) noexcept {
    std::ranges::transform(target, values, target.begin(), std::plus{});
}

[[nodiscard]] std::vector<float> project(const Linear &layer, const Row input) {
    auto output =
        layer.bias.empty() ? std::vector<float>(layer.outputs) : layer.bias;
    for (std::size_t index = 0; index < layer.inputs; ++index) {
        const auto value = input[index];
        if (!(std::abs(value) > 0.0F)) {
            continue; // common after rectify
        }
        const auto weights = row(layer.weights, layer.outputs, index);
        for (std::size_t target = 0; target < layer.outputs; ++target) {
            output[target] += value * weights[target];
        }
    }
    return output;
}

void rectify(std::vector<float> &values) noexcept {
    for (auto &value : values) {
        value = std::max(value, 0.0F);
    }
}

[[nodiscard]] std::vector<float> normalize(const Norm &norm, const Row input) {
    constexpr float epsilon{1.0e-5F};
    const auto count = static_cast<float>(input.size());
    const auto mean = std::accumulate(input.begin(), input.end(), 0.0F) / count;
    float variance{};
    for (const auto value : input) {
        variance += (value - mean) * (value - mean);
    }
    const auto scale = 1.0F / std::sqrt(variance / count + epsilon);
    std::vector<float> output(input.size());
    for (std::size_t index = 0; index < input.size(); ++index) {
        output[index] =
            (input[index] - mean) * scale * norm.gain[index] + norm.bias[index];
    }
    return output;
}

[[nodiscard]] std::vector<float>
two_layers(const Linear &first, const Linear &second, const Row input) {
    auto hidden = project(first, input);
    rectify(hidden);
    return project(second, hidden);
}

using Rows = std::vector<std::vector<float>>;

// Every word looks at the words around it; relative position counts.
void attend(const Layer &layer, const Shape &shape, Rows &words) {
    const std::size_t width{shape.width};
    const std::size_t heads{shape.heads};
    const std::size_t size = width / heads;
    const std::size_t reach{shape.reach};
    const std::size_t window{shape.window};
    Rows projected;
    projected.reserve(words.size());
    for (const auto &word : words) {
        projected.push_back(project(layer.projections,
                                    normalize(layer.before_attention, word)));
    }
    const auto part = [&](const std::size_t word, const std::size_t kind,
                          const std::size_t head) {
        return Row{projected[word]}.subspan(kind * width + head * size, size);
    };
    const auto root = std::sqrt(static_cast<float>(size));
    std::vector<float> scores;
    for (std::size_t word = 0; word < words.size(); ++word) {
        const auto begin = word - std::min(word, window);
        const auto end = std::min(words.size(), word + window + 1U);
        std::vector<float> merged(width);
        for (std::size_t head = 0; head < heads; ++head) {
            const auto positions = row(layer.positions, 2U * reach + 1U, head);
            const auto query = part(word, 0U, head);
            scores.clear();
            for (auto other = begin; other < end; ++other) {
                const auto place = other >= word
                                       ? reach + std::min(other - word, reach)
                                       : reach - std::min(word - other, reach);
                const auto key = part(other, 1U, head);
                scores.push_back(std::inner_product(query.begin(), query.end(),
                                                    key.begin(), 0.0F) /
                                     root +
                                 positions[place]);
            }
            const auto highest = std::ranges::max(scores);
            float total{};
            for (auto &score : scores) {
                score = std::exp(score - highest);
                total += score;
            }
            const auto target = std::span{merged}.subspan(head * size, size);
            for (auto other = begin; other < end; ++other) {
                const auto share = scores[other - begin] / total;
                const auto value = part(other, 2U, head);
                for (std::size_t index = 0; index < size; ++index) {
                    target[index] += share * value[index];
                }
            }
        }
        add(project(layer.merge, merged), words[word]);
    }
}

[[nodiscard]] std::vector<double>
log_softmax(const std::vector<float> &scores) {
    std::vector<double> result;
    result.reserve(scores.size());
    for (const auto score : scores) {
        result.push_back(static_cast<double>(score));
    }
    const auto highest = std::ranges::max(result);
    double total{};
    for (const auto score : result) {
        total += std::exp(score - highest);
    }
    const auto normalizer = highest + std::log(total);
    std::ranges::for_each(result, [&](double &score) { score -= normalizer; });
    return result;
}

// Reads tensors until the bytes run out, then only reports the failure.
class TensorReader final {
  public:
    explicit TensorReader(ByteReader &input WORDS_LIFETIMEBOUND) noexcept
        : input_{&input} {}

    [[nodiscard]] std::vector<float> vector(const std::size_t size) {
        if (!fits(size, sizeof(float))) {
            return {};
        }
        std::vector<float> values(size);
        for (auto &value : values) {
            value = real();
        }
        return values;
    }

    [[nodiscard]] std::vector<float> matrix(const std::size_t rows,
                                            const std::size_t columns) {
        if (!fits(rows, columns + sizeof(float))) {
            return {};
        }
        std::vector<float> values;
        values.reserve(rows * columns);
        for (std::size_t row_ = 0; row_ < rows; ++row_) {
            const auto scale = real();
            for (std::size_t column = 0; column < columns; ++column) {
                values.push_back(scale *
                                 static_cast<float>(static_cast<std::int8_t>(
                                     input_->byte().value_or(0U))));
            }
        }
        return values;
    }

    [[nodiscard]] Linear linear(const std::size_t inputs,
                                const std::size_t outputs, const bool bias) {
        const auto by_output = matrix(outputs, inputs);
        Linear layer{.inputs = inputs,
                     .outputs = outputs,
                     .weights = std::vector<float>(by_output.size()),
                     .bias = {}};
        for (std::size_t index = 0; index < by_output.size(); ++index) {
            layer.weights[index % inputs * outputs + index / inputs] =
                by_output[index];
        }
        if (bias) {
            layer.bias = vector(outputs);
        }
        return layer;
    }

    [[nodiscard]] Norm norm(const std::size_t size) {
        auto gain = vector(size);
        return {.gain = std::move(gain), .bias = vector(size)};
    }

    [[nodiscard]] bool complete() const noexcept { return complete_; }
    [[nodiscard]] bool finite() const noexcept { return finite_; }

  private:
    // Checked before allocating.
    [[nodiscard]] bool fits(const std::size_t count, const std::size_t bytes) {
        complete_ = complete_ && count <= input_->left() / bytes;
        return complete_;
    }
    [[nodiscard]] float real() {
        const auto value = input_->real().value_or(0.0F);
        finite_ = finite_ && std::isfinite(value);
        return value;
    }

    ByteReader *input_;
    bool complete_{true};
    bool finite_{true};
};

[[nodiscard]] bool is_plausible(const Shape &shape) noexcept {
    constexpr std::uint32_t widest{1024U};
    constexpr std::uint32_t deepest{16U};
    const auto between = [](const std::uint32_t value, const std::uint32_t low,
                            const std::uint32_t high) {
        return value >= low && value <= high;
    };
    return between(shape.width, 1U, widest) &&
           between(shape.heads, 1U, shape.width) &&
           shape.width % shape.heads == 0U &&
           between(shape.layers, 0U, deepest) &&
           between(shape.hidden, 1U, 4U * widest) &&
           between(shape.text_width, 1U, widest) &&
           between(shape.buckets, 2U,
                   std::numeric_limits<std::uint16_t>::max()) &&
           between(shape.reach, 0U, widest) &&
           between(shape.window, 1U, widest);
}

} // namespace

std::vector<TokenInput> make_inputs(const crf::Sentence &sentence,
                                    const std::uint32_t buckets) {
    std::vector<TokenInput> result;
    result.reserve(sentence.size());
    for (const auto &token : sentence) {
        TokenInput input{.form = hash_text(token.form, buckets),
                         .candidates = {}};
        input.candidates.reserve(token.candidates.size());
        for (const auto &candidate : token.candidates) {
            input.candidates.push_back(make_input(candidate, buckets));
        }
        result.push_back(std::move(input));
    }
    return result;
}

std::expected<Network, crf::LoadError>
Network::from_bytes(const std::span<const std::byte> bytes) {
    using enum crf::LoadError;
    ByteReader input{bytes};
    for (const auto expected : magic) {
        const auto actual = input.byte();
        if (!actual) {
            return std::unexpected{truncated};
        }
        if (*actual != expected) {
            return std::unexpected{bad_magic};
        }
    }
    std::array<std::uint32_t, 4> mixture{};
    for (auto &part : mixture) {
        part = input.byte().value_or(0U);
    }
    std::array<std::uint32_t, 11> header{};
    for (auto &field : header) {
        const auto value = input.varint();
        if (!value) {
            return std::unexpected{truncated};
        }
        field = *value;
    }
    const auto [format, inputs, width, heads, layers, hidden, text_width,
                buckets, reach, window, sources] = header;
    if (format != format_version || inputs != input_version) {
        return std::unexpected{unsupported_version};
    }
    Network network;
    network.shape_ = {.width = width,
                      .heads = heads,
                      .layers = layers,
                      .hidden = hidden,
                      .text_width = text_width,
                      .buckets = buckets,
                      .reach = reach,
                      .window = window};
    network.mixture_ = {
        .morphology = static_cast<std::uint16_t>(mixture[0] | mixture[1] << 8U),
        .network = static_cast<std::uint16_t>(mixture[2] | mixture[3] << 8U)};
    if (!is_plausible(network.shape_) || sources > input.left()) {
        return std::unexpected{corrupt};
    }
    for (std::uint32_t index = 0; index < sources; ++index) {
        auto source = input.text();
        if (!source) {
            return std::unexpected{truncated};
        }
        network.provenance_.push_back(std::move(*source));
    }
    TensorReader tensors{input};
    network.fields_ = tensors.matrix(field_count * field_values, width);
    network.text_ = tensors.matrix(buckets, text_width);
    network.lemma_ = tensors.linear(text_width, width, false);
    network.form_ = tensors.linear(text_width, width, false);
    network.candidate_norm_ = tensors.norm(width);
    network.candidate_widen_ = tensors.linear(width, width, true);
    network.candidate_narrow_ = tensors.linear(width, width, true);
    network.token_ = tensors.linear(3UZ * width, width, true);
    network.token_norm_ = tensors.norm(width);
    for (std::uint32_t index = 0; index < layers; ++index) {
        Layer layer;
        layer.positions = tensors.vector((2UZ * reach + 1U) * heads);
        layer.before_attention = tensors.norm(width);
        layer.projections = tensors.linear(width, 3UZ * width, true);
        layer.merge = tensors.linear(width, width, true);
        layer.before_hidden = tensors.norm(width);
        layer.widen = tensors.linear(width, hidden, true);
        layer.narrow = tensors.linear(hidden, width, true);
        network.layers_.push_back(std::move(layer));
    }
    network.score_hidden_ = tensors.linear(3UZ * width, width, true);
    network.score_ = tensors.linear(width, 1U, true);
    if (!tensors.complete()) {
        return std::unexpected{truncated};
    }
    if (!tensors.finite() || input.left() != 0U) {
        return std::unexpected{corrupt};
    }
    return network;
}

std::vector<std::vector<double>>
Network::log_probabilities(const crf::Sentence &sentence) const {
    const std::size_t width{shape_.width};
    const auto embed = [&](const Slots &slots, const Linear &projection) {
        std::vector<float> sum(shape_.text_width);
        for (const auto slot : slots) {
            if (slot != 0U) {
                add(row(text_, shape_.text_width, slot), sum);
            }
        }
        return project(projection, sum);
    };
    const auto inputs = make_inputs(sentence, shape_.buckets);
    std::vector<Rows> candidates;
    Rows tokens;
    for (const auto &token : inputs) {
        if (token.candidates.empty()) {
            throw std::invalid_argument{"network token without candidates"};
        }
        auto &readings = candidates.emplace_back();
        // Mean and maximum over the readings, then the word itself.
        std::vector<float> summary(2U * width);
        const auto mean = std::span{summary}.first(width);
        const auto highest = std::span{summary}.last(width);
        std::ranges::fill(highest, std::numeric_limits<float>::lowest());
        for (const auto &candidate : token.candidates) {
            auto reading = embed(candidate.lemma, lemma_);
            for (std::size_t field = 0; field < field_count; ++field) {
                add(row(fields_, width,
                        field * field_values + candidate.fields.at(field)),
                    reading);
            }
            add(two_layers(candidate_widen_, candidate_narrow_,
                           normalize(candidate_norm_, reading)),
                reading);
            for (std::size_t index = 0; index < width; ++index) {
                mean[index] += reading[index];
                highest[index] = std::max(highest[index], reading[index]);
            }
            readings.push_back(std::move(reading));
        }
        const auto count = static_cast<float>(token.candidates.size());
        std::ranges::for_each(mean, [&](float &value) { value /= count; });
        const auto form = embed(token.form, form_);
        summary.insert(summary.end(), form.begin(), form.end());
        auto hidden = project(token_, summary);
        rectify(hidden);
        tokens.push_back(normalize(token_norm_, hidden));
    }
    auto context = tokens;
    for (const auto &layer : layers_) {
        attend(layer, shape_, context);
        for (auto &word : context) {
            add(two_layers(layer.widen, layer.narrow,
                           normalize(layer.before_hidden, word)),
                word);
        }
    }
    std::vector<std::vector<double>> result;
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        add(tokens[token], context[token]);
        const auto &here = context[token];
        std::vector<float> scores;
        for (const auto &reading : candidates[token]) {
            auto input = here;
            input.insert(input.end(), reading.begin(), reading.end());
            for (std::size_t index = 0; index < width; ++index) {
                input.push_back(here[index] * reading[index]);
            }
            scores.push_back(two_layers(score_hidden_, score_, input).front());
        }
        result.push_back(log_softmax(scores));
    }
    return result;
}

crf::Evidence Network::evidence(const crf::Sentence &sentence) const {
    crf::Evidence result{.own_weight = mixture_.morphology / mixture_unit,
                         .scores = log_probabilities(sentence)};
    for (auto &token : result.scores) {
        for (auto &score : token) {
            score *= mixture_.network / mixture_unit;
        }
    }
    return result;
}

void write_mixture(const std::span<std::byte> image, const Mixture mixture) {
    if (image.size() < magic.size() + 4U) {
        throw std::invalid_argument{"not a network image"};
    }
    auto target = image.subspan(magic.size());
    for (const auto value : {mixture.morphology, mixture.network}) {
        target[0] = static_cast<std::byte>(value & 0xFFU);
        target[1] = static_cast<std::byte>(value >> 8U);
        target = target.subspan(2U);
    }
}

} // namespace parsers::neural
