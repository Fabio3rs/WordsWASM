#include "arc_model.hpp"
#include "crf_training.hpp"
#include "sieve/ranking.hpp"
#include "treebank.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace crf = parsers::crf;
namespace treebank = parsers::treebank;

void require(const bool condition, const std::string_view message) {
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

[[nodiscard]] bool near(const double left, const double right,
                        const double tolerance = 1.0e-9) {
    return std::abs(left - right) < tolerance;
}

[[nodiscard]] crf::Candidate noun(const std::string_view lemma,
                                  const words::GrammaticalCase value) {
    crf::Candidate candidate;
    candidate.part = words::PartOfSpeech::noun;
    candidate.lemma = lemma;
    candidate.features.grammatical_case = value;
    candidate.features.number = words::GrammaticalNumber::singular;
    candidate.features.gender = words::Gender::feminine;
    return candidate;
}

[[nodiscard]] crf::Candidate verb(const std::string_view lemma,
                                  const words::Mood mood) {
    crf::Candidate candidate;
    candidate.part = words::PartOfSpeech::verb;
    candidate.lemma = lemma;
    candidate.features.mood = mood;
    candidate.features.tense = words::Tense::present;
    candidate.features.number = words::GrammaticalNumber::singular;
    candidate.features.person = words::Person::third;
    return candidate;
}

[[nodiscard]] crf::Candidate preposition(const std::string_view lemma,
                                         const words::GrammaticalCase value) {
    crf::Candidate candidate;
    candidate.part = words::PartOfSpeech::preposition;
    candidate.lemma = lemma;
    candidate.features.governs_case = value;
    return candidate;
}

// The noun is ambiguous; only the case the preposition governs decides it.
[[nodiscard]] crf::Example example(const std::string_view place,
                                   const bool motion) {
    using enum words::GrammaticalCase;
    crf::Example result;
    result.sentence = {
        {.form = motion ? "ad" : "ab",
         .candidates = {preposition(motion ? "ad" : "ab",
                                    motion ? accusative : ablative)}},
        {.form = std::string{place},
         .candidates = {noun(place, ablative), noun(place, accusative)}},
        {.form = "currit",
         .candidates = {verb("curro", words::Mood::indicative),
                        verb("curro", words::Mood::subjunctive)}}};
    result.gold = {{true}, {!motion, motion}, {true, false}};
    return result;
}

[[nodiscard]] std::vector<crf::Example> examples() {
    std::vector<crf::Example> result;
    for (const auto *place : {"urbe", "silua", "aula", "uia", "terra"}) {
        result.push_back(example(place, true));
        result.push_back(example(place, false));
    }
    return result;
}

// Every coupled path, enumerated: the definition the recursions must match.
void check_against_enumeration(const crf::Model &model,
                               const crf::Sentence &sentence) {
    const auto posterior = model.infer(sentence);
    std::vector<std::size_t> path(sentence.size());
    std::vector<std::vector<double>> expected;
    for (const auto &token : sentence) {
        expected.emplace_back(token.candidates.size());
    }
    double partition{};
    double best{-std::numeric_limits<double>::infinity()};
    for (bool done{}; !done;) {
        const auto score = model.path_score(sentence, path);
        best = std::max(best, score);
        partition += std::exp(score);
        for (std::size_t token = 0; token < path.size(); ++token) {
            expected[token][path[token]] += std::exp(score);
        }
        done = true;
        for (std::size_t token = 0; token < path.size(); ++token) {
            if (++path[token] < sentence[token].candidates.size()) {
                done = false;
                break;
            }
            path[token] = 0U;
        }
    }
    for (std::size_t token = 0; token < path.size(); ++token) {
        for (std::size_t index = 0; index < expected[token].size(); ++index) {
            require(near(posterior.marginals[token][index],
                         expected[token][index] / partition),
                    "marginals differ from enumeration");
        }
    }
    require(near(model.path_score(sentence, posterior.best), best),
            "Viterbi path is not optimal");
}

void test_model() {
    const auto data = examples();
    crf::TrainingOptions options;
    options.epochs = 12U;
    const auto model = crf::train(data, options);
    require(model.weight_count() > 0U, "training left no weights");

    // Unseen noun: only grammar can decide.
    for (const bool motion : {true, false}) {
        const auto unseen = example("insula", motion);
        const auto posterior = model.infer(unseen.sentence);
        for (std::size_t token = 0; token < unseen.gold.size(); ++token) {
            require(unseen.gold[token][posterior.best[token]],
                    "failed to generalize to an unseen noun");
        }
        check_against_enumeration(model, unseen.sentence);
    }

    const auto again = crf::train(data, options);
    const auto sentence = example("urbe", true).sentence;
    require(model.infer(sentence).marginals == again.infer(sentence).marginals,
            "training is not deterministic");

    const auto path = std::filesystem::temp_directory_path() /
                      "wordswasm-lattice-crf-test.wwcr";
    crf::save(model, path);
    const auto loaded = crf::load(path);
    std::filesystem::remove(path);
    require(loaded.weight_count() == model.weight_count() &&
                loaded.infer(sentence).marginals ==
                    model.infer(sentence).marginals,
            "model did not survive a round trip");
}

// "Puella templum videt" but "templum cadit": the ending does not tell the
// cases apart, the subject and the verb do.
[[nodiscard]] crf::Example neuter_example(const std::string_view thing,
                                          const bool object) {
    using enum words::GrammaticalCase;
    auto subject = noun(thing, nominative);
    auto complement = noun(thing, accusative);
    subject.features.gender = words::Gender::neuter;
    complement.features.gender = words::Gender::neuter;
    auto action = verb(object ? "uideo" : "cado", words::Mood::indicative);
    action.verb_kind =
        object ? words::VerbKind::transitive : words::VerbKind::intransitive;
    crf::Example result;
    if (object) {
        result.sentence.push_back(
            {.form = "puella", .candidates = {noun("puella", nominative)}});
        result.gold.push_back({true});
    }
    result.sentence.push_back(
        {.form = std::string{thing}, .candidates = {subject, complement}});
    result.gold.push_back({!object, object});
    result.sentence.push_back(
        {.form = object ? "uidet" : "cadit", .candidates = {action}});
    result.gold.push_back({true});
    return result;
}

void test_case_evidence() {
    std::vector<crf::Example> data;
    for (const auto *thing : {"templum", "bellum", "oppidum", "donum"}) {
        data.push_back(neuter_example(thing, true));
        data.push_back(neuter_example(thing, false));
    }
    const auto model = crf::train(data, {});
    for (const bool object : {true, false}) {
        const auto unseen = neuter_example("saxum", object);
        const auto posterior = model.infer(unseen.sentence);
        const auto position = object ? 1UZ : 0UZ;
        require(unseen.gold[position][posterior.best[position]],
                "the clause did not decide the case of a neuter");
        check_against_enumeration(model, unseen.sentence);
    }
}

// "Bello utitur" but "bello parcit": only the verb's lemma tells which case.
void test_valency() {
    using enum words::GrammaticalCase;
    const auto example = [](const std::string_view thing,
                            const bool dative_verb) {
        const auto *const lemma = dative_verb ? "parco" : "utor";
        crf::Example result;
        result.sentence.push_back(
            {.form = std::string{thing},
             .candidates = {noun(thing, dative), noun(thing, ablative)}});
        result.gold.push_back({dative_verb, !dative_verb});
        result.sentence.push_back(
            {.form = lemma,
             .candidates = {verb(lemma, words::Mood::indicative)}});
        result.gold.push_back({true});
        return result;
    };
    std::vector<crf::Example> data;
    for (const auto *thing : {"bellum", "templum", "donum", "oppidum"}) {
        data.push_back(example(thing, true));
        data.push_back(example(thing, false));
    }
    const auto model = crf::train(data, {});
    for (const bool dative_verb : {true, false}) {
        const auto unseen = example("saxum", dative_verb);
        require(unseen.gold[0][model.infer(unseen.sentence).best[0]],
                "the verb did not choose the case it takes");
    }
}

void test_image() {
    using enum crf::LoadError;
    auto model = crf::train(examples(), {});
    model.set_provenance({"a.conllu", "b.conllu"});
    model.set_temperature(1.5);
    const auto image = model.to_bytes();
    const auto loaded = crf::Model::from_bytes(image);
    require(loaded && loaded->to_bytes() == image &&
                loaded->provenance() == model.provenance() &&
                near(loaded->temperature(), 1.5),
            "image did not survive a round trip");
    const auto fails = [](const std::vector<std::byte> &bytes,
                          const crf::LoadError error) {
        const auto result = crf::Model::from_bytes(bytes);
        return !result && result.error() == error;
    };
    for (std::size_t size = 0; size < image.size(); ++size) {
        require(!crf::Model::from_bytes(std::span{image}.first(size)),
                "a truncated image was accepted");
    }
    auto damaged = image;
    damaged.front() = std::byte{'{'}; // the former JSON format
    require(fails(damaged, bad_magic), "foreign file was accepted");
    damaged = image;
    damaged[9] = std::byte{0x7F}; // feature version
    require(fails(damaged, unsupported_version), "old features were accepted");
    damaged = image;
    damaged.push_back(std::byte{0});
    require(fails(damaged, corrupt), "trailing bytes were accepted");

    // Certainty changes, the chosen sequence does not.
    const auto sentence = example("urbe", true).sentence;
    const auto warm = model.infer(sentence);
    check_against_enumeration(model, sentence);
    model.set_temperature(1.0);
    const auto cold = model.infer(sentence);
    require(warm.best == cold.best && std::ranges::max(warm.marginals[1]) <
                                          std::ranges::max(cold.marginals[1]),
            "temperature did not only soften the probabilities");
}

// A tiny network with made-up weights, written in the format of
// train_network.py.
[[nodiscard]] std::vector<std::byte> network_image() {
    constexpr std::uint8_t width{4U};
    constexpr std::uint8_t heads{2U};
    constexpr std::uint8_t hidden{6U};
    constexpr std::uint8_t text{3U};
    constexpr std::uint8_t buckets{64U};
    constexpr std::uint8_t reach{2U};
    constexpr std::uint8_t window{2U};
    std::vector<std::byte> image;
    const auto put = [&](const std::uint8_t value) {
        image.push_back(static_cast<std::byte>(value));
    };
    constexpr std::array<std::uint8_t, 12> start{
        0x57U, 0x57U, 0x4EU, 0x52U, 0x0DU, 0x0AU,
        0x1AU, 0x0AU, 0xF4U, 0x01U, 0xF4U, 0x01U}; // magic, then 500 and 500
    std::ranges::for_each(start, put);
    for (const std::uint8_t value :
         {std::uint8_t{1U}, std::uint8_t{1U}, width, heads, std::uint8_t{1U},
          hidden, text, buckets, reach, window, std::uint8_t{0U}}) {
        put(value);
    }
    std::uint32_t state{1U};
    const auto next = [&] { // in [-100, 100]
        state = (state * 1103515245U + 12345U) & 0x7FFFFFFFU;
        return static_cast<int>((state >> 16U) % 201U) - 100;
    };
    const auto real = [&](const float value) {
        const auto bits = std::bit_cast<std::uint32_t>(value);
        for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
            put(static_cast<std::uint8_t>((bits >> shift) & 0xFFU));
        }
    };
    const auto vector = [&](const std::size_t size) {
        for (std::size_t index = 0; index < size; ++index) {
            real(static_cast<float>(next()) / 100.0F);
        }
    };
    const auto matrix = [&](const std::size_t rows, const std::size_t columns) {
        for (std::size_t row = 0; row < rows; ++row) {
            real(0.005F);
            for (std::size_t column = 0; column < columns; ++column) {
                put(static_cast<std::uint8_t>(next() & 0xFF));
            }
        }
    };
    const auto linear = [&](const std::size_t inputs,
                            const std::size_t outputs) {
        matrix(outputs, inputs);
        vector(outputs);
    };
    matrix(parsers::neural::field_count * parsers::neural::field_values, width);
    real(0.0F); // the row for unused slots stays zero
    for (std::size_t column = 0; column < text; ++column) {
        put(0U);
    }
    matrix(buckets - 1UZ, text);
    matrix(width, text);
    matrix(width, text);
    vector(2UZ * width);
    linear(width, width);
    linear(width, width);
    linear(3UZ * width, width);
    vector(2UZ * width);
    vector(heads * (2UZ * reach + 1U));
    vector(2UZ * width);
    linear(width, 3UZ * width);
    linear(width, width);
    vector(2UZ * width);
    linear(width, hidden);
    linear(hidden, width);
    linear(3UZ * width, width);
    linear(width, 1U);
    return image;
}

