#include "treebank.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <map>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace parsers::treebank {
namespace {

constexpr std::size_t minimum_tokens{2U};
constexpr std::size_t maximum_tokens{40U};
constexpr std::size_t column_count{10U};

using Attributes = std::map<std::string, std::string, std::less<>>;

struct Row final {
    std::size_t id{};
    std::size_t head{};
    std::string form;
    std::string lemma;
    std::string upos;
    std::string relation; // without subtype
    Attributes features;
    Attributes misc;
};

struct Block final {
    std::vector<Row> rows;
    // First word of a multiword token -> last word and surface form.
    std::map<std::size_t, std::pair<std::size_t, std::string>> multiword;
    std::string id;
};

[[nodiscard]] std::vector<std::string_view> split(const std::string_view text,
                                                  const char separator) {
    std::vector<std::string_view> parts;
    for (const auto part : std::views::split(text, separator)) {
        parts.emplace_back(part.begin(), part.end());
    }
    return parts;
}

[[nodiscard]] std::size_t parse_index(const std::string_view text) {
    std::size_t value{};
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::runtime_error{"invalid CoNLL-U index: " + std::string{text}};
    }
    return value;
}

[[nodiscard]] Attributes parse_attributes(const std::string_view text) {
    Attributes result;
    for (const auto item : split(text, '|')) {
        const auto equals = item.find('=');
        if (equals != std::string_view::npos) {
            result.emplace(item.substr(0U, equals), item.substr(equals + 1U));
        }
    }
    return result;
}

[[nodiscard]] std::string_view attribute(const Attributes &attributes,
                                         const std::string_view name) {
    const auto found = attributes.find(name);
    return found == attributes.end() ? std::string_view{} : found->second;
}

template <typename T, std::size_t Size>
using Names = std::array<std::pair<std::string_view, T>, Size>;

template <typename T, std::size_t Size>
[[nodiscard]] std::optional<T> lookup(const Names<T, Size> &names,
                                      const std::string_view value) {
    const auto found =
        std::ranges::find(names, value, &std::pair<std::string_view, T>::first);
    return found == names.end() ? std::nullopt : std::optional{found->second};
}

// A present but unmapped value becomes `unknown`, which matches no reading.
template <typename T, std::size_t Size>
[[nodiscard]] std::optional<T> one_of(const Attributes &attributes,
                                      const std::string_view name,
                                      const Names<T, Size> &names) {
    const auto value = attribute(attributes, name);
    return value.empty()
               ? std::nullopt
               : std::optional{lookup(names, value).value_or(T::unknown)};
}

template <typename T, std::size_t Size>
[[nodiscard]] std::vector<T> any_of(const Attributes &attributes,
                                    const std::string_view name,
                                    const Names<T, Size> &names) {
    std::vector<T> result;
    for (const auto item : split(attribute(attributes, name), ',')) {
        if (const auto value = lookup(names, item)) {
            result.push_back(*value);
        }
    }
    return result;
}

