#include "reading_lattice.hpp"

#include "words/lexeme.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace parsers {
namespace {

[[nodiscard]] std::string derivation_name(const words::Database &database,
                                          const words::AnalysisIR &analysis) {
    if (analysis.derivation.rewritten_form) {
        for (const auto rewrite_id :
             analysis.derivation.rewritten_form->steps()) {
            if (database.rewrite(rewrite_id).kind ==
                words::RewriteKind::syncope) {
                return std::string{"syncope"};
            }
        }
        return std::string{"orthographic-rewrite"};
    }
    if (analysis.derivation.count != 0U) {
        return std::string{"productive-derivation"};
    }
    if (!analysis.rule) {
        return std::string{"unique"};
    }
    return std::string{"regular"};
}

[[nodiscard]] bool has_enclitic_que(const words::Database &database,
                                    const words::AnalysisIR &analysis) {
    return std::ranges::any_of(
        analysis.derivation.steps(), [&](const auto addon_id) {
            const auto kind = database.addon_kind(addon_id);
            if (kind != words::AddonKind::tackon &&
                kind != words::AddonKind::packon) {
                return false;
            }
            const auto &tackon = database.tackon(addon_id);
            return tackon.enclitic &&
                   database.tackon_string(tackon.fix) == "que";
        });
}

// The analyses of one word, wherever analyze_line put them.
struct WordAnalyses final {
    std::span<const words::AnalysisIR> lexical;
    std::span<const words::ArtificialAnalysisIR> artificial;
};

[[nodiscard]] std::vector<Candidate>
word_readings(const words::Database &database, const std::string &lookup,
              const WordAnalyses &word) {
    std::vector<Candidate> candidates;
    candidates.reserve(word.lexical.size() + word.artificial.size());
    for (const auto &analysis : word.lexical) {
        const auto &lexeme = database.lexeme(analysis.lexeme);
        const auto index = candidates.size();
        candidates.push_back(Candidate{
            .source_index = index,
            .lemma = words::citation_lemma(database, lexeme, lookup),
            .part = surface_part(analysis.morphology, lexeme.part_of_speech),
            .morphology = analysis.morphology,
            .verb_kind = lexeme.verb_kind,
            .lexical_frequency = lexeme.frequency,
            .rule_frequency = analysis.rule
                                  ? database.rule(*analysis.rule).frequency
                                  : words::RuleFrequency::unknown,
            .has_rule = analysis.rule.has_value(),
            .enclitic_que = has_enclitic_que(database, analysis),
            .derivation = derivation_name(database, analysis),
            .assessment = analysis.assessment,
            .span_role = Candidate::SpanRole::single,
            .span_partner = std::nullopt,
            .compound_pair = std::nullopt,
            .probability = std::nullopt,
            .origins = {index},
        });
    }
    for (std::size_t position = 0; position < word.artificial.size();
         ++position) {
        std::visit(
            [&]<typename Artificial>(const Artificial &) {
                static_assert(std::is_same_v<Artificial, words::RomanNumeralIR>,
                              "new artificial analysis needs a reading");
                words::MorphologicalAssessmentIR assessment;
                assessment.generated_by_whitaker = false;
                candidates.push_back(Candidate{
                    .source_index = candidates.size(),
                    .lemma = lookup,
                    .part = words::PartOfSpeech::numeral,
                    .morphology = words::InvariableMorphology{},
                    .verb_kind = words::VerbKind::unknown,
                    .lexical_frequency = words::LexicalFrequency::unknown,
                    .rule_frequency = words::RuleFrequency::unknown,
                    .has_rule = false,
                    .enclitic_que = false,
                    .derivation = "artificial-roman-numeral",
                    .assessment = assessment,
                    .span_role = Candidate::SpanRole::single,
                    .span_partner = std::nullopt,
                    .compound_pair = std::nullopt,
                    .probability = std::nullopt,
                    .origins = {word.lexical.size() + position},
                });
            },
            word.artificial[position]);
    }
    merge_equivalent_candidates(candidates);
    return candidates;
}

// A verbal compound consumes two lexical tokens in the core. Preserve both
// surface nodes for dependency parsing by adding a coupled head/auxiliary
// candidate pair instead of collapsing the token sequence.
void add_compounds(const words::Database &database,
                   const std::span<const words::CompoundAnalysisIR> compounds,
                   const std::size_t token, std::size_t &next_pair,
                   ReadingLattice &lattice) {
    auto &heads = lattice.candidates[token];
    auto &auxiliaries = lattice.candidates[token + 1U];
    for (std::size_t origin = 0; origin < compounds.size(); ++origin) {
        const auto &analysis = compounds[origin];
        const auto &lexeme = database.lexeme(analysis.lexeme);
        const auto pair = next_pair++;
        heads.push_back(Candidate{
            .source_index = heads.size(),
            .lemma = words::citation_lemma(database, lexeme,
                                           lattice.tokens[token].lookup),
            .part = words::PartOfSpeech::verb,
            .morphology = analysis.morphology,
            .verb_kind = lexeme.verb_kind,
            .lexical_frequency = lexeme.frequency,
            .rule_frequency =
                analysis.source_rule
                    ? database.rule(*analysis.source_rule).frequency
                    : words::RuleFrequency::unknown,
            .has_rule = analysis.source_rule.has_value(),
            .enclitic_que = false,
            .derivation = "verbal-compound",
            .assessment = analysis.assessment,
            .span_role = Candidate::SpanRole::compound_head,
            .span_partner = token + 1U,
            .compound_pair = pair,
            .probability = std::nullopt,
            .origins = {origin},
        });
        auxiliaries.push_back(Candidate{
            .source_index = auxiliaries.size(),
            .lemma = "sum",
            .part = words::PartOfSpeech::verb,
            .morphology = words::InvariableMorphology{},
            .verb_kind = words::VerbKind::to_be,
            .lexical_frequency = words::LexicalFrequency::unknown,
            .rule_frequency = words::RuleFrequency::unknown,
            .has_rule = false,
            .enclitic_que = false,
            .derivation = "compound-auxiliary",
            .assessment = analysis.assessment,
            .span_role = Candidate::SpanRole::compound_auxiliary,
            .span_partner = token,
            .compound_pair = pair,
            .probability = std::nullopt,
            .origins = {origin},
        });
    }
}

} // namespace