[[nodiscard]] crf::Sentence network_sentence() {
    using enum words::GrammaticalCase;
    return {
        {.form = "puella",
         .candidates = {noun("puella", nominative), noun("puella", ablative),
                        noun("puella", vocative)}},
        {.form = "in", .candidates = {preposition("in", ablative)}},
        {.form = "templo",
         .candidates = {noun("templum", dative), noun("templum", ablative)}},
        {.form = "constantinopolitanorum",
         .candidates = {noun("constantinopolitanus", genitive),
                        noun("x", accusative)}},
        {.form = "est",
         .candidates = {verb("sum", words::Mood::indicative),
                        verb("edo", words::Mood::indicative)}}};
}

void test_network() {
    using enum crf::LoadError;
    using parsers::neural::Network;
    auto image = network_image();
    const auto network = Network::from_bytes(image);
    require(network.has_value(), "network image was rejected");
    // Computed by train_network.py from the same image.
    const std::vector<std::vector<double>> expected{
        {-1.114453, -1.093669, -1.087910},
        {0.000000},
        {-0.651165, -0.736969},
        {-0.651807, -0.736270},
        {-0.704599, -0.681825}};
    const auto sentence = network_sentence();
    const auto actual = network->log_probabilities(sentence);
    require(actual.size() == expected.size(), "network lost a word");
    for (std::size_t token = 0; token < expected.size(); ++token) {
        for (std::size_t index = 0; index < expected[token].size(); ++index) {
            require(std::abs(actual[token].at(index) - expected[token][index]) <
                        1.0e-4,
                    "network differs from its PyTorch definition");
        }
    }

    for (std::size_t size = 0; size < image.size(); ++size) {
        require(!Network::from_bytes(std::span{image}.first(size)),
                "a truncated network was accepted");
    }
    const auto fails = [&](const std::size_t place, const std::uint8_t value,
                           const crf::LoadError error) {
        auto damaged = image;
        damaged.at(place) = static_cast<std::byte>(value);
        const auto result = Network::from_bytes(damaged);
        return !result && result.error() == error;
    };
    require(fails(0U, 0U, bad_magic) && fails(13U, 9U, unsupported_version) &&
                fails(15U, 3U, corrupt),
            "a damaged network was accepted");
    parsers::neural::write_mixture(image,
                                   {.morphology = 700U, .network = 300U});
    const auto mixed = Network::from_bytes(image);
    require(mixed && mixed->mixture().morphology == 700U &&
                mixed->mixture().network == 300U,
            "the mixture was not stored");

    // Longer than any training sentence, and farther than a word can see.
    crf::Sentence line;
    for (std::size_t copy = 0; copy < 40U; ++copy) {
        line.insert(line.end(), sentence.begin(), sentence.end());
    }
    const auto before = network->log_probabilities(line);
    line.back().candidates.pop_back();
    const auto after = network->log_probabilities(line);
    require(std::isfinite(before.back().front()) &&
                before.front() == after.front() &&
                before[line.size() - 2U] != after[line.size() - 2U],
            "a word saw beyond its window or not up to it");

    // Together with the CRF, the halves of a compound still stand together.
    const auto model = crf::train(examples(), {});
    const parsers::Rankers rankers{.morphology = model, .network = &*network};
    auto compound = sentence;
    auto &head = compound[3].candidates[0];
    head.span_role = crf::SpanRole::compound_head;
    auto &auxiliary = compound[4].candidates[0];
    auxiliary.span_role = crf::SpanRole::compound_auxiliary;
    head.compound_pair = auxiliary.compound_pair = 3U;
    const auto together = rankers.infer(compound);
    require(near(together.marginals[3][0], together.marginals[4][0]) &&
                together.marginals != model.infer(compound).marginals,
            "the network was ignored or split a compound");
    const crf::Sentence pair{sentence[0], sentence[1]};
    require(rankers.infer(pair).marginals == model.infer(pair).marginals,
            "the network was used with too little context");
}