constexpr Names<words::GrammaticalCase, 7U> case_names{{
    {"Nom", words::GrammaticalCase::nominative},
    {"Voc", words::GrammaticalCase::vocative},
    {"Gen", words::GrammaticalCase::genitive},
    {"Loc", words::GrammaticalCase::locative},
    {"Dat", words::GrammaticalCase::dative},
    {"Abl", words::GrammaticalCase::ablative},
    {"Acc", words::GrammaticalCase::accusative},
}};
constexpr Names<words::Gender, 3U> gender_names{{
    {"Masc", words::Gender::masculine},
    {"Fem", words::Gender::feminine},
    {"Neut", words::Gender::neuter},
}};
constexpr Names<words::GrammaticalNumber, 2U> number_names{{
    {"Sing", words::GrammaticalNumber::singular},
    {"Plur", words::GrammaticalNumber::plural},
}};
constexpr Names<words::Degree, 4U> degree_names{{
    {"Pos", words::Degree::positive},
    {"Cmp", words::Degree::comparative},
    {"Sup", words::Degree::superlative},
    {"Abs", words::Degree::superlative},
}};
constexpr Names<words::Voice, 2U> voice_names{{
    {"Act", words::Voice::active},
    {"Pass", words::Voice::passive},
}};
constexpr Names<words::Mood, 3U> mood_names{{
    {"Ind", words::Mood::indicative},
    {"Sub", words::Mood::subjunctive},
    {"Imp", words::Mood::imperative},
}};
constexpr Names<words::Person, 3U> person_names{{
    {"1", words::Person::first},
    {"2", words::Person::second},
    {"3", words::Person::third},
}};
constexpr Names<VerbForm, 6U> verb_form_names{{
    {"Fin", VerbForm::finite},
    {"Inf", VerbForm::infinitive},
    {"Part", VerbForm::participle},
    {"Gdv", VerbForm::gerundive},
    {"Ger", VerbForm::gerund},
    {"Sup", VerbForm::supine},
}};

// UD spreads the Latin tenses over Tense and Aspect. ITTB also records the
// traditional name, which is unambiguous.
[[nodiscard]] std::vector<words::Tense> tenses(const Row &row) {
    using enum words::Tense;
    const auto aspect = attribute(row.features, "Aspect");
    const bool perfective = aspect == "Perf";
    if (const auto name = attribute(row.misc, "TraditionalTense");
        !name.empty()) {
        if (name == "Futurum") {
            return {perfective ? future_perfect : future};
        }
        constexpr Names<words::Tense, 4U> names{{
            {"Praesens", present},
            {"Imperfectum", imperfect},
            {"Perfectum", perfect},
            {"Plusquamperfectum", pluperfect},
        }};
        return {lookup(names, name).value_or(future_perfect)};
    }
    const auto tense = attribute(row.features, "Tense");
    if (tense == "Pres") {
        return {present};
    }
    if (tense == "Past") {
        if (perfective) {
            return {perfect};
        }
        return aspect == "Imp" ? std::vector{imperfect}
                               : std::vector{imperfect, perfect};
    }
    if (tense == "Pqp") {
        return {pluperfect};
    }
    if (tense == "Fut") {
        return {perfective ? future_perfect : future};
    }
    return {};
}

[[nodiscard]] VerbForm verb_form(const Row &row) {
    const auto name = attribute(row.features, "VerbForm");
    if (name.empty()) {
        return VerbForm::none;
    }
    const auto traditional = attribute(row.misc, "TraditionalMood");
    if (traditional == "Gerundivum") {
        return VerbForm::gerundive;
    }
    if (traditional == "Gerundium") {
        return VerbForm::gerund;
    }
    return lookup(verb_form_names, name).value_or(VerbForm::other);
}

[[nodiscard]] GoldToken gold_token(const Row &row, std::string form,
                                   const Block &block) {
    GoldToken token;
    token.form = std::move(form);
    token.lemma = row.lemma;
    token.upos = row.upos;
    token.verb_form = verb_form(row);
    token.cases = any_of(row.features, "Case", case_names);
    token.genders = any_of(row.features, "Gender", gender_names);
    token.number = one_of(row.features, "Number", number_names);
    token.degree = one_of(row.features, "Degree", degree_names);
    if (token.verb_form != VerbForm::none) {
        token.tenses = tenses(row);
        token.voice = one_of(row.features, "Voice", voice_names);
        token.mood = one_of(row.features, "Mood", mood_names);
        token.person = one_of(row.features, "Person", person_names);
    }
    if (row.upos == "ADP") {
        const auto head = std::ranges::find(block.rows, row.head, &Row::id);
        if (head != block.rows.end()) {
            token.governed_cases = any_of(head->features, "Case", case_names);
        }
    }
    return token;
}

