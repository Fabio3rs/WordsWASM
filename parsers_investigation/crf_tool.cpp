#include "arc_model.hpp"
#include "crf_training.hpp"
#include "parser.hpp"
#include "sieve/ranking.hpp"
#include "sieve/reading_lattice.hpp"
#include "treebank.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

// Trains, evaluates and applies the lattice CRF. Treebanks and the models
// derived from them stay outside the repository: see PROVENANCE.md.

namespace {

using parsers::crf::Example;
using parsers::crf::Model;
using parsers::treebank::GoldSentence;

constexpr std::string_view usage{
    R"(usage:
  parsers_crf train    --model OUT --conllu FILE [--conllu FILE ...]
                       [--exclude FILE ...] [--grammar-only] [--epochs N]
                       [--limit N] [--arcs OUT]
  parsers_crf calibrate --model FILE --conllu FILE [--conllu FILE ...]
                       [--network FILE]
  parsers_crf lattices --out FILE --conllu FILE [--conllu FILE ...]
                       [--exclude FILE ...] [--fragments SEED] [--window N]
  parsers_crf evaluate --model FILE --conllu FILE [--conllu FILE ...]
                       [--arcs FILE] [--strip-punctuation] [--pipeline] [--by-source] [--limit N]
                       [--window N] [--network FILE]
  parsers_crf sieve    --model FILE --text 'Latin text' [--keep RATIO]
                       [--network FILE]

calibrate fits how certain the model claims to be on held-out text and stores
the result in the model; the readings keep their order. With --network it
instead fits how much the CRF and the network count, and stores that in the
network. lattices writes the examples train_network.py learns from.

common options: --database FILE  --dataset-id ID  --jobs N
  --exclude       drop training sentences that also occur in FILE
  --grammar-only  no lemma or word-form features (smaller, more portable)
  --limit         deterministic random sample of N sentences
  --arcs          dependency arc model, trained and used on top of the CRF
  --strip-punctuation  read the treebank as unpunctuated text
  --network       network from train_network.py, used next to the CRF
  --fragments     write one random piece of 1 to 3 words per sentence instead
  --window        cut the sentences into pieces of N words, as typed queries
  --pipeline      also run dependency-mst with and without the model
  --keep          drop candidates below RATIO x the token's best (0.01)
)"};

struct Options final {
    std::string command;
    std::filesystem::path database{PARSERS_INVESTIGATION_WWDB_PATH};
    std::string dataset_id{PARSERS_INVESTIGATION_DATASET_ID};
    std::filesystem::path model;
    std::filesystem::path arcs;
    std::filesystem::path network;
    std::filesystem::path out;
    std::uint32_t fragments{}; // seed; zero: none
    std::vector<std::filesystem::path> treebanks;
    std::vector<std::filesystem::path> excluded;
    std::string text;
    std::size_t limit{};
    std::size_t window{}; // zero: whole sentences
    std::size_t jobs{std::max(1U, std::thread::hardware_concurrency() / 2U)};
    double keep{0.01};
    bool pipeline{};
    bool by_source{};
    bool strip{};
    parsers::crf::TrainingOptions training;
};

template <typename T>
[[nodiscard]] T parse_number(const std::string_view text) {
    T value{};
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::invalid_argument{"invalid number: " + std::string{text}};
    }
    return value;
}

