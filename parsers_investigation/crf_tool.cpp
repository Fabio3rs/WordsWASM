#include "lattice_crf.hpp"
#include "treebank.hpp"

#include <algorithm>
#include <array>
#include <atomic>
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
                       [--limit N]
  parsers_crf evaluate --model FILE --conllu FILE [--conllu FILE ...]
                       [--pipeline] [--by-source] [--limit N]
  parsers_crf sieve    --model FILE --text 'Latin text' [--keep RATIO]

common options: --database FILE  --dataset-id ID  --jobs N
  --exclude       drop training sentences that also occur in FILE
  --grammar-only  no lemma or word-form features (smaller, more portable)
  --limit         deterministic random sample of N sentences
  --pipeline      also run dependency-mst with and without the model
  --keep          drop candidates below RATIO x the token's best (0.01)
)"};

struct Options final {
    std::string command;
    std::filesystem::path database{PARSERS_INVESTIGATION_WWDB_PATH};
    std::string dataset_id{PARSERS_INVESTIGATION_DATASET_ID};
    std::filesystem::path model;
    std::vector<std::filesystem::path> treebanks;
    std::vector<std::filesystem::path> excluded;
    std::string text;
    std::size_t limit{};
    std::size_t jobs{std::max(1U, std::thread::hardware_concurrency() / 2U)};
    double keep{0.01};
    bool pipeline{};
    bool by_source{};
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
    if (options.command != "train" && options.command != "evaluate" &&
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
        } else if (name == "--conllu") {
            options.treebanks.emplace_back(value());
        } else if (name == "--exclude") {
            options.excluded.emplace_back(value());
        } else if (name == "--text") {
            options.text = value();
        } else if (name == "--limit") {
            options.limit = parse_number<std::size_t>(value());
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
        } else if (name == "--by-source") {
            options.by_source = true;
        } else {
            throw std::invalid_argument{"unknown option: " + std::string{name}};
        }
    }
    if (options.model.empty()) {
        throw std::invalid_argument{"--model is required"};
    }
    if (options.command == "sieve" ? options.text.empty()
                                   : options.treebanks.empty()) {
        throw std::invalid_argument{options.command == "sieve"
                                        ? "--text is required"
                                        : "--conllu is required"};
    }
    return options;
}

[[nodiscard]] std::vector<std::byte>
read_bytes(const std::filesystem::path &path) {
    std::ifstream input{path, std::ios::binary};
    if (!input) {
        throw std::runtime_error{"cannot open WWDB image: " + path.string()};
    }
    const std::vector<char> characters{std::istreambuf_iterator<char>{input},
                                       std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(characters.size());
    std::ranges::transform(characters, bytes.begin(), [](const char value) {
        return static_cast<std::byte>(value);
    });
    return bytes;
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

struct Report final {
    std::uint64_t tokens{};
    std::uint64_t graded{};
    std::uint64_t sentences{};
    std::uint64_t complete{};
    std::uint64_t candidates{};
    std::map<std::string, Accuracy> systems;
    std::array<Sieve, 4> sieves{
        {{.ratio = 0.001}, {.ratio = 0.01}, {.ratio = 0.03}, {.ratio = 0.1}}};
};

struct Prediction final {
    parsers::crf::Posterior posterior;
    std::vector<std::size_t> parser_manual;
    std::vector<std::size_t> parser_crf;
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
                   const Prediction &prediction, const bool pipeline) {
    const bool complete =
        std::ranges::none_of(example.gold, &std::vector<bool>::empty);
    ++report.sentences;
    report.complete += complete ? 1U : 0U;
    report.tokens += example.gold.size();
    report.graded += static_cast<std::uint64_t>(
        std::ranges::count_if(example.gold, [](const std::vector<bool> &gold) {
            return !gold.empty();
        }));
    report.systems["1 frequency only"].add(
        example, manual_choice(example.sentence), complete);
    report.systems["2 crf"].add(example, prediction.posterior.best, complete);
    if (pipeline) {
        report.systems["3 parser"].add(example, prediction.parser_manual,
                                       complete);
        report.systems["4 parser + crf"].add(example, prediction.parser_crf,
                                             complete);
    }
    for (const auto &token : example.sentence) {
        report.candidates += token.candidates.size();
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

void train(const Options &options, const words::Engine &engine) {
    const auto gold = load_gold(options);
    const auto examples = build_examples(engine, gold, options.jobs);
    auto model = Model::train(examples, options.training);
    std::vector<std::string> provenance;
    for (const auto &path : options.treebanks) {
        provenance.push_back(path.filename().string());
    }
    model.set_provenance(std::move(provenance));
    model.save(options.model);
    std::cout << std::format("trained on {} sentences: {} weights -> {}\n",
                             examples.size(), model.weight_count(),
                             options.model.string());
}

void evaluate(const Options &options, const words::Engine &engine) {
    const auto model = Model::load(options.model);
    const auto gold = load_gold(options);
    const auto examples = build_examples(engine, gold, options.jobs);
    constexpr std::uint64_t beam_width{512U};
    const parsers::Experiment manual{engine, beam_width};
    const parsers::Experiment learned{engine, beam_width, {}, false, &model};
    std::vector<Prediction> predictions(gold.size());
    parallel_for(gold.size(), options.jobs, [&](const std::size_t index) {
        auto &prediction = predictions[index];
        prediction.posterior = model.infer(examples[index].sentence);
        if (!options.pipeline) {
            return;
        }
        const auto parse = [&](const parsers::Experiment &experiment) {
            parsers::Fixture fixture;
            fixture.id = "ad-hoc"; // enables the beam
            fixture.text = gold[index].text;
            const auto result =
                experiment.run(fixture, parsers::Strategy::dependency_mst);
            std::vector<std::size_t> choice;
            for (const auto &analysis : result.best_analysis) {
                choice.push_back(analysis.candidate);
            }
            return choice;
        };
        prediction.parser_manual = parse(manual);
        prediction.parser_crf = parse(learned);
    });
    Report total;
    std::map<std::string, Report> by_source;
    for (std::size_t index = 0; index < gold.size(); ++index) {
        add_to_report(total, examples[index], predictions[index],
                      options.pipeline);
        if (options.by_source) {
            add_to_report(by_source[gold[index].source], examples[index],
                          predictions[index], options.pipeline);
        }
    }
    print_report("all", total);
    for (const auto &[source, report] : by_source) {
        print_report(source, report);
    }
}

void sieve(const Options &options, const words::Engine &engine) {
    const auto model = Model::load(options.model);
    const auto tokens = parsers::tokenize(options.text);
    const auto sentence = parsers::crf::make_sentence(engine, options.text);
    const auto posterior = model.infer(sentence);
    for (std::size_t token = 0; token < sentence.size(); ++token) {
        const auto &marginals = posterior.marginals[token];
        const auto cutoff = options.keep * std::ranges::max(marginals);
        std::vector<std::size_t> order(marginals.size());
        std::ranges::iota(order, 0UZ);
        std::ranges::stable_sort(
            order, std::ranges::greater{},
            [&](const std::size_t index) { return marginals[index]; });
        std::cout << tokens[token].surface << '\n';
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
    const auto engine = words::Engine::create(
        read_bytes(options.database), words::EngineConfig{options.dataset_id});
    if (!engine) {
        throw std::runtime_error{"cannot load WWDB image: " +
                                 engine.error().message};
    }
    if (options.command == "train") {
        train(options, **engine);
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