[[nodiscard]] bool is_detached_enclitic(const std::string_view form) {
    const auto normalized = crf::normalize(form);
    return normalized == "que" || normalized == "ue";
}

// UD makes the predicate the head and hangs the copula from it. The parser
// does the opposite when the copula is finite, as traditional grammars do.
void promote_finite_copulas(std::vector<Row> &rows) {
    constexpr std::array<std::string_view, 10> clausal{
        "nsubj", "csubj", "advmod",    "advcl",    "mark",
        "cc",    "obl",   "discourse", "vocative", "conj"};
    for (auto &copula : rows) {
        if (copula.relation != "cop" ||
            attribute(copula.features, "VerbForm") != "Fin") {
            continue;
        }
        const auto predicate = std::ranges::find(rows, copula.head, &Row::id);
        if (predicate == rows.end()) {
            continue;
        }
        for (auto &row : rows) {
            if (row.head == predicate->id && row.id != copula.id &&
                std::ranges::contains(clausal, row.relation)) {
                row.head = copula.id;
            }
        }
        copula.head = predicate->head;
        copula.relation = predicate->relation;
        predicate->head = copula.id;
        predicate->relation = "predicative";
    }
}

[[nodiscard]] std::vector<GoldToken> surface_tokens(const Block &block) {
    constexpr std::array<std::string_view, 4> attached{"CCONJ", "ADP", "PART",
                                                       "PUNCT"};
    std::vector<GoldToken> tokens;
    std::vector<std::size_t> content_words;
    std::map<std::size_t, std::size_t> token_of_word;
    const auto &rows = block.rows;
    for (std::size_t index = 0; index < rows.size();) {
        const auto &row = rows[index];
        if (const auto found = block.multiword.find(row.id);
            found != block.multiword.end()) {
            const auto &[last, surface] = found->second;
            const auto *content = &row;
            bool chosen{};
            for (; index < rows.size() && rows[index].id <= last; ++index) {
                token_of_word[rows[index].id] = tokens.size();
                if (!chosen &&
                    !std::ranges::contains(attached, rows[index].upos)) {
                    content = &rows[index];
                    chosen = true;
                }
            }
            tokens.push_back(gold_token(*content, surface, block));
            content_words.push_back(content->id);
            continue;
        }
        ++index;
        if (row.upos == "PUNCT") {
            constexpr std::string_view marks{",.;:?!()-\"'"};
            if (!tokens.empty() &&
                row.form.find_first_not_of(marks) == std::string::npos) {
                tokens.back().punctuation += row.form;
            }
            continue;
        }
        auto surface = row.form;
        token_of_word[row.id] = tokens.size();
        content_words.push_back(row.id);
        // PROIEL splits "-que" without a multiword line.
        if (index < rows.size() && is_detached_enclitic(rows[index].form)) {
            surface += rows[index].form.starts_with('-')
                           ? rows[index].form.substr(1U)
                           : rows[index].form;
            token_of_word[rows[index].id] = tokens.size();
            ++index;
        }
        tokens.push_back(gold_token(row, std::move(surface), block));
    }
    auto converted = rows;
    promote_finite_copulas(converted);
    for (std::size_t token = 0; token < tokens.size(); ++token) {
        const auto row =
            std::ranges::find(converted, content_words[token], &Row::id);
        const auto head = token_of_word.find(row->head);
        if (row->head == 0U) {
            tokens[token].arc = {
                .known = true, .head = std::nullopt, .label = "root"};
        } else if (head != token_of_word.end() && head->second != token) {
            tokens[token].arc = {
                .known = true, .head = head->second, .label = row->relation};
        }
    }
    return tokens;
}

[[nodiscard]] bool is_word(const std::string_view form) {
    return !form.empty() && std::ranges::all_of(form, [](const char letter) {
        return (letter >= 'a' && letter <= 'z') ||
               (letter >= 'A' && letter <= 'Z') ||
               static_cast<unsigned char>(letter) >= 0x80U;
    });
}