[[nodiscard]] Options parse_options(const std::vector<std::string_view> &args) {
    Options options;
    if (args.empty()) {
        throw std::invalid_argument{"missing command"};
    }
    options.command = args.front();
    if (options.command != "train" && options.command != "calibrate" &&
        options.command != "lattices" && options.command != "evaluate" &&
        options.command != "sieve") {
        throw std::invalid_argument{"unknown command: " + options.command};
    }
    for (std::size_t index = 1U; index < args.size(); ++index) {
        const auto name = args[index];
        const auto value = [&] {
            if (index + 1U >= args.size()) {
                throw std::invalid_argument{"missing value for " +
                                            std::string{name}};
            }
            return args[++index];
        };
        if (name == "--database") {
            options.database = value();
        } else if (name == "--dataset-id") {
            options.dataset_id = value();
        } else if (name == "--model") {
            options.model = value();
        } else if (name == "--arcs") {
            options.arcs = value();
        } else if (name == "--network") {
            options.network = value();
        } else if (name == "--out") {
            options.out = value();
        } else if (name == "--fragments") {
            options.fragments = parse_number<std::uint32_t>(value());
        } else if (name == "--conllu") {
            options.treebanks.emplace_back(value());
        } else if (name == "--exclude") {
            options.excluded.emplace_back(value());
        } else if (name == "--text") {
            options.text = value();
        } else if (name == "--limit") {
            options.limit = parse_number<std::size_t>(value());
        } else if (name == "--window") {
            options.window = parse_number<std::size_t>(value());
        } else if (name == "--jobs") {
            options.jobs = std::max(1UZ, parse_number<std::size_t>(value()));
        } else if (name == "--epochs") {
            options.training.epochs = parse_number<std::size_t>(value());
        } else if (name == "--keep") {
            options.keep = parse_number<double>(value());
        } else if (name == "--grammar-only") {
            options.training.lexical = false;
        } else if (name == "--pipeline") {
            options.pipeline = true;
        } else if (name == "--strip-punctuation") {
            options.strip = true;
        } else if (name == "--by-source") {
            options.by_source = true;
        } else {
            throw std::invalid_argument{"unknown option: " + std::string{name}};
        }
    }
    const bool writes_lattices = options.command == "lattices";
    if (writes_lattices ? options.out.empty() : options.model.empty()) {
        throw std::invalid_argument{writes_lattices ? "--out is required"
                                                    : "--model is required"};
    }
    if (options.command == "sieve" ? options.text.empty()
                                   : options.treebanks.empty()) {
        throw std::invalid_argument{options.command == "sieve"
                                        ? "--text is required"
                                        : "--conllu is required"};
    }
    return options;
}

[[nodiscard]] std::string sentence_key(const GoldSentence &sentence) {
    std::string key;
    for (const auto &token : sentence.tokens) {
        key += parsers::crf::normalize(token.form) + ' ';
    }
    return key;
}

[[nodiscard]] std::vector<GoldSentence> load_gold(const Options &options) {
    std::unordered_set<std::string> excluded;
    for (const auto &path : options.excluded) {
        for (const auto &sentence :
             parsers::treebank::load_conllu(path).sentences) {
            excluded.insert(sentence_key(sentence));
        }
    }
    std::vector<GoldSentence> result;
    for (const auto &path : options.treebanks) {
        auto imported = parsers::treebank::load_conllu(path);
        const auto total = imported.sentences.size();
        std::erase_if(imported.sentences, [&](const GoldSentence &sentence) {
            return excluded.contains(sentence_key(sentence));
        });
        std::cerr << std::format(
            "{}: {} sentences, {} excluded, {} skipped by length, {} by "
            "symbols\n",
            path.filename().string(), imported.sentences.size(),
            total - imported.sentences.size(), imported.skipped_length,
            imported.skipped_symbols);
        std::ranges::move(imported.sentences, std::back_inserter(result));
    }
    if (options.strip) {
        for (auto &sentence : result) {
            sentence.text = parsers::treebank::plain_text(sentence);
        }
    }
    if (options.limit != 0U && options.limit < result.size()) {
        std::mt19937 random{options.training.seed};
        for (std::size_t index = 0; index < options.limit; ++index) {
            std::swap(result[index],
                      result[index + random() % (result.size() - index)]);
        }
        result.resize(options.limit);
    }
    return result;
}

[[nodiscard]] std::vector<GoldSentence>
cut_windows(const std::vector<GoldSentence> &gold, const std::size_t length) {
    std::vector<GoldSentence> result;
    for (const auto &sentence : gold) {
        for (std::size_t first = 0; first + length <= sentence.tokens.size();
             first += length) {
            result.push_back(
                parsers::treebank::fragment(sentence, first, length));
        }
    }
    return result;
}