void test_compounds() {
    auto head = verb("amo", words::Mood::indicative);
    head.span_role = crf::SpanRole::compound_head;
    head.compound_pair = 7U;
    auto auxiliary = verb("sum", words::Mood::indicative);
    auxiliary.span_role = crf::SpanRole::compound_auxiliary;
    auxiliary.compound_pair = 7U;
    const crf::Sentence sentence{
        {.form = "amatus",
         .candidates = {noun("amatus", words::GrammaticalCase::nominative),
                        head}},
        {.form = "est",
         .candidates = {verb("sum", words::Mood::indicative), auxiliary}}};
    const auto model = crf::train(examples(), {});
    check_against_enumeration(model, sentence);
    const auto posterior = model.infer(sentence);
    require(near(posterior.marginals[0][1], posterior.marginals[1][1]),
            "compound halves were chosen separately");
    require(!std::isfinite(model.path_score(sentence, std::vector{0UZ, 1UZ})),
            "uncoupled auxiliary was allowed");
}

void test_treebank() {
    using enum words::GrammaticalCase;
    const auto path = std::filesystem::temp_directory_path() /
                      "wordswasm-lattice-crf-test.conllu";
    {
        std::ofstream output{path};
        output << "# source = Test, book 1\n# sent_id = a\n"
                  "1\tIn\tin\tADP\t_\t_\t2\tcase\t_\t_\n"
                  "2\turbe\turbs\tNOUN\t_\tCase=Abl|Number=Sing\t3\tobl\t_\t_\n"
                  "3\tmanet\tmaneo\tVERB\t_\tMood=Ind|Number=Sing|Person=3|"
                  "Tense=Pres|VerbForm=Fin|Voice=Act\t0\troot\t_\t_\n"
                  "4\t-que\tque\tCCONJ\t_\t_\t3\tcc\t_\t_\n"
                  "5\t.\t.\tPUNCT\t_\t_\t3\tpunct\t_\t_\n\n"
                  "# sent_id = b\n"
                  "1\tXII2\tXII2\tNUM\t_\t_\t0\troot\t_\t_\n"
                  "2\turbes\turbs\tNOUN\t_\t_\t1\tobl\t_\t_\n";
    }
    const auto imported = treebank::load_conllu(path);
    std::filesystem::remove(path);
    require(imported.sentences.size() == 1U && imported.skipped_symbols == 1U,
            "unexpected number of imported sentences");
    const auto &sentence = imported.sentences.front();
    require(sentence.id == "a" && sentence.source == "Test, book 1" &&
                sentence.text == "In urbe manetque." &&
                treebank::plain_text(sentence) == "In urbe manetque" &&
                treebank::fragment(sentence, 1U, 2U).text == "urbe manetque" &&
                !treebank::fragment(sentence, 1U, 2U).tokens[0].arc.known,
            "surface text was not rebuilt");
    const auto &preposition_arc = sentence.tokens[0].arc;
    require(preposition_arc.known && preposition_arc.head == 1U &&
                preposition_arc.label == "case" &&
                sentence.tokens[2].arc.known && !sentence.tokens[2].arc.head,
            "heads were not mapped to surface tokens");
    require(treebank::align(sentence.tokens[0],
                            std::vector{preposition("in", accusative),
                                        preposition("in", ablative)}) ==
                std::vector{false, true},
            "preposition ignored the case it governs");
    require(treebank::align(sentence.tokens[1],
                            std::vector{noun("urbs", accusative),
                                        noun("urbs", ablative),
                                        noun("alia", ablative)}) ==
                std::vector{false, true, false},
            "noun alignment");
    require(
        treebank::align(sentence.tokens[2],
                        std::vector{verb("maneo", words::Mood::subjunctive),
                                    verb("maneo", words::Mood::indicative)}) ==
            std::vector{false, true},
        "verb alignment");
    require(treebank::align(sentence.tokens[1],
                            std::vector{verb("maneo", words::Mood::indicative)})
                .empty(),
            "a missing reading must not be graded");
}

