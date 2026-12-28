// Built outside the project, once with the installed headers and once with
// `import words;`. An optional argument names a full WWDB image.
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#ifdef WORDS_TEST_MODULE
import words;
#else
#include <words/artificial.hpp>
#include <words/database.hpp>
#include <words/engine.hpp>
#include <words/json.hpp>
#include <words/lexeme.hpp>
#include <words/lexer.hpp>
#include <words/lifetime.hpp>
#include <words/model.hpp>
#include <words/projection.hpp>
#include <words/semantics.hpp>
#endif

namespace {

int fail(const char *message) {
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

} // namespace

int main(int argc, char **argv) {
    // Decomposed input exercises the Unicode backend archived in words_core.
    const auto surface = words::LatinLexer{}.lex("ma\xCC\x84lum");
    if (!surface || surface->lookup_ascii != "malum" ||
        surface->normalized_nfc != "m\xC4\x81lum") {
        return fail("the lexer did not normalize its input");
    }
    if (!words::has_any_flag(words::BoundaryFlag::comma |
                                 words::BoundaryFlag::dash,
                             words::BoundaryFlag::dash)) {
        return fail("the flag operators are unavailable");
    }
    if (words::Engine::create({})) {
        return fail("an empty database image was accepted");
    }
    if (argc < 2) {
        return 0;
    }

    std::ifstream input{argv[1], std::ios::binary};
    const std::string bytes{std::istreambuf_iterator<char>{input}, {}};
    std::vector<std::byte> image;
    image.reserve(bytes.size());
    for (const char byte : bytes) {
        image.push_back(static_cast<std::byte>(byte));
    }
    const auto engine = words::Engine::create(std::move(image));
    if (!engine) {
        return fail(engine.error().message.c_str());
    }
    const auto result = (*engine)->analyze("amo");
    if (result.status != words::QueryStatus::analyzed ||
        result.analyses.empty()) {
        return fail("amo was not analyzed");
    }
    const auto json = words::analysis_json_v4(**engine, result);
    if (json.find("\"schemaVersion\":4") == std::string::npos) {
        return fail("unexpected JSON document");
    }
    return 0;
}
