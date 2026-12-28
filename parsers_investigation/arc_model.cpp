#include "arc_model.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <map>
#include <numeric>
#include <random>
#include <ranges>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace parsers::arcs {

using hashing::code;
using hashing::combine;
using hashing::text_hash;

// The facts about one reading that arc features use.
struct Node final {
    const crf::Candidate *source{};
    std::size_t token{};
    std::uint64_t part{};
    std::uint64_t coarse{};
    std::uint64_t tag{};
    std::uint64_t lemma{};
    bool finite{};
    bool opens_clause{};
};

namespace {

constexpr std::uint32_t key_bits{23U};
constexpr double impossible{-std::numeric_limits<double>::infinity()};
constexpr std::string_view model_schema{"words-arc-model"};
// Bump whenever a feature template changes: old weights become meaningless.
constexpr std::uint32_t feature_version{2U};
constexpr std::uint64_t outside{~0ULL};

enum class Feature : std::uint8_t {
    coarse_pair,
    coarse_distance,
    tag_pair,
    head_lemma,
    dependent_lemma,
    lemma_pair,
    dependent_lemma_distance,
    head_distance,
    dependent_distance,
    agreement,
    agreement_distance,
    government,
    between_part,
    finite_between,
    rival_between,
    inner_context,
    outer_context,
    head_right_dependent_left,
    head_left_dependent_right,
    dependent_preposition,
    preposition_head_lemma,
    clause_marker,
    marker_target,
    root_tag,
    root_lemma,
    root_finite,
    root_marker,
    root_position,
    breaks_between,
    breaks_distance,
    breaks_around,
    breaks_finite,
    breaks_clause,
    root_breaks,
    label_bias,
    label_coarse,
    label_tag,
    label_dependent_lemma,
    label_head_lemma,
    label_direction,
    label_agreement,
    label_preposition,
    label_marker,
    label_government,
    label_breaks,
};

using Hashes = std::vector<std::uint64_t>;

template <typename... Values>
void add(Hashes &hashes, const Feature name, const Values... values) {
    hashes.push_back(combine({code(name), code(values)...}));
}

[[nodiscard]] std::uint32_t key_of(const std::uint64_t hash) noexcept {
    return static_cast<std::uint32_t>(hash >> (64U - key_bits));
}

[[nodiscard]] std::uint32_t label_key(const std::uint64_t hash,
                                      const std::size_t label) noexcept {
    return key_of(
        hashing::mix(hash ^ (code(label) + 1U) * 0xd6e8feb86659fd93ULL));
}

[[nodiscard]] Node make_node(const crf::Candidate &candidate,
                             const std::size_t token) {
    using enum words::PartOfSpeech;
    const auto &value = candidate.features;
    const bool copula = candidate.verb_kind == words::VerbKind::to_be;
    Node node;
    node.source = &candidate;
    node.token = token;
    node.part = code(candidate.part);
    node.coarse =
        combine({node.part, code(value.grammatical_case), code(value.mood),
                 code(copula), code(candidate.span_role)});
    node.tag = combine(
        {node.coarse, code(value.governs_case), code(value.number),
         code(value.gender), code(value.degree), code(value.tense),
         code(value.voice), code(value.person), code(candidate.verb_kind)});
    node.lemma = text_hash(candidate.lemma);
    node.finite = crf::is_finite(candidate);
    node.opens_clause =
        candidate.part == conjunction ||
        (candidate.part == pronoun && candidate.lemma.starts_with("qu"));
    return node;
}

[[nodiscard]] std::uint64_t bucket(const std::size_t distance) noexcept {
    if (distance <= 5U) {
        return distance;
    }
    return distance <= 8U ? 6U : distance <= 13U ? 7U : 8U;
}

// 0: not comparable; otherwise a bit set of the attributes that agree.
[[nodiscard]] std::uint64_t agreement_of(const Node &left,
                                         const Node &right) noexcept {
    const auto &a = left.source->features;
    const auto &b = right.source->features;
    const auto same = [](const auto x, const auto y) {
        using T = decltype(x);
        return x == y || x == std::remove_const_t<T>{} ||
               y == std::remove_const_t<T>{};
    };
    const bool nominal =
        a.grammatical_case != words::GrammaticalCase::unknown &&
        b.grammatical_case != words::GrammaticalCase::unknown;
    if (nominal) {
        const bool gender = same(a.gender, b.gender) ||
                            (a.gender == words::Gender::common &&
                             b.gender != words::Gender::neuter) ||
                            (b.gender == words::Gender::common &&
                             a.gender != words::Gender::neuter);
        return 8U | (a.grammatical_case == b.grammatical_case ? 1U : 0U) |
               (same(a.number, b.number) ? 2U : 0U) | (gender ? 4U : 0U);
    }
    if (left.finite != right.finite) {
        const auto &noun = left.finite ? b : a;
        return 16U |
               (noun.grammatical_case == words::GrammaticalCase::nominative
                    ? 1U
                    : 0U) |
               (same(a.number, b.number) ? 2U : 0U);
    }
    if (left.finite) {
        return 32U | (a.mood == b.mood ? 1U : 0U) |
               (a.tense == b.tense ? 2U : 0U) |
               (a.person == b.person && a.number == b.number ? 4U : 0U);
    }
    return 0U;
}

// What the surrounding words, read as `context`, say about one position.
struct Surroundings final {
    const std::vector<Node> &context;
    // Breaks before each token, counted by strength; empty when the sentence
    // is unpunctuated. The one after the last token is never counted.
    std::vector<std::size_t> weak{};
    std::vector<std::size_t> strong{};

