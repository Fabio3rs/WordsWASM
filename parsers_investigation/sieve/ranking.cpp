#include "ranking.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>

namespace parsers {

crf::Posterior Rankers::infer(const crf::Sentence &sentence) const {
    // With one or two words there is little context to read: on held-out text
    // the network then makes the CRF slightly worse.
    if (network == nullptr || sentence.size() < 3U) {
        return morphology.infer(sentence);
    }
    const auto evidence = network->evidence(sentence);
    return morphology.infer(sentence, &evidence);
}

std::vector<std::size_t> sentence_ends(const ReadingLattice &lattice) {
    using enum words::BoundaryFlag;
    std::vector<std::size_t> ends;
    for (std::size_t token = 0; token < lattice.tokens.size(); ++token) {
        const bool last = token + 1U == lattice.tokens.size();
        const bool stop =
            words::has_any_flag(lattice.tokens[token].boundary_after.flags,
                                period | question | exclamation) &&
            !is_abbreviation(lattice.tokens[token]) &&
            // Both halves of a compound belong to the same sentence.
            std::ranges::none_of(lattice.candidates[token],
                                 [](const Candidate &candidate) {
                                     return candidate.span_role ==
                                            Candidate::SpanRole::compound_head;
                                 });
        if (last || stop) {
            ends.push_back(token + 1U);
        }
    }
    return ends;
}

std::vector<std::vector<double>> line_marginals(const Rankers &models,
                                                const ReadingLattice &lattice) {
    const auto line = crf::make_sentence(lattice);
    std::vector<std::vector<double>> result;
    result.reserve(line.size());
    auto begin = line.begin();
    for (const auto end : sentence_ends(lattice)) {
        const auto stop =
            std::next(line.begin(), static_cast<std::ptrdiff_t>(end));
        std::ranges::move(models.infer(crf::Sentence(begin, stop)).marginals,
                          std::back_inserter(result));
        begin = stop;
    }
    return result;
}

std::vector<RankedWord>
rank_line(const words::Database &database, const Rankers &models,
          const std::string_view text,
          const std::span<const words::QueryResult> results) {
    auto tokens = tokenize(text);
    if (tokens.empty()) {
        return {}; // analyze_line still returns one result, with the reason
    }
    auto lattice = make_readings(database, std::move(tokens), results);
    std::vector<RankedWord> words;
    words.reserve(lattice.tokens.size());
    for (std::size_t result = 0; result < results.size(); ++result) {
        const auto parts = results[result].independent_tokens.size();
        if (parts == 0U) {
            words.push_back(
                {.result = result, .token = std::nullopt, .readings = {}});
        }
        for (std::size_t token = 0; token < parts; ++token) {
            words.push_back({.result = result, .token = token, .readings = {}});
        }
    }
    std::vector<bool> known;
    std::ranges::transform(
        lattice.candidates, std::back_inserter(known),
        [](const std::vector<Candidate> &list) { return !list.empty(); });
    fill_unknown_tokens(lattice);
    const auto marginals = line_marginals(models, lattice);
    for (std::size_t token = 0; token < words.size(); ++token) {
        if (!known[token]) {
            continue;
        }
        auto &readings = words[token].readings;
        for (std::size_t index = 0; index < marginals[token].size(); ++index) {
            auto &candidate = lattice.candidates[token][index];
            readings.push_back(
                {.probability = marginals[token][index],
                 .compound = candidate.span_role != Candidate::SpanRole::single,
                 .origins = std::move(candidate.origins)});
        }
        std::ranges::stable_sort(readings, std::ranges::greater{},
                                 &RankedReading::probability);
    }
    return words;
}

} // namespace parsers
