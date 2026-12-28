# WordsWASM

WordsWASM is a C++23 Latin morphological analysis engine derived from the
data and behaviour of William Whitaker's WORDS. It targets both native
applications and WebAssembly while preserving the Ada implementation as an
oracle for compatibility testing.

The project currently provides:

- UTF-8 input with macron/breve support and `æ`/`œ` expansion;
- typed morphological analysis and resolved search results;
- compact, validated WWDB datasets;
- separate full and search-only database profiles;
- a native command-line interface and an Embind browser API;
- lossless candidate results with historical/editorial qualifications instead
  of presentation filters;
- differential tests against the bundled Ada engine.

## Download

**[Try WordsWASM in your browser](https://fabio3rs.github.io/WordsWASM/)** ·
**[Download a release](https://github.com/Fabio3rs/WordsWASM/releases)** ·
**[Report an issue](https://github.com/Fabio3rs/WordsWASM/issues)** ·
**[Read the documentation](#documentation)**

GitHub Releases provide ready-to-run command-line binaries, the WWDB
databases, and a deployable JavaScript/WebAssembly bundle. In the filenames
below, `<tag>` is the release tag, for example `v1.0.0`.

| Download | Release asset | Use it for |
| --- | --- | --- |
| Linux x86-64 CLI | `words-cli-<tag>-linux-x86_64.tar.gz` | A fully static Linux command-line executable. |
| Linux ARM64 CLI | `words-cli-<tag>-linux-arm64.tar.gz` | A fully static Linux CLI for 64-bit ARM (AArch64). |
| Linux ARMHF CLI | `words-cli-<tag>-linux-armhf.tar.gz` | A fully static Linux CLI for 32-bit ARM with the hard-float ABI. |
| Windows x86-64 CLI | `words-cli-<tag>-windows-x86_64.zip` | A Windows command-line executable with no MinGW runtime DLL requirement. |
| macOS Intel CLI | `words-cli-<tag>-macos-x86_64.tar.gz` | Intel Macs. |
| macOS Apple silicon CLI | `words-cli-<tag>-macos-arm64.tar.gz` | M-series Macs. |
| Full database | `words-full-<tag>.wwdb` | Complete analysis and search, including dictionary meanings. |
| Search database | `words-search-<tag>.wwdb` | Smaller search results without dictionary meanings. |
| WebAssembly bundle | `words-web-<tag>.tar.gz` | Browser, Web Worker, or Node integration. |

The native CLI archives do **not** contain a database. Download either
`words-full-<tag>.wwdb` or `words-search-<tag>.wwdb` separately from the same
release. For normal CLI use, choose the uncompressed `.wwdb`; the `.br` and
`.gz` variants are precompressed HTTP representations intended for web
servers. Every CLI archive and the WebAssembly archive contains `LICENSE` and
`THIRD_PARTY_NOTICES.md`; the latter identifies the WORDS data lineage and the
licenses for bundled dependencies.

The release also includes `words-cli-<tag>.sha256` and
`words-assets-<tag>.sha256` for integrity verification. On Linux, verify
downloaded files from their directory with:

```sh
sha256sum --check words-cli-v1.0.0.sha256 --ignore-missing
sha256sum --check words-assets-v1.0.0.sha256 --ignore-missing
```

Replace `v1.0.0` in these and the following examples with the tag you
downloaded.

## npm packages

The WebAssembly library is published as `wordswasm` and includes the engine,
both database projections, manifests, and TypeScript declarations:

```sh
npm install wordswasm
```

```js
import {createBundledWordsAnalysisEngine} from "wordswasm";

const engine = await createBundledWordsAnalysisEngine();
console.log(engine.analyze("mālum"));
engine.dispose();
```

Node.js 20 or newer is supported. The convenience API reads package assets
in Node.js and fetches them in browsers, Workers, and bundler output. For a
database hosted elsewhere or already in memory, use the lower-level
`createWordsAnalysisEngine()` with one of `databaseUrl` or `databaseBytes`.

The optional native CLI installs independently and selects one matching
platform package automatically:

```sh
npm install -g wordswasm-cli
wordswasm mālum
```

It uses its bundled full database and human-readable output by default. Pass
`--format analysis-v4` or `--format search-v4` for JSON automation with suffix
quantity evidence. Version 3 remains available as a deprecated compatibility
format and may be changed or removed without a major-version bump.

Maintainers can follow the [npm publishing guide](docs/npm-publishing.md) for
the local bootstrap and GitHub OIDC release process.

The commands above select the stable `latest` release. For release candidates,
use `wordswasm@next` or `wordswasm-cli@next`. Applications that need
reproducible builds should pin an exact version. The package READMEs describe
[the WebAssembly API](npm/wordswasm/README.md) and
[the native CLI](npm/wordswasm-cli/README.md) in more detail.
The [versioning and compatibility policy](docs/versioning.md) defines the
stable 1.0 baseline and the relationship between package versions, JSON
schemas, WWDB, and `datasetId`. The native `words_core` C++ headers and
libraries remain experimental; 1.x does not promise C++ source or binary
compatibility between minor releases.

### Unicode behavior

The default native CLI uses the complete vendored utf8proc backend. The
default WebAssembly build has a smaller, finite backend tailored to the Latin
alphabet accepted by WordsWASM: it decodes UTF-8 strictly and supports the
project's ASCII, macron/breve, and `æ`/`œ` input rules, but it is not a
general-purpose Unicode normalizer. The public lexer contract is the same in
both builds; the compact backend is differentially tested against the full
backend for the accepted Latin domain and rejection behavior. Advanced builds
can select either backend with `WORDS_UNICODE_BACKEND=FULL|COMPACT`.

## Using the command-line interface

With the npm package, `wordswasm amamus` uses the bundled database and human
output by default. Select `--format analysis-v4` or `--format search-v4` when
you need JSON. The standalone `words_cli` examples below explicitly select
JSON and use a separately downloaded database.

### Standalone CLI: Linux and macOS

Extract the archive for your platform, enter the directory it creates, and
point the executable at the separately downloaded full database:

```sh
tar -xzf words-cli-v1.0.0-linux-x86_64.tar.gz
cd words-cli-v1.0.0-linux-x86_64
./words_cli \
  --database ../words-full-v1.0.0.wwdb \
  --format analysis-v4 \
  amamus
```

For Linux on ARM, substitute either the `linux-arm64` or `linux-armhf` archive
and directory name. For macOS, substitute either the `macos-arm64` or
`macos-x86_64` archive and directory name.

### Standalone CLI: Windows PowerShell

```powershell
Expand-Archive words-cli-v1.0.0-windows-x86_64.zip
Set-Location words-cli-v1.0.0-windows-x86_64\words-cli-v1.0.0-windows-x86_64
.\words_cli.exe `
  --database ..\..\words-full-v1.0.0.wwdb `
  --format analysis-v4 `
  amamus
```

The standalone `words_cli` requires an explicit database and format. Both
distributions support these output formats:

| Format | Compatible database | Output |
| --- | --- | --- |
| `analysis-v4` | `words-full` | Analyses with suffix quantity evidence and database-supported display forms. |
| `search-v4` | `words-full` or `words-search` | Search hits with suffix quantity evidence and database-supported display forms. |
| `analysis-v3` | `words-full` | Deprecated compatibility format; full analyses with the earlier display behavior. |
| `search-v3` | `words-full` or `words-search` | Deprecated compatibility format; compact hits with the earlier display behavior. |
| `human` | `words-full` | Readable analyses or tab-separated rows (`--human-style compact`). |

Only v4 is covered by the stable 1.x native JSON contract. V3 may be changed
or removed without a major-version bump. The binary may also accept older
development selectors; they are unsupported. New integrations should select
v4. Quote a phrase or line containing spaces; compounds recognized by the grammar are
returned as one unit, while independent words produce separate JSON lines:

```sh
./words_cli \
  --database ../words-full-v1.0.0.wwdb \
  --format analysis-v4 \
  "amo puellam"
```

For many queries, keep one database snapshot loaded and stream one query per
input line. With no positional text, stdin is the default stream source; use
`--input FILE` for a named file or `--input -` to select stdin explicitly:

```sh
printf 'amo\npuella\nmālum\n' | ./words_cli \
  --database ../words-full-v1.0.0.wwdb \
  --format analysis-v4
./words_cli --database ../words-full-v1.0.0.wwdb \
  --format analysis-v4 --input corpus.txt
```

`--pretty` indents JSON for terminal reading while keeping it valid JSON. If a
query produces multiple independent results, it emits one JSON array.
It is available only for a single command-line query; stream input always emits
one compact JSON value per non-empty input line: an object for one result or
an array for multiple results. `-i` is an alias for
`--input`, `--db` and `-f` remain aliases for `--database` and `--format`, and
`--batch-json-lines`/`--batch` remain legacy aliases for `--input -`. Run
`words_cli --help` (or `-h`) for the full reference, and `words_cli --version`
for the build version.
The npm wrapper provides the same `wordswasm --help` and `wordswasm --version`
commands before resolving its optional platform package. Its default output is
`human`; `--pretty` without an explicit format selects `analysis-v4`.
Human output displays quantity coverage (`none`, `partial`, or `complete`) per
reading. A displayed macron may come from the input where database evidence is
absent, so coverage does not claim a fully marked word.
For recognized two-token verb constructions, human output groups the construction
separately from independent token readings; compact rows identify them with
`unit=construction` and `unit=token:N`.

`--dataset-id` is optional for local use. Applications that persist or combine
IDs should pass the `datasetId` recorded in
`words-web-manifest-<tag>.json`, because lexeme and rule IDs are local to that
dataset. Invalid command input exits with status `2`; database or engine
failures exit with `3`; unexpected failures exit with `4`.

## Using the WebAssembly bundle

`words-web-<tag>.tar.gz` expands to a `words-web/` directory containing the
high-level `words-engine.mjs` API, the generated module and `.wasm`, TypeScript
declarations, both databases, and their manifests. Place that directory with
your web assets, then load the database named by its manifest:

```javascript
import {createWordsAnalysisEngine} from "./words-web/words-engine.mjs";

const assetBase = new URL("./words-web/", import.meta.url);
const manifest = await fetch(new URL("manifest.json", assetBase))
  .then((response) => response.json());

const engine = await createWordsAnalysisEngine({
  databaseUrl: new URL(manifest.databases.full.file, assetBase),
  datasetId: manifest.datasetId,
});

const result = engine.analyze("mālum");
const line = engine.analyzeLine("amo puellam");
console.log(result.hits[0].form.display, result.hits[0].form.quantity);
console.log(result, line);

engine.dispose();
```

Serve the files over HTTP rather than opening them through `file://`. A quick
local server, run from the directory containing your application and the
extracted `words-web/`, is:

```sh
python3 -m http.server 8000
```

Use `manifest.databases.search.file` with `engine.search()` or
`engine.searchLine()` when definitions are not needed. `analyze()` and
`analyzeLine()` require the full database. For the complete API, deployment
headers, and ownership rules, see the
[browser integration guide](whitakers-words/docs/webassembly-browser.md).
Browser schema v6 returns presentation-ready `form.display` and structured
quantity evidence through typed Embind structures; it does not serialize JSON
inside WASM. See [quantity-resolved returned forms](docs/quantity-resolved-forms.md).
Schema v6, WWDB 1.11, and the dataset provenance rules are defined by the
[versioning and compatibility policy](docs/versioning.md).

## Relationship to vanilla Whitaker's WORDS

WordsWASM is a behavioural port and data descendant of Whitaker's WORDS, not
the original Ada program compiled to WebAssembly. In this document, *vanilla
WORDS* means the console-oriented Ada code maintained in
[mk270/whitakers-words](https://github.com/mk270/whitakers-words).

There are consequently two implementations in this repository:

- the current product at the repository root: an instance-based C++23 library
  with native and WebAssembly frontends;
- [`whitakers-words/`](whitakers-words/): an Ada reference tree used as the
  source-data toolchain and compatibility oracle.

The bundled Ada tree is not a byte-for-byte pristine copy of vanilla WORDS.
This project adds `words_json` and its canonical JSON serializer to the Ada
tree solely as a deterministic adapter for differential testing; neither the
command nor the JSON contract belongs to vanilla WORDS. The morphological core
and its data lineage remain those of WORDS; the two Git origins are recorded in
[`whitakers-words/remotes.txt`](whitakers-words/remotes.txt).

WordsWASM does not expose Whitaker's destructive `Trim_Output` behavior as a
product option. Analyses that fail those historical presentation checks remain
available with `assessment.whitakerTrim` reasons. Medieval age/rewrite data and
reviewed source disagreements are likewise flags, never implicit instructions
to hide a candidate. See
[`docs/morphological-assessment.md`](docs/morphological-assessment.md).

### Architectural differences

| Concern | Vanilla Whitaker's WORDS | Current WordsWASM |
| --- | --- | --- |
| Program shape | A collection of Ada packages centred on an interactive console executable, plus separate dictionary-building tools. | A reusable `words_core` C++23 library, a separate native JSON presentation library and CLI, and an Emscripten/Embind frontend. |
| Runtime state | Package-level mutable arrays, fixed-capacity intermediate buffers, runtime parameters, and direct-access files opened during initialization. The design is not naturally reentrant. | An `Engine` owns a validated, immutable `Database` snapshot. Queries return owning typed results; database views are lifetime-bound to the engine, and independent engine instances do not share mutable analysis state. |
| Data layout | Human-edited sources are compiled by `makedict`, `makestem`, and `makeinfl` into `DICTFILE`, `STEMFILE`, `INDXFILE`, and `INFLECTS.SEC`; `ADDONS.LAT` and `UNIQUES.LAT` are also loaded at runtime. Some binary layouts depend on the historical Ada representation. | The packer converts the inherited lexical, inflection, addon, unique, rewrite, and quantity data into a versioned WWDB image. The loader validates its header, sections, IDs, enums, bounds, ordering, and checksum before publishing the snapshot. Full and search-only profiles keep the same dataset-local IDs. |
| Input model | The historical interface and data formats are ASCII/DOS-oriented and apply the traditional `i/j` and `u/v` lookup conventions. | A strict UTF-8 lexer validates and normalizes NFC/NFD input, preserves a presentation spelling, derives a separate ASCII lookup key, and carries macron/breve quantity per logical letter. |
| Analysis pipeline | Enumerate endings, derive candidate stems, search indexed stems, cross-check morphology, try bounded addons and spelling tricks, then filter and print. Intermediate meaning is distributed across `Parse_Record`, global arrays, addon markers, and presentation packages. | The same observable pipeline and its intentional derivational limits are preserved, but candidates, morphology, lexical identities, rewrites, derivation steps, quantities, and provenance are represented in a typed IR with strong IDs. |
| Result representation | Primarily formatted terminal/file output controlled by mutable user and developer parameters. | The engine uses a typed `QueryResult` internally. Native JSON and browser structs are separate, schema-tested projections; the WebAssembly boundary exposes neither JSON parsing nor raw allocator pointers. |
| Deployment | Native Ada executables built with GNAT/GPRbuild and accompanied by several runtime data files. | Native CMake targets or a modular ES/WebAssembly artifact for browser, Worker, and Node, initialized from one WWDB byte image. |
| Verification | Historical text fixtures exercise the Ada executable. | C++ unit tests, schema and browser-contract tests, data-pipeline tests, and corpus-level differential tests run the Ada implementation as an oracle. Deliberate differences are classified instead of silently changing compatibility. |

The algorithmic relationship can be summarized as follows:

```mermaid
flowchart LR
    S[WORDS source datasets] --> AG[Ada generator tools]
    AG --> AF[legacy runtime files]
    AF --> AO[vanilla Ada core]
    AO --> CON[original console output]
    AO --> J[project-added words_json adapter]

    S --> P[WWDB packer]
    P --> DB[validated immutable WWDB]
    DB --> C[words_core C++23]
    C --> CLI[native CLI / JSON]
    C --> WASM[Embind / WebAssembly]

    J -. differential comparison .-> C
```

### What the Git history shows

The repository began with a CMake/C++ skeleton in `dbb7b2f`. Commit `aa0eb48`
introduced the first complete native parser checkpoint: the typed model,
database loader, engine, JSON schemas, CLI, WebAssembly entry point, and
differential tests. Commit `7d4b50b` then imported the Ada tree and data
toolchain as a single snapshot while connecting the build, WWDB pipeline,
browser wrapper, and oracle tests. Later commits separated search and
presentation concerns (`298aec0`), moved shared semantics out of JSON and
versioned the browser protocol (`14f344f`), centralized the WWDB wire schema
(`caa32cc`), and expanded the typed morphological IR (`d8d76e7`).

This history explains the project boundary: the C++ engine evolved as a new
architecture beside the Ada oracle; it is not a sequence of mechanical Ada
source translations. Because the Ada directory was imported wholesale in
`7d4b50b`, this repository's log records the integration point, not the full
upstream Ada ancestry. Consult the two repositories listed in
[`remotes.txt`](whitakers-words/remotes.txt) for that earlier history.

A direct remote audit on 2026-09-01 makes the lineage more precise. The
project fork was at
[`222fcb2`](https://github.com/Fabio3rs/whitakers-words/commit/222fcb2150da2358f3c79672135a697f4c92fff6),
the upstream was at
[`1f2f0fb`](https://github.com/mk270/whitakers-words/commit/1f2f0fb0867a896d7b9284a03d615ed635d6f992),
and their common ancestor was
[`9b11477`](https://github.com/mk270/whitakers-words/commit/9b11477e53f4adfb17d6f6aa563669dc71e0a680).
At those revisions, upstream had 46 commits not in the fork and the fork had
one commit not in upstream. The vendored directory is therefore a locally
extended snapshot based on the fork's line, not a mirror of the current
upstream branch.

Neither remote contains `words_json`,
`List_Package.Canonical_JSON`, or `test/run-json-tests.py`. In the WordsWASM
history they first appear inside the snapshot imported by `7d4b50b`, together
with the deterministic `Initialize_Canonical_Engine` path. Comparing that
snapshot with the fork shows that these are local integration additions; the
main Ada morphology packages otherwise remain substantially inherited. The
same local layer also contains the WWDB packer, typed rewrite and quantity
data, browser-oriented design documents, and the later packon requirements.

## Building

The build order matters for tests and for a usable CLI. Generated Ada runtime
files, Ada executables, and WWDB images are intentionally not tracked by Git.

### Native binaries only

If a compatible WWDB will be obtained separately, the C++ library and CLI can
be compiled without GNAT or the Ada oracle:

```sh
git submodule update --init --recursive
cmake -S . -B build/native -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_TESTS=OFF
cmake --build build/native --target words_cli -j"$(nproc)"
```

This only builds the code. `words_cli` still needs a WWDB passed with
`--database`; no deployable `.wwdb` is committed to the repository.

For a static native CLI on Linux or MinGW, enable the distribution option as
well:

```sh
cmake -S . -B build/static -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=OFF \
  -DENABLE_STATIC_CLI=ON \
  -DENABLE_TESTS=OFF \
  -DENABLE_SANITIZERS=OFF
cmake --build build/static --target words_cli
```

`ENABLE_STATIC_CLI` produces a fully static executable on Linux. On MinGW it
statically links the project, libgcc, libstdc++, and winpthreads while retaining
only Windows system/UCRT DLL dependencies. macOS does not support a fully
static system executable, so the same option embeds the project and vendored
libraries while retaining only Apple system-library dependencies. The release
workflow verifies these properties before publishing each binary.

### Installing the C++ library

`cmake --install` installs `words_cli`, the static libraries, the public
headers, a CMake package, `wordswasm.pc`, and the C++ module interface.
`WORDS_BUILD_MODULE=ON` also builds the module for CMake consumers; it needs
CMake 3.28 or newer with Ninja or Visual Studio, and either GCC 15+ or
Clang 19+ with `clang-scan-deps`. GCC 14 also builds it, but its module support
is fragile; prefer the headers there.

```sh
cmake -S . -B build/sdk -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=gcc-15 \
  -DCMAKE_CXX_COMPILER=g++-15 \
  -DWORDS_BUILD_MODULE=ON \
  -DENABLE_TESTS=OFF
cmake --build build/sdk -j"$(nproc)"
cmake --install build/sdk --prefix "$HOME/.local/sdk"
```

With that prefix in `CMAKE_PREFIX_PATH`, link the target you need:

```cmake
find_package(wordswasm 1.0 CONFIG REQUIRED COMPONENTS module)
target_link_libraries(app PRIVATE wordswasm::module)
```

| Target | Provides |
| --- | --- |
| `wordswasm::core` | The analysis engine, through `<words/engine.hpp>` and related headers. |
| `wordswasm::json` | The engine plus `<words/json.hpp>`. |
| `wordswasm::module` | `import words;`, covering both. |

```cpp
#include <cstddef>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

import words;

int main(int argc, char **argv) {
    if (argc != 3) {
        return 2;
    }
    std::ifstream file{argv[1], std::ios::binary};
    const std::string bytes{std::istreambuf_iterator<char>{file}, {}};
    std::vector<std::byte> image;
    for (const char byte : bytes) {
        image.push_back(static_cast<std::byte>(byte));
    }

    const auto engine = words::Engine::create(std::move(image));
    if (!engine) {
        std::cerr << engine.error().message << '\n';
        return 1;
    }
    const auto result = (*engine)->analyze(argv[2]);
    std::cout << words::analysis_json_v4(**engine, result) << '\n';
}
```

The arguments are a full WWDB and a word. The package does not include a
database; use one from the matching release.

Other build systems can use pkg-config, with the installed `.pc` directory in
`PKG_CONFIG_PATH`. The same metadata lets `cxx_execute` find `import words;`:

```sh
g++-15 -std=c++23 app.cpp $(pkg-config --cflags --libs wordswasm)
```

This form uses the headers. `pkg-config --variable=cxx_module_words wordswasm`
prints the module interface to compile when importing it instead.

CPack archives the same installation. Run it from the build directory; the
source archive includes the submodules and copies the working tree, so create
it from a clean checkout:

```sh
cd build/sdk
cpack                                    # wordswasm-<version>-<system>.tar.gz
cpack -G DEB                             # wordswasm-dev package
cpack --config CPackSourceConfig.cmake   # source archive
```

Install and package rules are disabled in sanitizer builds, which include
`Debug` by default. The C++ API is
[experimental](docs/versioning.md#native-c-api-stability).

The supported distribution compiler floors are GCC 14 and LLVM 19. Newer
versions are supported; the CI exercises GCC 14 and LLVM 19 directly, while
the Windows MinGW job rejects older GCC versions explicitly.

`WORDS_UNICODE_BACKEND=AUTO|FULL|COMPACT` selects the private Unicode backend
used by `words_core`. `AUTO` keeps the complete vendored utf8proc backend in
native builds and selects the finite compact backend under Emscripten. `FULL`
and `COMPACT` force either implementation on both targets, which keeps release
selection separate from A/B verification. Both backends implement the same
accepted input behavior.

### Sanitizer builds

Sanitizers are test-only and are never enabled in published Release binaries.
On Linux and macOS, `ENABLE_SANITIZERS=ON` enables AddressSanitizer and
UndefinedBehaviorSanitizer (plus LeakSanitizer where available). On MSVC it
enables AddressSanitizer with debug information and non-incremental linking.
Sanitizers and `ENABLE_STATIC_CLI` must be built in separate build trees.

GoogleTest remains optional and no dependency is downloaded by default. A CI
or developer build may opt into the pinned fallback with `FETCH_GTEST=ON`:

```sh
cmake -S . -B build/sanitizers -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DENABLE_TESTS=ON \
  -DFETCH_GTEST=ON \
  -DENABLE_SANITIZERS=ON \
  -DENABLE_STATIC_CLI=OFF
cmake --build build/sanitizers --target words_tests
ctest --test-dir build/sanitizers -L unit --output-on-failure
```

If GTest is neither installed nor explicitly fetched, configuration continues
with a warning and disables the C++ test target.

### Complete native build and test suite

For a clean checkout, use this order:

```sh
git submodule update --init --recursive

# 1. Build the Ada oracle and generate its legacy runtime data.
make -C whitakers-words -j"$(nproc)" \
  GPRBUILD_OPTIONS="-j$(nproc)" all

# 2. Configure and build the C++ engine, tests, and packer.
cmake -S . -B build/native -G Ninja \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build/native \
  --target words_cli words_tests wwdb_poc_pack \
  -j"$(nproc)"

# 3. Generate both database profiles expected by the tests.
# The packer emits WWDB 1.11, the stable 1.0 database format.
mkdir -p whitakers-words/poc/compact-db/output
build/native/wwdb_poc_pack \
  whitakers-words \
  whitakers-words/poc/compact-db/output/words-poc-dense.wwdb \
  dense
build/native/wwdb_poc_pack \
  whitakers-words \
  whitakers-words/poc/compact-db/output/words-poc-search-only.wwdb \
  search-only

# 4. Run the complete native, differential, and data-pipeline suite.
ctest --test-dir build/native --output-on-failure
```

The database files are runtime fixtures, not CMake outputs. Building the
`wwdb_poc_pack` target creates the packer executable but does not run it, so
step 3 must not be omitted before the complete `ctest` invocation.

The main test prerequisites are:

- `words-poc-dense.wwdb`: C++ database/engine tests and the focused
  differential suite;
- both dense and search-only WWDBs: the corpus differential suite;
- `whitakers-words/bin/words_json`: the focused and corpus differential
  suites; it is produced by the Ada build;
- the packer plus the generated Ada data: the lexeme-import integration test,
  which creates additional temporary WWDBs itself.

Lexer, artificial-result, and browser-wrapper unit tests do not load these
fixtures, but the complete suite does. GTest is required for `words_tests`;
Python 3 and `jsonschema` are required for the differential and data-pipeline
tests. Node.js enables the browser-wrapper test.

The release CI also installs the generated npm tarballs in isolated consumers
on Linux and Windows. It runs the WASM API and native CLI on Node.js 20, then
executes a Vite production build in Chromium and a module Web Worker, checking
asset loading, initialization errors, and `dispose()`. The
[manual npm consumer workflow](.github/workflows/npm-consumer.yml) runs the
same checks against an exact version already published to the npm registry.

GNAT/GPRbuild are required for the Ada build. Emscripten is required for the
browser build; exporting and smoke-testing browser assets also requires the
generated WWDBs. See
[the browser documentation](whitakers-words/docs/webassembly-browser.md) for
the WebAssembly commands and deployment layout.

## Databases

The two deployable WWDB profiles share the same lexeme and rule IDs:

- `words-full.wwdb` includes morphology, metadata, and meanings;
- `words-search.wwdb` is intended for applications that already provide
  definitions from external dictionaries. It omits Whitaker's meanings but
  still resolves lemmas, parts of speech, morphology, flags, and stable IDs
  within the dataset that can be used by the application's search layer.

The format and data pipeline are described in
[the implementation overview](whitakers-words/docs/estado-implementacao.md).

### Optional presentation filters

The CLI accepts `--filter-trim=deponent-active-form` with v4, deprecated v3,
and human formats; use `--filter-trim=none` to explicitly keep all analyses.
The JS/WASM query methods
accept `{filters: {excludeWhitakerTrimReasons: ["deponent-active-form"]}}`.
Both default to no filtering and reuse the six existing trim reasons.
See [client filter behavior](docs/morphological-assessment.md#optional-client-filters)
for nested results, diagnostics, and the distinction from historical validity.

## Documentation

The detailed design notes are in
[`whitakers-words/docs/`](whitakers-words/docs/). They cover the Ada oracle,
the C++23 architecture, Unicode and vowel quantity, compact storage, browser
integration, and lexical enrichment.

The public compatibility baseline starts at stable 1.0 and is documented in
[versioning and compatibility](docs/versioning.md). Audit reports may describe
earlier development schemas and database images.

## Development disclosure

The architectural analyses, proofs of concept, documentation, and portions of
the proposed engine implementation in this project were developed with the
assistance of an LLM, OpenAI Codex. The original WORDS program and its lexical
data are the work of William Whitaker and their subsequent contributors.

## License

The original WordsWASM code is available under the
[MIT License](LICENSE), copyright 2026 Fabio R. Sluzala.

William Whitaker's WORDS source code and data under `whitakers-words/` retain
their original permissive license and attribution request. Default native CLI
distributions contain utf8proc/Unicode data and nlohmann/json; the default
WebAssembly distribution uses the project's compact Unicode backend. See
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for the complete notices,
source snapshots, and license texts; it is included with npm packages and
release archives.