void merge_equivalent_candidates(std::vector<Candidate> &candidates) {
    const auto equivalent = [](const Candidate &left, const Candidate &right) {
        return left.part == right.part && left.lemma == right.lemma &&
               left.verb_kind == right.verb_kind &&
               left.enclitic_que == right.enclitic_que &&
               morphology_features(left.morphology) ==
                   morphology_features(right.morphology);
    };
    const auto preference = [](const Candidate &candidate) {
        return std::pair{prior_score(candidate),
                         candidate.assessment.whitaker_trim.accepted()};
    };
    std::vector<Candidate> merged;
    merged.reserve(candidates.size());
    for (auto &candidate : candidates) {
        const auto found =
            std::ranges::find_if(merged, [&](const Candidate &kept) {
                return equivalent(kept, candidate);
            });
        if (found == merged.end()) {
            merged.push_back(std::move(candidate));
            continue;
        }
        auto origins = std::move(found->origins);
        origins.insert(origins.end(), candidate.origins.begin(),
                       candidate.origins.end());
        if (preference(candidate) > preference(*found)) {
            *found = std::move(candidate);
        }
        found->origins = std::move(origins);
    }
    for (std::size_t index = 0; index < merged.size(); ++index) {
        merged[index].source_index = index;
    }
    candidates = std::move(merged);
}

std::vector<Token> tokenize(const std::string_view text) {
    std::vector<Token> result;
    words::TextTokenCursor cursor{text};
    while (const auto token = cursor.next()) {
        result.push_back(Token{
            .surface = std::string{token->text},
            .lookup = std::string{token->text},
            .byte_begin = token->byte_begin,
            .byte_end = token->byte_end,
            .boundary_after = token->boundary_after,
        });
    }
    return result;
}