    Surroundings(const std::vector<Node> &nodes, const crf::Sentence &sentence)
        : context{nodes} {
        if (!crf::is_punctuated(sentence)) {
            return;
        }
        weak.assign(1U, 0U);
        strong.assign(1U, 0U);
        for (std::size_t token = 1U; token < sentence.size(); ++token) {
            const auto mark = sentence[token - 1U].break_after;
            weak.push_back(weak.back() + (mark == crf::Break::weak ? 1U : 0U));
            strong.push_back(strong.back() +
                             (mark == crf::Break::strong ? 1U : 0U));
        }
    }

    [[nodiscard]] bool punctuated() const noexcept { return !weak.empty(); }

    // Breaks between two positions, `first` <= `last`: 0-3 weak, 0-1 strong.
    [[nodiscard]] std::uint64_t breaks(const std::size_t first,
                                       const std::size_t last) const {
        return std::min(weak[last] - weak[first], 3UZ) |
               (strong[last] != strong[first] ? 4U : 0U);
    }

    // 1: a break right before the token, 2: right after it.
    [[nodiscard]] std::uint64_t edges(const std::size_t token) const {
        const bool before = token == 0U || breaks(token - 1U, token) != 0U;
        const bool after =
            token + 1U == context.size() || breaks(token, token + 1U) != 0U;
        return (before ? 1U : 0U) | (after ? 2U : 0U);
    }

    // Whether the stretch without breaks around `token` has another finite
    // verb: 0 no, 1 yes.
    [[nodiscard]] std::uint64_t
    clause_has_finite(const std::size_t token) const {
        return std::ranges::any_of(
                   context,
                   [&](const Node &node) {
                       return node.finite && node.token != token &&
                              breaks(std::min(node.token, token),
                                     std::max(node.token, token)) == 0U;
                   })
                   ? 1U
                   : 0U;
    }

    [[nodiscard]] std::uint64_t part(const std::size_t token,
                                     const std::ptrdiff_t offset) const {
        const auto position = static_cast<std::ptrdiff_t>(token) + offset;
        return position < 0 || position >= std::ssize(context)
                   ? outside
                   : context[static_cast<std::size_t>(position)].coarse;
    }

    // The preposition whose phrase may contain `node`.
    [[nodiscard]] const Node *preposition(const Node &node) const {
        const auto wanted = node.source->features.grammatical_case;
        if (wanted == words::GrammaticalCase::unknown) {
            return nullptr;
        }
        for (std::size_t distance = 1U; distance <= std::min(node.token, 4UZ);
             ++distance) {
            const auto &other = context[node.token - distance];
            if (other.source->part == words::PartOfSpeech::preposition) {
                return other.source->features.governs_case == wanted ? &other
                                                                     : nullptr;
            }
            if (other.finite) {
                break;
            }
        }
        return nullptr;
    }