// One short piece per sentence. People also look up single words and phrases,
// and a model that saw only sentences misreads the edges of a phrase as the
// edges of a sentence.
[[nodiscard]] std::vector<GoldSentence>
training_fragments(const std::vector<GoldSentence> &gold,
                   const std::uint32_t seed) {
    constexpr std::size_t longest{3U};
    std::mt19937 random{seed};
    std::vector<GoldSentence> result;
    for (const auto &sentence : gold) {
        const std::size_t length = 1U + random() % longest;
        if (length < sentence.tokens.size()) {
            const std::size_t first =
                random() % (sentence.tokens.size() - length + 1U);
            result.push_back(
                parsers::treebank::fragment(sentence, first, length));
        }
    }
    return result;
}

// Runs `work(index)` for every index; each index writes only its own slot.
template <typename Work>
void parallel_for(const std::size_t count, const std::size_t jobs,
                  const Work &work) {
    std::atomic<std::size_t> next{};
    std::vector<std::exception_ptr> errors(jobs);
    {
        std::vector<std::jthread> threads;
        for (std::size_t job = 0; job < jobs; ++job) {
            threads.emplace_back([&, job] {
                try {
                    for (auto index = next++; index < count; index = next++) {
                        work(index);
                    }
                } catch (...) {
                    errors[job] = std::current_exception();
                    next = count;
                }
            });
        }
    }
    for (const auto &error : errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
}

[[nodiscard]] std::vector<Example>
build_examples(const words::Engine &engine,
               const std::vector<GoldSentence> &gold, const std::size_t jobs) {
    std::vector<Example> examples(gold.size());
    parallel_for(gold.size(), jobs, [&](const std::size_t index) {
        auto &example = examples[index];
        example.sentence =
            parsers::crf::make_sentence(engine, gold[index].text);
        if (example.sentence.size() != gold[index].tokens.size()) {
            throw std::runtime_error{"tokenization mismatch in " +
                                     gold[index].id};
        }
        for (std::size_t token = 0; token < example.sentence.size(); ++token) {
            example.gold.push_back(parsers::treebank::align(
                gold[index].tokens[token], example.sentence[token].candidates));
        }
    });
    return examples;
}

[[nodiscard]] std::optional<parsers::neural::Network>
load_network(const std::filesystem::path &path) {
    if (path.empty()) {
        return std::nullopt;
    }
    auto network =
        parsers::neural::Network::from_bytes(parsers::crf::read_bytes(path));
    if (!network) {
        throw std::runtime_error{
            "cannot load network " + path.string() + ": " +
            std::string{parsers::crf::describe(network.error())}};
    }
    return std::move(*network);
}

// Little-endian arrays: five 64-bit counts (sentences, tokens, candidates,
// slots per word, fields per candidate); first token of each sentence and first
// candidate of each token, each with a final total (64-bit); then per token
// whether it is annotated (8-bit) and its slots (16-bit), and per candidate its
// fields (8-bit), slots (16-bit) and whether it is right (8-bit).
void write_lattices(const Options &options, const words::Engine &engine) {
    static_assert(std::endian::native == std::endian::little);
    auto gold = load_gold(options);
    if (options.fragments != 0U) {
        gold = training_fragments(gold, options.fragments);
    }
    if (options.window != 0U) {
        gold = cut_windows(gold, options.window);
    }
    const auto examples = build_examples(engine, gold, options.jobs);
    std::vector<std::uint64_t> sentences{0U};
    std::vector<std::uint64_t> tokens{0U};
    std::vector<std::uint8_t> annotated;
    std::vector<std::uint16_t> forms;
    std::vector<std::uint8_t> fields;
    std::vector<std::uint16_t> lemmas;
    std::vector<std::uint8_t> right;
    for (const auto &example : examples) {
        const auto inputs = parsers::neural::make_inputs(
            example.sentence, parsers::neural::default_buckets);
        for (std::size_t token = 0; token < inputs.size(); ++token) {
            const auto &flags = example.gold[token];
            annotated.push_back(flags.empty() ? 0U : 1U);
            std::ranges::copy(inputs[token].form, std::back_inserter(forms));
            for (std::size_t index = 0; index < inputs[token].candidates.size();
                 ++index) {
                const auto &candidate = inputs[token].candidates[index];
                std::ranges::copy(candidate.fields, std::back_inserter(fields));
                std::ranges::copy(candidate.lemma, std::back_inserter(lemmas));
                right.push_back(!flags.empty() && flags[index] ? 1U : 0U);
            }
            tokens.push_back(right.size());
        }
        sentences.push_back(annotated.size());
    }
    std::ofstream output{options.out, std::ios::binary};
    const auto write = [&](const auto &values) {
        for (const auto byte : std::as_bytes(std::span{values})) {
            output.put(std::to_integer<char>(byte));
        }
    };
    write(std::array<std::uint64_t, 5>{
        examples.size(), annotated.size(), right.size(),
        parsers::neural::slot_count, parsers::neural::field_count});
    write(sentences);
    write(tokens);
    write(annotated);
    write(forms);
    write(fields);
    write(lemmas);
    write(right);
    output.close();
    if (!output) {
        throw std::runtime_error{"cannot write " + options.out.string()};
    }
    std::cout << std::format("{} sentences, {} words, {} readings -> {}\n",
                             examples.size(), annotated.size(), right.size(),
                             options.out.string());
}

struct Accuracy final {
    std::uint64_t correct{};
    std::uint64_t whole{};

    void add(const Example &example, const std::vector<std::size_t> &choice,
             const bool complete) {
        bool all{!choice.empty()};
        for (std::size_t token = 0; token < example.gold.size(); ++token) {
            if (example.gold[token].empty()) {
                continue;
            }
            const bool right =
                !choice.empty() && example.gold[token].at(choice[token]);
            correct += right ? 1U : 0U;
            all = all && right;
        }
        whole += complete && all ? 1U : 0U;
    }
};

struct Sieve final {
    double ratio{};
    std::uint64_t kept{};
    std::uint64_t gold{};
    std::uint64_t whole{};
};

// How far the claimed certainty of the best readings is from their accuracy.
class Calibration final {
  public:
    void add(const std::vector<double> &marginals,
             const std::vector<bool> &gold) {
        const auto best = static_cast<std::size_t>(std::ranges::distance(
            marginals.begin(), std::ranges::max_element(marginals)));
        double right{};
        for (std::size_t index = 0; index < gold.size(); ++index) {
            right += gold[index] ? marginals[index] : 0.0;
        }
        constexpr double floor{1.0e-9};
        loss_ -= std::log(std::max(right, floor));
        auto &bin = bins_.at(
            std::min(bins_.size() - 1U,
                     static_cast<std::size_t>(
                         marginals[best] * static_cast<double>(bins_.size()))));
        bin.claimed += marginals[best];
        bin.correct += gold[best] ? 1.0 : 0.0;
        count_ += 1.0;
    }
    [[nodiscard]] double loss() const { return loss_ / std::max(1.0, count_); }
    [[nodiscard]] double error() const {
        double total{};
        for (const auto &bin : bins_) {
            total += std::abs(bin.claimed - bin.correct);
        }
        return 100.0 * total / std::max(1.0, count_);
    }

  private:
    struct Bin final {
        double claimed{};
        double correct{};
    };
    std::array<Bin, 10> bins_{};
    double loss_{};
    double count_{};
};

struct Parse final {
    std::vector<std::size_t> choice;
    std::vector<parsers::Relation> relations;
};

// Counts every token with an annotated head, whether or not its reading is in
// the lattice. A sentence without a tree gets no credit.
struct Attachment final {
    std::uint64_t total{};
    std::uint64_t head{};
    std::uint64_t labelled{};

    void add(const GoldSentence &gold, const Parse &parse) {
        for (std::size_t token = 0; token < gold.tokens.size(); ++token) {
            const auto &arc = gold.tokens[token].arc;
            if (!arc.known) {
                continue;
            }
            ++total;
            const auto found = std::ranges::find(parse.relations, token,
                                                 &parsers::Relation::dependent);
            if (found != parse.relations.end() && found->head == arc.head) {
                ++head;
                labelled += found->label == arc.label ? 1U : 0U;
            }
        }
    }
};

struct Report final {
    std::uint64_t tokens{};
    std::uint64_t graded{};
    std::uint64_t sentences{};
    std::uint64_t complete{};
    std::uint64_t candidates{};
    Calibration calibration;
    std::map<std::string, Accuracy> systems;
    std::map<std::string, Attachment> trees;
    std::array<Sieve, 4> sieves{
        {{.ratio = 0.001}, {.ratio = 0.01}, {.ratio = 0.03}, {.ratio = 0.1}}};
};

struct Prediction final {
    parsers::crf::Posterior posterior;
    std::map<std::string, Parse> parses; // by system name
};

[[nodiscard]] double percent(const std::uint64_t part,
                             const std::uint64_t total) {
    return total == 0U
               ? 0.0
               : 100.0 * static_cast<double>(part) / static_cast<double>(total);
}

[[nodiscard]] std::vector<std::size_t>
manual_choice(const parsers::crf::Sentence &sentence) {
    std::vector<std::size_t> choice;
    for (const auto &token : sentence) {
        choice.push_back(static_cast<std::size_t>(std::ranges::distance(
            token.candidates.begin(),
            std::ranges::max_element(token.candidates, {},
                                     &parsers::crf::Candidate::manual_score))));
    }
    return choice;
}

void add_to_report(Report &report, const Example &example,
                   const Prediction &prediction, const GoldSentence &gold) {
    const bool complete =
        std::ranges::none_of(example.gold, &std::vector<bool>::empty);
    ++report.sentences;
    report.complete += complete ? 1U : 0U;
    report.tokens += example.gold.size();
    report.graded += static_cast<std::uint64_t>(
        std::ranges::count_if(example.gold, [](const std::vector<bool> &row) {
            return !row.empty();
        }));
    report.systems["1 frequency only"].add(
        example, manual_choice(example.sentence), complete);
    report.systems["2 crf"].add(example, prediction.posterior.best, complete);
    for (const auto &[system, parse] : prediction.parses) {
        report.systems[system].add(example, parse.choice, complete);
        report.trees[system].add(gold, parse);
    }
    for (const auto &token : example.sentence) {
        report.candidates += token.candidates.size();
    }
    for (std::size_t token = 0; token < example.gold.size(); ++token) {
        if (!example.gold[token].empty()) {
            report.calibration.add(prediction.posterior.marginals[token],
                                   example.gold[token]);
        }
    }
    for (auto &sieve : report.sieves) {
        bool intact{true};
        for (std::size_t token = 0; token < example.gold.size(); ++token) {
            const auto &marginals = prediction.posterior.marginals[token];
            const auto cutoff = sieve.ratio * std::ranges::max(marginals);
            bool survives{};
            for (std::size_t index = 0; index < marginals.size(); ++index) {
                if (marginals[index] >= cutoff) {
                    ++sieve.kept;
                    survives = survives || (!example.gold[token].empty() &&
                                            example.gold[token][index]);
                }
            }
            if (!example.gold[token].empty()) {
                sieve.gold += survives ? 1U : 0U;
                intact = intact && survives;
            }
        }
        sieve.whole += complete && intact ? 1U : 0U;
    }
}

void print_report(const std::string_view name, const Report &report) {
    std::cout << std::format("{}\n  sentences {} (fully annotated {}), tokens "
                             "{}, with gold in the lattice {} ({:.1f}%)\n",
                             name, report.sentences, report.complete,
                             report.tokens, report.graded,
                             percent(report.graded, report.tokens));
    for (const auto &[system, accuracy] : report.systems) {
        std::cout << std::format(
            "  {:<18} tokens {:5.1f}%  whole sentences {:5.1f}%\n",
            system.substr(2U), percent(accuracy.correct, report.graded),
            percent(accuracy.whole, report.complete));
    }
    for (const auto &[parser, attachment] : report.trees) {
        std::cout << std::format(
            "  {:<18} UAS    {:5.1f}%  LAS             {:5.1f}%\n",
            parser.substr(2U), percent(attachment.head, attachment.total),
            percent(attachment.labelled, attachment.total));
    }
    std::cout << std::format("  calibration error  {:.1f}%  log loss {:.3f}\n",
                             report.calibration.error(),
                             report.calibration.loss());
    const auto per_token = [&](const std::uint64_t count) {
        return static_cast<double>(count) /
               static_cast<double>(std::max<std::uint64_t>(1U, report.tokens));
    };
    std::cout << std::format("  sieve off          candidates/token {:.2f}\n",
                             per_token(report.candidates));
    for (const auto &sieve : report.sieves) {
        std::cout << std::format(
            "  sieve keep {:<7} candidates/token {:.2f}  gold kept {:.2f}%  "
            "sentences intact {:.1f}%\n",
            sieve.ratio, per_token(sieve.kept),
            percent(sieve.gold, report.graded),
            percent(sieve.whole, report.complete));
    }
}

// The arc model learns on the CRF's own readings, as it will find them in use.
// Gold readings and cross-validated ones scored the same on development data.
[[nodiscard]] std::vector<parsers::arcs::Example>
build_arc_examples(const Model &model, const std::vector<GoldSentence> &gold,
                   std::vector<Example> examples, const std::size_t jobs) {
    std::vector<parsers::arcs::Example> result(examples.size());
    parallel_for(examples.size(), jobs, [&](const std::size_t index) {
        auto &target = result[index];
        target.sentence = std::move(examples[index].sentence);
        target.choice = model.infer(target.sentence).best;
        for (const auto &token : gold[index].tokens) {
            target.gold.push_back(token.arc);
        }
    });
    return result;
}

void train(const Options &options, const words::Engine &engine) {
    const auto gold = load_gold(options);
    auto examples = build_examples(engine, gold, options.jobs);
    const auto whole = examples.size();
    std::ranges::move(
        build_examples(engine, training_fragments(gold, options.training.seed),
                       options.jobs),
        std::back_inserter(examples));
    auto model = parsers::crf::train(examples, options.training);
    examples.resize(whole);
    std::vector<std::string> provenance;
    for (const auto &path : options.treebanks) {
        provenance.push_back(path.filename().string());
    }
    model.set_provenance(provenance);
    parsers::crf::save(model, options.model);
    std::cout << std::format("trained on {} sentences: {} weights -> {}\n",
                             examples.size(), model.weight_count(),
                             options.model.string());
    if (options.arcs.empty()) {
        return;
    }
    const auto arc_examples =
        build_arc_examples(model, gold, std::move(examples), options.jobs);
    auto arc_model = parsers::arcs::Model::train(arc_examples, {});
    arc_model.set_provenance(std::move(provenance));
    arc_model.save(options.arcs);
    std::cout << std::format("arc model: {} weights -> {}\n",
                             arc_model.weight_count(), options.arcs.string());
}

void calibrate(const Options &options, const words::Engine &engine) {
    auto model = parsers::crf::load(options.model);
    const auto examples =
        build_examples(engine, load_gold(options), options.jobs);
    constexpr std::size_t steps{41U};
    const auto temperature = [](const std::size_t step) {
        return 0.5 + 0.05 * static_cast<double>(step);
    };
    std::vector<Calibration> results(steps);
    parallel_for(steps, options.jobs, [&](const std::size_t step) {
        auto candidate = model;
        candidate.set_temperature(temperature(step));
        for (const auto &example : examples) {
            const auto posterior = candidate.infer(example.sentence);
            for (std::size_t token = 0; token < example.gold.size(); ++token) {
                if (!example.gold[token].empty()) {
                    results[step].add(posterior.marginals[token],
                                      example.gold[token]);
                }
            }
        }
    });
    const auto best = static_cast<std::size_t>(std::ranges::distance(
        results.begin(),
        std::ranges::min_element(results, {}, &Calibration::loss)));
    constexpr std::size_t neutral{10U}; // temperature 1
    model.set_temperature(temperature(best));
    parsers::crf::save(model, options.model);
    std::cout << std::format(
        "temperature {:.2f}: calibration error {:.1f}% -> {:.1f}%, log loss "
        "{:.3f} -> {:.3f}\n",
        model.temperature(), results[neutral].error(), results[best].error(),
        results[neutral].loss(), results[best].loss());
}

// Fits how much each model counts, with the CRF's own temperature kept.
void calibrate_mixture(const Options &options, const words::Engine &engine) {
    const auto model = parsers::crf::load(options.model);
    const auto network = load_network(options.network);
    const auto examples =
        build_examples(engine, load_gold(options), options.jobs);
    std::vector<std::vector<std::vector<double>>> opinions(examples.size());
    parallel_for(examples.size(), options.jobs, [&](const std::size_t index) {
        opinions[index] = network->log_probabilities(examples[index].sentence);
    });
    constexpr std::size_t steps{12U}; // 0.1, 0.2 ... 1.2 of each
    const auto mixture = [](const std::size_t step) {
        return parsers::neural::Mixture{
            .morphology =
                static_cast<std::uint16_t>(100U * (step / steps + 1U)),
            .network = static_cast<std::uint16_t>(100U * (step % steps + 1U))};
    };
    std::vector<Calibration> results(steps * steps);
    parallel_for(results.size(), options.jobs, [&](const std::size_t step) {
        for (std::size_t index = 0; index < examples.size(); ++index) {
            const auto &example = examples[index];
            parsers::crf::Evidence evidence{
                .own_weight = mixture(step).morphology / 1000.0,
                .scores = opinions[index]};
            for (auto &token : evidence.scores) {
                for (auto &score : token) {
                    score *= mixture(step).network / 1000.0;
                }
            }
            const auto posterior = model.infer(example.sentence, &evidence);
            for (std::size_t token = 0; token < example.gold.size(); ++token) {
                if (!example.gold[token].empty()) {
                    results[step].add(posterior.marginals[token],
                                      example.gold[token]);
                }
            }
        }
    });
    const auto best = static_cast<std::size_t>(std::ranges::distance(
        results.begin(),
        std::ranges::min_element(results, {}, &Calibration::loss)));
    auto image = parsers::crf::read_bytes(options.network);
    parsers::neural::write_mixture(image, mixture(best));
    parsers::crf::write_bytes(image, options.network);
    std::cout << std::format("CRF {:.1f}, network {:.1f}: calibration error "
                             "{:.1f}%, log loss {:.3f}\n",
                             mixture(best).morphology / 1000.0,
                             mixture(best).network / 1000.0,
                             results[best].error(), results[best].loss());
}

void evaluate(const Options &options, const words::Engine &engine) {
    const auto network = load_network(options.network);
    const auto *const opinion = network ? &*network : nullptr;
    const auto model = parsers::crf::load(options.model);
    auto gold = load_gold(options);
    if (options.window != 0U) {
        gold = cut_windows(gold, options.window);
    }
    const auto examples = build_examples(engine, gold, options.jobs);
    constexpr std::uint64_t beam_width{512U};
    std::optional<parsers::arcs::Model> arc_model;
    if (!options.arcs.empty()) {
        arc_model = parsers::arcs::Model::load(options.arcs);
    }
    std::vector<std::pair<std::string, parsers::LearnedModels>> systems;
    if (options.pipeline) {
        systems.emplace_back("3 parser", parsers::LearnedModels{});
        systems.emplace_back("4 parser + crf",
                             parsers::LearnedModels{.morphology = &model,
                                                    .arcs = nullptr,
                                                    .network = opinion});
    }
    if (arc_model) {
        systems.emplace_back("5 parser+crf+arcs",
                             parsers::LearnedModels{.morphology = &model,
                                                    .arcs = &*arc_model,
                                                    .network = opinion});
    }
    std::vector<Prediction> predictions(gold.size());
    parallel_for(gold.size(), options.jobs, [&](const std::size_t index) {
        auto &prediction = predictions[index];
        prediction.posterior =
            parsers::Rankers{.morphology = model, .network = opinion}.infer(
                examples[index].sentence);
        for (const auto &[name, models] : systems) {
            const parsers::Experiment experiment{
                engine, beam_width, {}, false, models};
            parsers::Fixture fixture;
            fixture.id = "ad-hoc"; // enables the beam
            fixture.text = gold[index].text;
            auto result =
                experiment.run(fixture, parsers::Strategy::dependency_mst);
            auto &parse = prediction.parses[name];
            for (const auto &analysis : result.best_analysis) {
                parse.choice.push_back(analysis.candidate);
            }
            parse.relations = std::move(result.best_relations);
        }
    });
    Report total;
    std::map<std::string, Report> by_source;
    for (std::size_t index = 0; index < gold.size(); ++index) {
        add_to_report(total, examples[index], predictions[index], gold[index]);
        if (options.by_source) {
            add_to_report(by_source[gold[index].source], examples[index],
                          predictions[index], gold[index]);
        }
    }
    print_report("all", total);
    for (const auto &[source, report] : by_source) {
        print_report(source, report);
    }
}

void sieve(const Options &options, const words::Engine &engine) {
    const auto network = load_network(options.network);
    const auto model = parsers::crf::load(options.model);
    auto lattice = parsers::make_readings(engine.database(),
                                          parsers::tokenize(options.text),
                                          engine.analyze_line(options.text));
    parsers::fill_unknown_tokens(lattice);
    const auto sentence = parsers::crf::make_sentence(lattice);
    const auto probabilities = parsers::line_marginals(
        {.morphology = model, .network = network ? &*network : nullptr},
        lattice);
    for (std::size_t token = 0; token < sentence.size(); ++token) {
        const auto &marginals = probabilities[token];
        const auto cutoff = options.keep * std::ranges::max(marginals);
        std::vector<std::size_t> order(marginals.size());
        std::ranges::iota(order, 0UZ);
        std::ranges::stable_sort(
            order, std::ranges::greater{},
            [&](const std::size_t index) { return marginals[index]; });
        std::cout << lattice.tokens[token].surface << '\n';
        for (const auto index : order) {
            const auto &candidate = sentence[token].candidates[index];
            std::cout << std::format(
                "  {} {:5.1f}%  {}\n", marginals[index] >= cutoff ? '+' : '-',
                100.0 * marginals[index], parsers::crf::describe(candidate));
        }
    }
}

} // namespace