void finish_block(Import &result, Block &block, const std::string &source) {
    if (!block.rows.empty()) {
        auto tokens = surface_tokens(block);
        if (tokens.size() < minimum_tokens || tokens.size() > maximum_tokens) {
            ++result.skipped_length;
        } else if (!std::ranges::all_of(tokens, is_word, &GoldToken::form)) {
            ++result.skipped_symbols;
        } else {
            GoldSentence sentence{.id = block.id,
                                  .source = source,
                                  .text = {},
                                  .tokens = std::move(tokens)};
            for (const auto &token : sentence.tokens) {
                sentence.text += (sentence.text.empty() ? "" : " ");
                sentence.text += token.form + token.punctuation;
            }
            result.sentences.push_back(std::move(sentence));
        }
    }
    block = {};
}

[[nodiscard]] bool is_invariable(const std::string_view upos) {
    constexpr std::array<std::string_view, 6> names{"ADV",  "CCONJ", "SCONJ",
                                                    "PART", "INTJ",  "ADP"};
    return std::ranges::contains(names, upos);
}

template <typename T>
[[nodiscard]] bool conflicts(const std::optional<T> &gold, const T value) {
    return gold && value != T::unknown && *gold != value;
}

template <typename T>
[[nodiscard]] bool excludes(const std::vector<T> &gold, const T value) {
    return !gold.empty() && value != T::unknown &&
           !std::ranges::contains(gold, value);
}

[[nodiscard]] bool matches_verb(const GoldToken &gold,
                                const crf::Candidate &candidate) {
    const auto &value = candidate.features;
    if (candidate.part != words::PartOfSpeech::verb ||
        candidate.span_role == crf::SpanRole::compound_head) {
        return false;
    }
    if (gold.verb_form == VerbForm::infinitive) {
        if (value.mood != words::Mood::infinitive) {
            return false;
        }
    } else if ((gold.mood && *gold.mood != value.mood) ||
               conflicts(gold.person, value.person) ||
               conflicts(gold.number, value.number)) {
        return false;
    }
    // WORDS lists deponents as passive; treebanks disagree on their voice.
    const bool deponent = candidate.verb_kind == words::VerbKind::deponent ||
                          candidate.verb_kind == words::VerbKind::semideponent;
    return !excludes(gold.tenses, value.tense) &&
           (deponent || !conflicts(gold.voice, value.voice));
}

[[nodiscard]] bool matches_nominal(const GoldToken &gold,
                                   const crf::Candidate &candidate) {
    using enum words::PartOfSpeech;
    const auto &value = candidate.features;
    const bool gerundial = gold.verb_form == VerbForm::gerundive ||
                           gold.verb_form == VerbForm::gerund;
    if (candidate.span_role == crf::SpanRole::compound_head) {
        return gold.verb_form == VerbForm::participle &&
               (!gold.number || *gold.number == value.number) &&
               value.voice == words::Voice::passive;
    }
    if (is_invariable(gold.upos)) {
        return false;
    }
    if (gold.cases.empty()) {
        return (candidate.part == numeral && gold.upos == "NUM") ||
               (gold.verb_form == VerbForm::gerund &&
                candidate.part == participle &&
                value.tense == words::Tense::future);
    }
    if (excludes(gold.cases, value.grammatical_case) ||
        conflicts(gold.number, value.number)) {
        return false;
    }
    if (value.gender == words::Gender::common
            ? gold.genders == std::vector{words::Gender::neuter}
            : excludes(gold.genders, value.gender)) {
        return false;
    }
    if (gold.degree && *gold.degree != words::Degree::positive &&
        *gold.degree != words::Degree::unknown &&
        conflicts(gold.degree, value.degree)) {
        return false;
    }
    if (candidate.part != participle) {
        return true;
    }
    if (gerundial) {
        return (value.tense == words::Tense::future ||
                value.tense == words::Tense::unknown) &&
               value.voice == words::Voice::passive;
    }
    return gold.verb_form != VerbForm::participle ||
           (!excludes(gold.tenses, value.tense) &&
            (value.tense != words::Tense::future || !gold.voice ||
             *gold.voice == value.voice));
}