    // The conjunction or relative that opens the clause around a predicate.
    [[nodiscard]] std::uint64_t marker(const Node &node) const {
        for (std::size_t token = node.token; token-- > 0U;) {
            if (context[token].opens_clause) {
                return context[token].lemma;
            }
            if (context[token].finite) {
                return 1U;
            }
        }
        return 0U;
    }
};

[[nodiscard]] bool is_predicate(const Node &node) noexcept {
    return node.finite ||
           node.source->part == words::PartOfSpeech::participle ||
           node.source->features.mood == words::Mood::infinitive;
}

void arc_features(const Surroundings &around, const Node &dependent,
                  const Node *const head, Hashes &hashes) {
    using enum Feature;
    hashes.clear();
    const auto &d = dependent;
    if (head == nullptr) {
        const auto finite =
            std::ranges::count_if(around.context, [&](const Node &node) {
                return node.token != d.token && node.finite;
            });
        const auto earlier =
            std::ranges::count_if(around.context, [&](const Node &node) {
                return node.token < d.token && node.finite;
            });
        const auto others = std::min<std::ptrdiff_t>(finite, 3);
        add(hashes, root_tag, d.coarse);
        add(hashes, root_tag, d.tag, others);
        add(hashes, root_lemma, d.lemma, d.finite);
        add(hashes, root_finite, d.coarse, others,
            std::min<std::ptrdiff_t>(earlier, 2));
        add(hashes, root_marker, d.coarse, around.marker(d));
        add(hashes, root_marker, d.finite, around.marker(d), others);
        add(hashes, root_position, d.coarse, bucket(d.token),
            bucket(around.context.size() - 1U - d.token));
        if (around.punctuated()) {
            const auto end = around.context.size() - 1U;
            add(hashes, root_breaks, d.coarse, around.breaks(0U, d.token));
            add(hashes, root_breaks, d.finite, around.breaks(0U, d.token),
                around.breaks(d.token, end));
            add(hashes, root_breaks, d.finite, around.marker(d),
                around.breaks(0U, d.token), true);
        }
        return;
    }
    const auto &h = *head;
    const bool after = h.token > d.token;
    const auto first = std::min(h.token, d.token);
    const auto last = std::max(h.token, d.token);
    const auto distance = bucket(last - first);
    const auto agrees = agreement_of(d, h);
    add(hashes, coarse_pair, d.coarse, h.coarse, after);
    add(hashes, coarse_distance, d.coarse, h.coarse, after, distance);
    add(hashes, tag_pair, d.tag, h.tag);
    add(hashes, tag_pair, d.tag, h.coarse, after);
    add(hashes, tag_pair, d.coarse, h.tag, after);
    add(hashes, head_lemma, d.coarse, h.lemma, after);
    add(hashes, dependent_lemma, d.lemma, h.coarse, after);
    add(hashes, lemma_pair, d.lemma, h.lemma);
    add(hashes, dependent_lemma_distance, d.lemma, distance, after);
    add(hashes, head_distance, h.coarse, distance, after);
    add(hashes, dependent_distance, d.coarse, distance, after);
    add(hashes, dependent_distance, d.part, h.part, last - first, after);
    add(hashes, agreement, d.part, h.part, agrees, after);
    add(hashes, agreement_distance, d.part, h.part, agrees, distance, after);
    add(hashes, government, d.coarse, h.source->verb_kind);

    std::uint64_t parts{};
    std::size_t finite{};
    std::size_t rivals{};
    std::size_t agreeing{};
    for (std::size_t token = first + 1U; token < last; ++token) {
        const auto &between = around.context[token];
        parts |= 1ULL << between.part;
        finite += between.finite ? 1U : 0U;
        rivals += between.coarse == h.coarse ? 1U : 0U;
        agreeing += between.part == h.part && agreement_of(d, between) == agrees
                        ? 1U
                        : 0U;
    }
    for (auto rest = parts; rest != 0U; rest &= rest - 1U) {
        add(hashes, between_part, d.part, h.part, std::countr_zero(rest),
            after);
    }
    add(hashes, finite_between, d.coarse, h.coarse, std::min(finite, 2UZ),
        after);
    add(hashes, rival_between, d.coarse, h.coarse, std::min(rivals, 2UZ),
        after);
    add(hashes, rival_between, d.part, h.part, agrees, std::min(agreeing, 2UZ),
        after);

    // Only arcs that cross a break get features. Rows are normalized over the
    // heads, so the others gain by comparison, and an unpunctuated sentence
    // and a sentence with irrelevant punctuation score alike.
    if (around.punctuated() && around.breaks(first, last) != 0U) {
        const auto breaks = around.breaks(first, last);
        add(hashes, breaks_between, d.coarse, h.coarse, breaks, after);
        add(hashes, breaks_between, d.part, h.part, breaks, agrees);
        add(hashes, breaks_between, d.lemma, after);
        add(hashes, breaks_distance, d.part, h.part, breaks, distance, after);
        add(hashes, breaks_around, d.part, h.part, breaks,
            around.edges(d.token), after);
        add(hashes, breaks_around, d.part, h.part, breaks,
            around.edges(h.token), after, true);
        add(hashes, breaks_finite, d.part, h.coarse, breaks,
            std::min(finite, 2UZ), after);
        add(hashes, breaks_clause, d.coarse, h.finite,
            around.clause_has_finite(d.token));
        if (is_predicate(d)) {
            add(hashes, breaks_clause, d.coarse, h.coarse, breaks,
                around.marker(d), after);
        }
    }

    const auto left_of_h = around.part(h.token, -1);
    const auto right_of_h = around.part(h.token, 1);
    const auto left_of_d = around.part(d.token, -1);
    const auto right_of_d = around.part(d.token, 1);
    add(hashes, inner_context, d.coarse, h.coarse,
        after ? right_of_d : left_of_d, after ? left_of_h : right_of_h, after);
    add(hashes, outer_context, d.coarse, h.coarse,
        after ? left_of_d : right_of_d, after ? right_of_h : left_of_h, after);
    add(hashes, head_left_dependent_right, d.coarse, h.coarse, left_of_d,
        after);
    add(hashes, head_left_dependent_right, d.coarse, h.coarse, right_of_d,
        after, true);
    add(hashes, head_right_dependent_left, d.coarse, h.coarse, left_of_h,
        after);
    add(hashes, head_right_dependent_left, d.coarse, h.coarse, right_of_h,
        after, true);

    if (const auto *preposition = around.preposition(d);
        preposition != nullptr) {
        const bool inside = !after && h.token > preposition->token;
        add(hashes, dependent_preposition, d.part, h.coarse, preposition->lemma,
            inside);
        add(hashes, preposition_head_lemma, preposition->lemma, h.lemma,
            inside);
    } else {
        add(hashes, dependent_preposition, d.coarse, h.coarse, after);
    }
    if (is_predicate(d)) {
        add(hashes, clause_marker, d.coarse, h.coarse, around.marker(d), after);
    }
    if (d.opens_clause) {
        add(hashes, marker_target, d.lemma, h.coarse, std::min(finite, 2UZ),
            after);
    }
}

void label_features(const Surroundings &around, const Node &dependent,
                    const Node &head, Hashes &hashes) {
    using enum Feature;
    hashes.clear();
    const auto &d = dependent;
    const auto &h = head;
    const bool after = h.token > d.token;
    const auto agrees = agreement_of(d, h);
    const auto *preposition = around.preposition(d);
    const auto preposition_lemma =
        preposition == nullptr ? 0U : preposition->lemma;
    add(hashes, label_bias);
    add(hashes, label_coarse, d.coarse, h.coarse);
    add(hashes, label_coarse, d.coarse, h.part, after);
    add(hashes, label_coarse, d.coarse);
    add(hashes, label_tag, d.tag, h.part);
    add(hashes, label_dependent_lemma, d.lemma);
    add(hashes, label_dependent_lemma, d.lemma, h.part);
    add(hashes, label_head_lemma, h.lemma, d.coarse);
    add(hashes, label_direction, d.part, h.part, after,
        bucket(after ? h.token - d.token : d.token - h.token));
    add(hashes, label_agreement, d.part, h.part, agrees, after);
    add(hashes, label_agreement, d.coarse, h.coarse, agrees);
    add(hashes, label_preposition, d.coarse, h.part, preposition_lemma);
    add(hashes, label_government, d.coarse, h.source->verb_kind,
        h.source->features.voice, preposition != nullptr);
    add(hashes, label_marker, d.coarse, h.coarse,
        is_predicate(d) ? around.marker(d) : outside);
    add(hashes, label_marker, d.coarse, h.coarse, around.part(d.token, -1),
        after);
    const auto breaks = around.punctuated()
                            ? around.breaks(std::min(d.token, h.token),
                                            std::max(d.token, h.token))
                            : 0U;
    if (breaks != 0U) {
        add(hashes, label_breaks, d.coarse, h.coarse, breaks, after);
        add(hashes, label_breaks, d.part, h.part, breaks, around.edges(d.token),
            after);
    }
}

[[nodiscard]] std::vector<Node>
make_context(const crf::Sentence &sentence,
             const std::vector<std::size_t> &choice) {
    std::vector<Node> nodes;
    nodes.reserve(sentence.size());
    for (std::size_t token = 0; token < sentence.size(); ++token) {
        nodes.push_back(
            make_node(sentence[token].candidates.at(choice.at(token)), token));
    }
    return nodes;
}

// Turns scores into log probabilities in place; ignores -infinity.
void normalize_row(std::vector<double> &row) {
    const auto high = std::ranges::max(row);
    double total{};
    for (const auto value : row) {
        total += std::exp(value - high);
    }
    const auto partition = high + std::log(total);
    for (auto &value : row) {
        value -= partition;
    }
}

class Trainer final {
  public:
    explicit Trainer(const TrainingOptions &options)
        : options_{options}, weights_(1ULL << key_bits),
          squares_(1ULL << key_bits, 1.0e-6F) {}