int main(const int argc, char *const argv[]) try {
    const std::vector<std::string_view> arguments(argv + 1, argv + argc);
    if (std::ranges::contains(arguments, "--help") ||
        std::ranges::contains(arguments, "-h")) {
        std::cout << usage;
        return 0;
    }
    const auto options = parse_options(arguments);
    const auto engine =
        words::Engine::create(parsers::crf::read_bytes(options.database),
                              words::EngineConfig{options.dataset_id});
    if (!engine) {
        throw std::runtime_error{"cannot load WWDB image: " +
                                 engine.error().message};
    }
    if (options.command == "train") {
        train(options, **engine);
    } else if (options.command == "lattices") {
        write_lattices(options, **engine);
    } else if (options.command == "calibrate" && !options.network.empty()) {
        calibrate_mixture(options, **engine);
    } else if (options.command == "calibrate") {
        calibrate(options, **engine);
    } else if (options.command == "evaluate") {
        evaluate(options, **engine);
    } else {
        sieve(options, **engine);
    }
    return 0;
} catch (const std::invalid_argument &error) {
    std::cerr << "parsers_crf: " << error.what() << "\n" << usage;
    return 2;
} catch (const std::exception &error) {
    std::cerr << "parsers_crf: " << error.what() << '\n';
    return 1;
}