double frequency_weight(const words::LexicalFrequency frequency) noexcept {
    constexpr std::array weights{
        std::pair{words::LexicalFrequency::very_frequent, 11.0},
        std::pair{words::LexicalFrequency::frequent, 10.0},
        std::pair{words::LexicalFrequency::common, 9.0},
        std::pair{words::LexicalFrequency::lesser, 8.0},
        std::pair{words::LexicalFrequency::uncommon, 7.0},
        std::pair{words::LexicalFrequency::very_rare, 6.0},
        std::pair{words::LexicalFrequency::inscription, 5.0},
        std::pair{words::LexicalFrequency::graffiti, 4.0},
        std::pair{words::LexicalFrequency::pliny, 5.0},
    };
    const auto found = std::ranges::find(
        weights, frequency, &std::pair<words::LexicalFrequency, double>::first);
    return found == weights.end() ? 0.0 : found->second;
}

double frequency_weight(const words::RuleFrequency frequency) noexcept {
    constexpr std::array weights{
        std::pair{words::RuleFrequency::most_frequent, 5.5},
        std::pair{words::RuleFrequency::sometimes, 5.0},
        std::pair{words::RuleFrequency::uncommon, 4.5},
        std::pair{words::RuleFrequency::infrequent, 4.0},
        std::pair{words::RuleFrequency::rare, 3.5},
        std::pair{words::RuleFrequency::very_rare, 3.0},
        std::pair{words::RuleFrequency::inscription, 2.5},
        std::pair{words::RuleFrequency::reserved_m, 0.0},
        std::pair{words::RuleFrequency::reserved_n, 0.0},
    };
    const auto found = std::ranges::find(
        weights, frequency, &std::pair<words::RuleFrequency, double>::first);
    return found == weights.end() ? 0.0 : found->second;
}

double prior_score(const Candidate &candidate) noexcept {
    // UNIQUES has no fabricated inflection rule. Its absence is not an
    // unknown-frequency penalty; treat it like an ordinary common rule.
    const bool unique =
        candidate.rule_frequency == words::RuleFrequency::unknown &&
        !candidate.has_rule;
    return frequency_weight(candidate.lexical_frequency) +
           (unique ? unique_form_weight
                   : frequency_weight(candidate.rule_frequency)) +
           (is_finite(candidate.morphology) ? finite_verb_weight : 0.0);
}

ReadingLattice
make_readings(const words::Database &database, std::vector<Token> tokens,
              const std::span<const words::QueryResult> results,
              const std::map<std::size_t, words::QueryResult> &replaced) {
    struct Compounds final {
        std::size_t token{};
        std::span<const words::CompoundAnalysisIR> analyses;
    };
    ReadingLattice lattice;
    lattice.tokens = std::move(tokens);
    lattice.candidates.reserve(lattice.tokens.size());
    std::vector<Compounds> compounds;
    const auto add_word = [&](WordAnalyses word) {
        const auto token = lattice.candidates.size();
        if (token >= lattice.tokens.size()) {
            throw std::invalid_argument{"results do not match the tokens"};
        }
        if (const auto found = replaced.find(token); found != replaced.end()) {
            word = {.lexical = found->second.analyses,
                    .artificial = found->second.artificial_analyses};
        }
        lattice.candidates.push_back(
            word_readings(database, lattice.tokens[token].lookup, word));
    };
    for (const auto &result : results) {
        const auto token = lattice.candidates.size();
        // A compound keeps the analyses of both of its words.
        if (!result.compound_analyses.empty() && !replaced.contains(token) &&
            !replaced.contains(token + 1U)) {
            compounds.push_back(
                {.token = token, .analyses = result.compound_analyses});
        }
        if (result.independent_tokens.empty()) {
            add_word({.lexical = result.analyses,
                      .artificial = result.artificial_analyses});
        }
        for (const auto &word : result.independent_tokens) {
            add_word({.lexical = word.analyses,
                      .artificial = word.artificial_analyses});
        }
    }
    if (lattice.candidates.size() != lattice.tokens.size()) {
        throw std::invalid_argument{"results do not match the tokens"};
    }
    std::size_t next_pair{};
    for (const auto &[token, analyses] : compounds) {
        if (token + 1U >= lattice.tokens.size()) {
            throw std::invalid_argument{"compound without a second word"};
        }
        add_compounds(database, analyses, token, next_pair, lattice);
    }
    return lattice;
}