    [[nodiscard]] double score(const Hashes &hashes) const {
        double total{};
        for (const auto hash : hashes) {
            total += static_cast<double>(weights_[key_of(hash)]);
        }
        return total;
    }

    [[nodiscard]] double score(const Hashes &hashes,
                               const std::size_t label) const {
        double total{};
        for (const auto hash : hashes) {
            total += static_cast<double>(weights_[label_key(hash, label)]);
        }
        return total;
    }

    void push(const std::uint32_t key, const double delta) {
        gradient_[key] += delta;
    }

    void step() {
        for (const auto &[key, raw] : gradient_) {
            const auto delta =
                raw - options_.l2 * static_cast<double>(weights_[key]);
            squares_[key] += static_cast<float>(delta * delta);
            weights_[key] += static_cast<float>(
                options_.learning_rate * delta /
                std::sqrt(static_cast<double>(squares_[key])));
        }
        gradient_.clear();
    }

    [[nodiscard]] hashing::Weights finish() const {
        return hashing::Weights::quantize(std::span<const float>{weights_},
                                          key_bits, options_.minimum_weight);
    }

  private:
    const TrainingOptions &options_;
    std::vector<float> weights_;
    std::vector<float> squares_;
    std::unordered_map<std::uint32_t, double> gradient_;
};

void train_heads(Trainer &trainer, const Surroundings &around,
                 const std::vector<GoldArc> &gold,
                 std::vector<Hashes> &features) {
    constexpr double negligible{1.0e-4};
    const auto &nodes = around.context;
    const auto root = nodes.size();
    features.resize(root + 1U);
    for (std::size_t dependent = 0; dependent < root; ++dependent) {
        if (!gold[dependent].known) {
            continue;
        }
        std::vector<double> row(root + 1U, impossible);
        for (std::size_t head = 0; head <= root; ++head) {
            if (head != dependent) {
                arc_features(around, nodes[dependent],
                             head == root ? nullptr : &nodes[head],
                             features[head]);
                row[head] = trainer.score(features[head]);
            }
        }
        normalize_row(row);
        const auto correct = gold[dependent].head.value_or(root);
        for (std::size_t head = 0; head <= root; ++head) {
            const auto delta =
                (head == correct ? 1.0 : 0.0) - std::exp(row[head]);
            if (head == dependent || std::abs(delta) < negligible) {
                continue;
            }
            for (const auto hash : features[head]) {
                trainer.push(key_of(hash), delta);
            }
        }
    }
}

void train_labels(Trainer &trainer, const Surroundings &around,
                  const std::vector<GoldArc> &gold,
                  const std::map<std::string, std::size_t> &labels) {
    constexpr double negligible{1.0e-3};
    const auto &nodes = around.context;
    Hashes hashes;
    for (std::size_t dependent = 0; dependent < nodes.size(); ++dependent) {
        const auto &arc = gold[dependent];
        if (!arc.known || !arc.head) {
            continue; // the root relation is fixed
        }
        label_features(around, nodes[dependent], nodes[*arc.head], hashes);
        std::vector<double> row;
        row.reserve(labels.size());
        for (std::size_t label = 0; label < labels.size(); ++label) {
            row.push_back(trainer.score(hashes, label));
        }
        normalize_row(row);
        const auto correct = labels.at(arc.label);
        for (std::size_t label = 0; label < labels.size(); ++label) {
            const auto delta =
                (label == correct ? 1.0 : 0.0) - std::exp(row[label]);
            if (std::abs(delta) < negligible) {
                continue;
            }
            for (const auto hash : hashes) {
                trainer.push(label_key(hash, label), delta);
            }
        }
    }
}

} // namespace

