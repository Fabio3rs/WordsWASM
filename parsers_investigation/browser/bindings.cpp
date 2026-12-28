// The product's bindings, plus an engine that also ranks the readings. They
// are included, not copied: the projection to JavaScript is private to that
// file and has to stay the same one.
#include "../../wasmsrc/main.cpp"

#include "sieve/ranking.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

struct BrowserRankedReading final {
    double probability{};
    bool compound{};
    // Equivalent hits share a reading.
    std::vector<std::uint32_t> hits;
};

struct BrowserRankedWord final {
    std::uint32_t document{};
    // -1: the word is the whole document. A compound reading always points into
    // the hits of the document, and the others into those of the word.
    std::int32_t token{-1};
    std::vector<BrowserRankedReading> readings;
};

struct BrowserRankedAnalysis final {
    std::vector<BrowserSearchResult> documents;
    std::vector<BrowserRankedWord> words;
};

[[nodiscard]] std::vector<std::byte> copy_bytes(const emscripten::val &bytes) {
    std::vector<std::byte> output(bytes["byteLength"].as<std::size_t>());
    if (!output.empty()) {
        emscripten::val{
            emscripten::typed_memory_view(
                output.size(), reinterpret_cast<std::uint8_t *>(output.data()))}
            .call<void>("set", bytes);
    }
    return output;
}

// Hits are sorted and deduplicated after projection, so an analysis is found
// again by its order key. Only analyses with equal keys need a full comparison.
template <typename Project>
[[nodiscard]] std::uint32_t hit_index(const std::vector<BrowserSearchHit> &hits,
                                      const words::AnalysisOrderKey &key,
                                      const Project &project) {
    const auto same =
        std::ranges::equal_range(hits, key, {}, &BrowserSearchHit::order_key);
    const auto found =
        same.size() > 1U ? std::ranges::find(same, project()) : same.begin();
    if (found == same.end()) {
        throw std::logic_error{"a ranked reading has no hit"};
    }
    return static_cast<std::uint32_t>(found - hits.begin());
}

// `word` is a result or one of its independent tokens.
template <typename Word>
[[nodiscard]] std::uint32_t
single_hit(const words::Database &database, const Word &word,
           const std::size_t origin,
           const std::vector<BrowserSearchHit> &hits) {
    if (origin < word.analyses.size()) {
        const auto &analysis = word.analyses[origin];
        return hit_index(
            hits, words::analysis_order_key(database, word.surface, analysis),
            [&] {
                return browser_hit(database, word.surface, analysis, true);
            });
    }
    return std::visit(
        [&](const auto &analysis) {
            const auto key = words::analysis_order_key(analysis);
            // The key of a numeral already holds all that tells it apart.
            return hit_index(hits, key, [&] {
                return *std::ranges::lower_bound(hits, key, {},
                                                 &BrowserSearchHit::order_key);
            });
        },
        word.artificial_analyses.at(origin - word.analyses.size()));
}

[[nodiscard]] BrowserRankedWord browser_ranked_word(
    const words::Database &database, const parsers::RankedWord &word,
    const words::QueryResult &result, const BrowserSearchResult &document) {
    BrowserRankedWord output{
        .document = static_cast<std::uint32_t>(word.result),
        .token = word.token ? static_cast<std::int32_t>(*word.token) : -1,
        .readings = {}};
    output.readings.reserve(word.readings.size());
    for (const auto &reading : word.readings) {
        auto &item = output.readings.emplace_back(
            BrowserRankedReading{.probability = reading.probability,
                                 .compound = reading.compound,
                                 .hits = {}});
        std::ranges::transform(
            reading.origins, std::back_inserter(item.hits),
            [&](const std::size_t origin) {
                if (reading.compound) {
                    const auto &analysis = result.compound_analyses.at(origin);
                    return hit_index(
                        document.hits,
                        words::analysis_order_key(database, analysis), [&] {
                            return browser_hit(database, result.surface,
                                               analysis, true,
                                               document.query.normalized);
                        });
                }
                return word.token
                           ? single_hit(
                                 database,
                                 result.independent_tokens.at(*word.token),
                                 origin, document.tokens.at(*word.token).hits)
                           : single_hit(database, result, origin,
                                        document.hits);
            });
        std::ranges::sort(item.hits);
        const auto repeated = std::ranges::unique(item.hits);
        item.hits.erase(repeated.begin(), repeated.end());
    }
    return output;
}

class RankedAnalysisEngine final {
  public:
    [[nodiscard]] LoadResult load_database(const emscripten::val &bytes,
                                           const std::string &dataset_id) {
        auto image = copy_bytes(bytes);
        const auto size = static_cast<std::uint32_t>(image.size());
        auto engine = words::Engine::create(std::move(image),
                                            words::EngineConfig{dataset_id});
        if (!engine) {
            return {.ok = false,
                    .code = engine.error().code,
                    .message = engine.error().message,
                    .database_bytes = size,
                    .database_kind = {}};
        }
        engine_ = std::move(*engine);
        database_bytes_ = size;
        return {.ok = true,
                .code = {},
                .message = {},
                .database_bytes = size,
                .database_kind = database_kind()};
    }