// A word missing from the dictionary must not discard the sentence. The
// wildcard has unknown nominal features: it can complete a preposition, but
// never counts as positive evidence of agreement.
void fill_unknown_tokens(ReadingLattice &lattice) {
    for (std::size_t token = 0; token < lattice.candidates.size(); ++token) {
        if (!lattice.candidates[token].empty()) {
            continue;
        }
        words::MorphologicalAssessmentIR assessment;
        assessment.generated_by_whitaker = false;
        lattice.candidates[token].push_back(Candidate{
            .source_index = 0U,
            .lemma = lattice.tokens[token].lookup,
            .part = words::PartOfSpeech::unknown,
            .morphology = words::NounMorphology{},
            .verb_kind = words::VerbKind::unknown,
            .lexical_frequency = words::LexicalFrequency::unknown,
            .rule_frequency = words::RuleFrequency::unknown,
            .has_rule = false,
            .enclitic_que = false,
            .derivation = "unknown-token",
            .assessment = assessment,
            .span_role = Candidate::SpanRole::single,
            .span_partner = std::nullopt,
            .compound_pair = std::nullopt,
            .probability = std::nullopt,
            .origins = {},
        });
    }
}

bool is_abbreviation(const Token &token) {
    const auto &text = token.surface;
    return !text.empty() && text.front() >= 'A' && text.front() <= 'Z' &&
           (text.size() <= 2U || text == "Sex" || text == "Ser") &&
           !words::has_any_flag(token.boundary_after.flags,
                                words::BoundaryFlag::comma |
                                    words::BoundaryFlag::semicolon |
                                    words::BoundaryFlag::colon);
}

crf::Sentence crf::make_sentence(const ReadingLattice &lattice) {
    Sentence sentence;
    sentence.reserve(lattice.tokens.size());
    for (std::size_t token = 0; token < lattice.tokens.size(); ++token) {
        auto &entry = sentence.emplace_back(crf::Token{
            .form = crf::normalize(lattice.tokens[token].lookup),
            .break_after =
                is_abbreviation(lattice.tokens[token])
                    ? crf::Break::none
                    : crf::classify(lattice.tokens[token].boundary_after.flags),
            .candidates = {}});
        entry.candidates.reserve(lattice.candidates[token].size());
        for (const auto &candidate : lattice.candidates[token]) {
            entry.candidates.push_back(crf::Candidate{
                .part = candidate.part,
                .features = morphology_features(candidate.morphology),
                .verb_kind = candidate.verb_kind,
                .lexical_frequency = candidate.lexical_frequency,
                .rule_frequency = candidate.rule_frequency,
                .span_role = static_cast<crf::SpanRole>(
                    std::to_underlying(candidate.span_role)),
                .compound_pair = candidate.compound_pair,
                .enclitic_que = candidate.enclitic_que,
                .trim_compatible =
                    candidate.assessment.whitaker_trim.accepted(),
                .derivation = candidate.derivation,
                .lemma = crf::normalize(candidate.lemma),
                .manual_score = prior_score(candidate),
            });
        }
    }
    return sentence;
}

crf::Sentence crf::make_sentence(const words::Engine &engine,
                                 const std::string_view text,
                                 const words::AnalysisOptions options) {
    const auto results = engine.analyze_line(text, options);
    auto lattice = make_readings(engine.database(), tokenize(text), results);
    fill_unknown_tokens(lattice);
    return make_sentence(lattice);
}

} // namespace parsers