[[nodiscard]] bool matches(const GoldToken &gold,
                           const crf::Candidate &candidate) {
    using enum words::PartOfSpeech;
    if (candidate.span_role == crf::SpanRole::compound_auxiliary) {
        return gold.upos == "AUX" || crf::normalize(gold.lemma) == "sum";
    }
    if (gold.verb_form == VerbForm::finite ||
        gold.verb_form == VerbForm::infinitive) {
        return matches_verb(gold, candidate);
    }
    if (gold.verb_form == VerbForm::supine) {
        return candidate.part == supine;
    }
    constexpr std::array nominal{noun, adjective, pronoun,
                                 pack, numeral,   participle};
    constexpr std::array invariable{adverb, conjunction, interjection, tackon};
    if (candidate.span_role == crf::SpanRole::compound_head ||
        std::ranges::contains(nominal, candidate.part)) {
        return matches_nominal(gold, candidate);
    }
    if (candidate.part == preposition) {
        return gold.upos == "ADP" &&
               (gold.governed_cases.empty() ||
                std::ranges::contains(gold.governed_cases,
                                      candidate.features.governs_case));
    }
    return std::ranges::contains(invariable, candidate.part) &&
           is_invariable(gold.upos);
}

[[nodiscard]] bool same_part(const GoldToken &gold,
                             const words::PartOfSpeech part) {
    using enum words::PartOfSpeech;
    const auto upos = std::string_view{gold.upos};
    if (part == participle && (gold.verb_form == VerbForm::participle ||
                               gold.verb_form == VerbForm::gerundive ||
                               gold.verb_form == VerbForm::gerund)) {
        return true;
    }
    const auto among =
        [&](const std::initializer_list<words::PartOfSpeech> parts) {
            return std::ranges::contains(parts, part);
        };
    return ((upos == "NOUN" || upos == "PROPN") && among({noun})) ||
           (upos == "ADJ" && among({adjective})) ||
           (upos == "DET" && among({pronoun, pack, adjective})) ||
           (upos == "PRON" && among({pronoun, pack})) ||
           (upos == "NUM" && among({numeral})) ||
           (upos == "VERB" && among({verb, participle, supine})) ||
           (upos == "AUX" && among({verb, participle})) ||
           (upos == "ADV" && among({adverb})) ||
           (upos == "ADP" && among({preposition})) ||
           ((upos == "CCONJ" || upos == "SCONJ") && among({conjunction})) ||
           (upos == "PART" && among({adverb, conjunction})) ||
           (upos == "INTJ" && among({interjection}));
}

[[nodiscard]] bool gradable(const GoldToken &gold) {
    constexpr std::array<std::string_view, 5> inflected{"NOUN", "PROPN", "ADJ",
                                                        "PRON", "DET"};
    return gold.upos != "X" && gold.upos != "SYM" &&
           (!gold.cases.empty() || gold.verb_form != VerbForm::none ||
            !std::ranges::contains(inflected, gold.upos));
}

} // namespace

std::string plain_text(const GoldSentence &sentence) {
    std::string text;
    for (const auto &token : sentence.tokens) {
        text += (text.empty() ? "" : " ") + token.form;
    }
    return text;
}

GoldSentence fragment(const GoldSentence &sentence, const std::size_t first,
                      const std::size_t count) {
    if (first > sentence.tokens.size() ||
        count > sentence.tokens.size() - first) {
        throw std::out_of_range{"fragment outside " + sentence.id};
    }
    GoldSentence result{
        .id = sentence.id, .source = sentence.source, .text = {}, .tokens = {}};
    const auto words = std::span{sentence.tokens}.subspan(first, count);
    result.tokens.assign(words.begin(), words.end());
    for (auto &token : result.tokens) {
        token.arc = {};
        token.punctuation.clear();
    }
    result.text = plain_text(result);
    return result;
}