Model::Model() : weights_{key_bits} {}

Model Model::train(const std::span<const Example> examples,
                   const TrainingOptions &options) {
    std::map<std::string, std::size_t> labels;
    for (const auto &example : examples) {
        if (example.choice.size() != example.sentence.size() ||
            example.gold.size() != example.sentence.size()) {
            throw std::invalid_argument{"arc example is not aligned"};
        }
        for (std::size_t token = 0; token < example.gold.size(); ++token) {
            const auto &arc = example.gold[token];
            if (arc.known && arc.head) {
                if (*arc.head >= example.sentence.size() ||
                    *arc.head == token) {
                    throw std::invalid_argument{"arc example has a bad head"};
                }
                labels.emplace(arc.label, 0U);
            }
        }
    }
    if (labels.empty()) {
        throw std::invalid_argument{"no annotated arcs to train on"};
    }
    Model model;
    for (auto &[name, index] : labels) {
        index = model.labels_.size();
        model.labels_.push_back(name);
    }
    Trainer trainer{options};
    std::vector<std::size_t> order(examples.size());
    std::iota(order.begin(), order.end(), 0U);
    std::mt19937 random{options.seed};
    std::vector<Hashes> features;
    for (std::size_t epoch = 0; epoch < options.epochs; ++epoch) {
        // std::shuffle is implementation-defined; keep runs portable.
        for (std::size_t left = order.size(); left > 1U; --left) {
            std::swap(order[left - 1U], order[random() % left]);
        }
        for (const auto index : order) {
            const auto &example = examples[index];
            const auto nodes = make_context(example.sentence, example.choice);
            const Surroundings around{nodes, example.sentence};
            train_heads(trainer, around, example.gold, features);
            train_labels(trainer, around, example.gold, labels);
            trainer.step();
        }
    }
    model.weights_ = trainer.finish();
    return model;
}