    // Both return the reason of a failure, or nothing. A model that fails to
    // load leaves the previous one in place.
    [[nodiscard]] std::string load_sieve(const emscripten::val &bytes) {
        auto model = parsers::crf::Model::from_bytes(copy_bytes(bytes));
        if (!model) {
            return std::string{parsers::crf::describe(model.error())};
        }
        model_ = std::move(*model);
        return {};
    }

    [[nodiscard]] std::string load_network(const emscripten::val &bytes) {
        auto network = parsers::neural::Network::from_bytes(copy_bytes(bytes));
        if (!network) {
            return std::string{parsers::crf::describe(network.error())};
        }
        network_ = std::move(*network);
        return {};
    }

    [[nodiscard]] std::string dataset_id() const {
        return std::string{engine().dataset_id()};
    }

    [[nodiscard]] std::uint32_t database_bytes() const noexcept {
        return database_bytes_;
    }

    [[nodiscard]] std::string database_kind() const {
        return engine().supports_full_analysis() ? "full" : "search";
    }

    [[nodiscard]] std::vector<BrowserSearchResult>
    analyze_line(const std::string &utf8, const bool two_words) const {
        return browser_search_results(engine(), analyses(utf8, two_words),
                                      true);
    }

    [[nodiscard]] BrowserRankedAnalysis
    analyze_line_ranked(const std::string &utf8, const bool two_words,
                        const bool use_network) const {
        if (!model_ || (use_network && !network_)) {
            throw std::logic_error{"the model of the sieve is not loaded"};
        }
        const auto results = analyses(utf8, two_words);
        BrowserRankedAnalysis output;
        output.documents = browser_search_results(engine(), results, true);
        const parsers::Rankers rankers{.morphology = *model_,
                                       .network =
                                           use_network ? &*network_ : nullptr};
        const auto &database = engine().database();
        std::ranges::transform(
            parsers::rank_line(database, rankers, utf8, results),
            std::back_inserter(output.words),
            [&](const parsers::RankedWord &word) {
                return browser_ranked_word(database, word, results[word.result],
                                           output.documents[word.result]);
            });
        return output;
    }

  private:
    [[nodiscard]] const words::Engine &engine() const WORDS_LIFETIMEBOUND {
        if (!engine_) {
            throw std::logic_error{"analysis engine has no loaded database"};
        }
        return *engine_;
    }

    [[nodiscard]] std::vector<words::QueryResult>
    analyses(const std::string &utf8, const bool two_words) const {
        return engine().analyze_line(
            utf8,
            words::AnalysisOptions{
                .two_words = two_words ? words::TwoWordsMode::legacy_first_match
                                       : words::TwoWordsMode::disabled});
    }

    std::unique_ptr<const words::Engine> engine_;
    std::optional<parsers::crf::Model> model_;
    std::optional<parsers::neural::Network> network_;
    std::uint32_t database_bytes_{};
};

} // namespace

EMSCRIPTEN_BINDINGS(words_sieve_prototype) {
    emscripten::value_object<BrowserRankedReading>("RankedReading")
        .field("probability", &BrowserRankedReading::probability)
        .field("compound", &BrowserRankedReading::compound)
        .field("hits", &BrowserRankedReading::hits);
    emscripten::register_vector<BrowserRankedReading>("VectorRankedReading");
    emscripten::value_object<BrowserRankedWord>("RankedWord")
        .field("document", &BrowserRankedWord::document)
        .field("token", &BrowserRankedWord::token)
        .field("readings", &BrowserRankedWord::readings);
    emscripten::register_vector<BrowserRankedWord>("VectorRankedWord");
    emscripten::value_object<BrowserRankedAnalysis>("RankedAnalysis")
        .field("documents", &BrowserRankedAnalysis::documents)
        .field("words", &BrowserRankedAnalysis::words);
    emscripten::class_<RankedAnalysisEngine>("RankedAnalysisEngine")
        .constructor<>()
        .function("loadDatabase", &RankedAnalysisEngine::load_database)
        .function("loadSieve", &RankedAnalysisEngine::load_sieve)
        .function("loadNetwork", &RankedAnalysisEngine::load_network)
        .function("datasetId", &RankedAnalysisEngine::dataset_id)
        .function("databaseBytes", &RankedAnalysisEngine::database_bytes)
        .function("databaseKind", &RankedAnalysisEngine::database_kind)
        .function("analyzeLine", &RankedAnalysisEngine::analyze_line)
        .function("analyzeLineRanked",
                  &RankedAnalysisEngine::analyze_line_ranked);
}