// UD: bonus -> root, est -cop-> bonus, Petrus -nsubj-> bonus.
void test_copula() {
    const auto path = std::filesystem::temp_directory_path() /
                      "wordswasm-lattice-crf-copula.conllu";
    {
        std::ofstream output{path};
        output << "1\tPetrus\tPetrus\tPROPN\t_\t_\t3\tnsubj\t_\t_\n"
                  "2\test\tsum\tAUX\t_\tVerbForm=Fin\t3\tcop\t_\t_\n"
                  "3\tbonus\tbonus\tADJ\t_\t_\t0\troot\t_\t_\n\n";
    }
    const auto imported = treebank::load_conllu(path);
    std::filesystem::remove(path);
    const auto &tokens = imported.sentences.at(0).tokens;
    require(tokens[0].arc.head == 1U && tokens[0].arc.label == "nsubj" &&
                !tokens[1].arc.head && tokens[1].arc.label == "root" &&
                tokens[2].arc.head == 1U &&
                tokens[2].arc.label == "predicative",
            "finite copula was not promoted");
}

void test_breaks() {
    using enum words::BoundaryFlag;
    require(crf::classify(whitespace | comma) == crf::Break::weak &&
                crf::classify(comma | period) == crf::Break::strong &&
                crf::classify(whitespace | quote) == crf::Break::none,
            "punctuation strength");
    auto sentence = example("urbe", true).sentence;
    sentence.back().break_after = crf::Break::strong;
    require(!crf::is_punctuated(sentence),
            "a final period says nothing about clauses");
    const auto model = crf::train(examples(), {});
    auto plain = sentence;
    plain.back().break_after = crf::Break::none;
    require(model.infer(sentence).marginals == model.infer(plain).marginals,
            "a final period changed the analysis");
    sentence.front().break_after = crf::Break::weak;
    require(crf::is_punctuated(sentence), "inner comma was ignored");
    check_against_enumeration(model, sentence);
}