void Model::save(const std::filesystem::path &path) const {
    const auto [keys, weights] = weights_.pack();
    const nlohmann::json document{
        {"schema", model_schema},
        {"schemaVersion", 1U},
        {"featureVersion", feature_version},
        {"provenance", provenance_},
        {"labels", labels_},
        {"keys", keys},
        {"weights", weights},
    };
    std::ofstream output{path};
    output << document << '\n';
    if (!output) {
        throw std::runtime_error{"cannot write arc model: " + path.string()};
    }
}

Model Model::load(const std::filesystem::path &path) {
    std::ifstream input{path};
    if (!input) {
        throw std::runtime_error{"cannot open arc model: " + path.string()};
    }
    const auto document = nlohmann::json::parse(input);
    if (document.at("schema") != model_schema ||
        document.at("schemaVersion") != 1U ||
        document.at("featureVersion") != feature_version) {
        throw std::runtime_error{"incompatible arc model: " + path.string()};
    }
    Model model;
    model.labels_ = document.at("labels").get<std::vector<std::string>>();
    model.provenance_ =
        document.at("provenance").get<std::vector<std::string>>();
    model.weights_ = hashing::Weights::unpack(
        document.at("keys").get<std::vector<std::uint32_t>>(),
        document.at("weights").get<std::vector<std::int8_t>>(), key_bits);
    if (model.labels_.empty()) {
        throw std::runtime_error{"corrupt arc model: " + path.string()};
    }
    return model;
}