Import load_conllu(const std::filesystem::path &path) {
    std::ifstream input{path};
    if (!input) {
        throw std::runtime_error{"cannot open treebank: " + path.string()};
    }
    Import result;
    Block block;
    std::string source;
    const auto comment = [](const std::string_view line,
                            const std::string_view name) {
        const auto equals = line.find('=');
        if (!line.starts_with("# " + std::string{name}) ||
            equals == std::string_view::npos) {
            return std::optional<std::string>{};
        }
        const auto value = line.substr(equals + 1U);
        const auto start = value.find_first_not_of(' ');
        return std::optional{std::string{
            start == std::string_view::npos ? "" : value.substr(start)}};
    };
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r')) {
            line.pop_back();
        }
        if (line.empty()) {
            finish_block(result, block, source);
            continue;
        }
        if (line.starts_with('#')) {
            if (const auto id = comment(line, "sent_id")) {
                block.id = *id;
            } else if (const auto name = comment(line, "source")) {
                source = *name;
            } else if (const auto document = comment(line, "newdoc")) {
                source = *document;
            }
            continue;
        }
        const auto columns = split(line, '\t');
        if (columns.size() < column_count) {
            throw std::runtime_error{"malformed CoNLL-U line in " +
                                     path.string() + ": " + line};
        }
        if (columns[0].contains('.')) {
            continue; // empty node of the enhanced graph
        }
        if (const auto dash = columns[0].find('-');
            dash != std::string_view::npos) {
            block.multiword.emplace(
                parse_index(columns[0].substr(0U, dash)),
                std::pair{parse_index(columns[0].substr(dash + 1U)),
                          std::string{columns[1]}});
            continue;
        }
        block.rows.push_back(
            Row{.id = parse_index(columns[0]),
                .head = columns[6] == "_" ? 0U : parse_index(columns[6]),
                .form = std::string{columns[1]},
                .lemma = std::string{columns[2]},
                .upos = std::string{columns[3]},
                .relation =
                    std::string{columns[7].substr(0U, columns[7].find(':'))},
                .features = parse_attributes(columns[5]),
                .misc = parse_attributes(columns[9])});
    }
    finish_block(result, block, source);
    return result;
}

std::vector<bool> align(const GoldToken &gold,
                        const std::span<const crf::Candidate> candidates) {
    if (!gradable(gold)) {
        return {};
    }
    // Prefer readings that also share lemma and part of speech; fall back to
    // the closest level the two dictionaries have in common.
    constexpr std::size_t unmatched{std::numeric_limits<std::size_t>::max()};
    const auto lemma = crf::normalize(gold.lemma);
    std::vector<std::size_t> tiers;
    tiers.reserve(candidates.size());
    for (const auto &candidate : candidates) {
        const bool part = same_part(gold, candidate.part);
        const bool same_lemma = candidate.lemma == lemma;
        tiers.push_back(!matches(gold, candidate) ? unmatched
                        : same_lemma              ? (part ? 0U : 1U)
                                                  : (part ? 2U : 3U));
    }
    const auto best = tiers.empty() ? unmatched : std::ranges::min(tiers);
    if (best == unmatched) {
        return {};
    }
    std::vector<bool> accepted;
    accepted.reserve(candidates.size());
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        // Both halves of a verbal compound restate the simple reading.
        const bool compound =
            best < 2U && tiers[index] < 2U &&
            candidates[index].span_role != crf::SpanRole::single;
        accepted.push_back(tiers[index] == best || compound);
    }
    return accepted;
}

} // namespace parsers::treebank