void test_arcs() {
    namespace arcs = parsers::arcs;
    using enum words::GrammaticalCase;
    std::vector<arcs::Example> data;
    const auto clause = [](const std::string_view subject,
                           const std::string_view object) {
        return arcs::Example{
            .sentence = {{.form = std::string{subject},
                          .candidates = {noun(subject, nominative),
                                         noun(subject, ablative)}},
                         {.form = std::string{object},
                          .candidates = {noun(object, accusative)}},
                         {.form = "amat",
                          .candidates = {verb("amo",
                                              words::Mood::indicative)}}},
            .choice = {0U, 0U, 0U},
            .gold = {{.known = true, .head = 2U, .label = "nsubj"},
                     {.known = true, .head = 2U, .label = "obj"},
                     {.known = true, .head = std::nullopt, .label = "root"}}};
    };
    for (const auto *name : {"puella", "aquila", "regina", "nauta"}) {
        data.push_back(clause(name, "rosa"));
        data.push_back(clause("rosa", name));
    }
    auto options = arcs::TrainingOptions{};
    options.epochs = 10U;
    const auto model = arcs::Model::train(data, options);
    const auto path = std::filesystem::temp_directory_path() /
                      "wordswasm-arc-model-test.json";
    model.save(path);
    const auto loaded = arcs::Model::load(path);
    std::filesystem::remove(path);
    require(loaded.weight_count() == model.weight_count(),
            "arc model did not survive a round trip");

    const auto unseen = clause("silua", "terra"); // unseen lemmas
    arcs::Scorer scorer{loaded, unseen.sentence, unseen.choice};
    const auto rows = scorer.log_probabilities(unseen.choice);
    for (std::size_t token = 0; token < rows.size(); ++token) {
        double total{};
        for (const auto value : rows[token]) {
            total += std::exp(value);
        }
        require(near(total, 1.0) && !std::isfinite(rows[token][token]),
                "head distribution is not normalized");
        const auto best = static_cast<std::size_t>(std::ranges::distance(
            rows[token].begin(), std::ranges::max_element(rows[token])));
        require(best == unseen.gold[token].head.value_or(rows.size()),
                "wrong head for an unseen noun");
        require(scorer.label(unseen.choice, token, unseen.gold[token].head) ==
                    unseen.gold[token].label,
                "wrong relation for an unseen noun");
    }
    // Cached scores must not leak between assignments.
    const std::vector other{1UZ, 0UZ, 0UZ};
    const auto changed = scorer.log_probabilities(other);
    arcs::Scorer fresh{loaded, unseen.sentence, unseen.choice};
    require(changed == fresh.log_probabilities(other) &&
                rows == scorer.log_probabilities(unseen.choice) &&
                changed != rows,
            "arc cache mixed two assignments");
}

} // namespace

int main() try {
    require(crf::normalize("Jūlia-Vēnit").starts_with("i"), "normalize");
    require(crf::normalize("Iuvenis") == "iuuenis", "normalize u/v");
    test_model();
    test_case_evidence();
    test_valency();
    test_image();
    test_network();
    test_compounds();
    test_treebank();
    test_copula();
    test_breaks();
    test_arcs();
    std::cout << "lattice-crf-test: passed\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << "lattice-crf-test: " << error.what() << '\n';
    return 1;
}