Scorer::Scorer(const Model &model, crf::Sentence sentence,
               const std::vector<std::size_t> &context)
    : model_{model}, sentence_{std::move(sentence)} {
    for (std::size_t token = 0; token < sentence_.size(); ++token) {
        offsets_.push_back(nodes_.size());
        for (const auto &candidate : sentence_[token].candidates) {
            nodes_.push_back(make_node(candidate, token));
        }
    }
    context_ = make_context(sentence_, context);
    const auto slots = nodes_.size() * (nodes_.size() + 1U);
    scores_.assign(slots, std::numeric_limits<double>::quiet_NaN());
    names_.assign(slots, 0U);
}

Scorer::~Scorer() = default;

std::size_t Scorer::slot(const std::size_t dependent_node,
                         const std::size_t head_node) const noexcept {
    return dependent_node * (nodes_.size() + 1U) + head_node;
}

std::vector<std::vector<double>>
Scorer::log_probabilities(const std::span<const std::size_t> choice) {
    const Surroundings around{context_, sentence_};
    const auto root = sentence_.size();
    std::vector<std::vector<double>> result(root);
    Hashes hashes;
    for (std::size_t dependent = 0; dependent < root; ++dependent) {
        const auto dependent_node = offsets_[dependent] + choice[dependent];
        auto &row = result[dependent];
        row.assign(root + 1U, impossible);
        for (std::size_t head = 0; head <= root; ++head) {
            if (head == dependent) {
                continue;
            }
            const auto head_node =
                head == root ? nodes_.size() : offsets_[head] + choice[head];
            auto &score = scores_[slot(dependent_node, head_node)];
            if (std::isnan(score)) {
                arc_features(around, nodes_[dependent_node],
                             head == root ? nullptr : &nodes_[head_node],
                             hashes);
                score = 0.0;
                for (const auto hash : hashes) {
                    score += model_.weights_[key_of(hash)];
                }
            }
            row[head] = score;
        }
        normalize_row(row);
    }
    return result;
}

std::string_view Scorer::label(const std::span<const std::size_t> choice,
                               const std::size_t dependent,
                               const std::optional<std::size_t> head) {
    if (!head) {
        return "root";
    }
    const auto dependent_node = offsets_[dependent] + choice[dependent];
    const auto head_node = offsets_[*head] + choice[*head];
    auto &name = names_[slot(dependent_node, head_node)];
    if (name == 0U) {
        Hashes hashes;
        label_features(Surroundings{context_, sentence_},
                       nodes_[dependent_node], nodes_[head_node], hashes);
        double best{impossible};
        for (std::size_t label = 0; label < model_.labels_.size(); ++label) {
            double score{};
            for (const auto hash : hashes) {
                score += model_.weights_[label_key(hash, label)];
            }
            if (score > best) {
                best = score;
                name = static_cast<std::uint32_t>(label + 1U);
            }
        }
    }
    return model_.labels_[name - 1U];
}

} // namespace parsers::arcs
