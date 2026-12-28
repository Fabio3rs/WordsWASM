# add_subdirectory(... SYSTEM) needs 3.25; WORDS_BUILD_MODULE needs 3.28.
cmake_minimum_required(VERSION 3.25)

# Keep VERSION in step with the release tag; it names the installed C++ package.
project(WordsWASM
    VERSION 1.0.0
    DESCRIPTION "Latin morphological analysis engine"
    HOMEPAGE_URL "https://github.com/Fabio3rs/WordsWASM"
    LANGUAGES C CXX
)

include(GNUInstallDirs)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "WordsWASM requires GCC 14 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND
       CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    message(FATAL_ERROR "WordsWASM requires LLVM Clang 19 or newer")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_C_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_EXTENSIONS OFF)

if(PROJECT_IS_TOP_LEVEL AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(SHOULD_ENABLE_SANITIZERS ON)
else()
    set(SHOULD_ENABLE_SANITIZERS OFF)
endif()

if(EMSCRIPTEN)
    message(STATUS "Building for WASM")
endif()

option(ENABLE_TESTS "Enable tests" ${PROJECT_IS_TOP_LEVEL})
option(ENABLE_SANITIZERS "Enable sanitizers" ${SHOULD_ENABLE_SANITIZERS})
option(ENABLE_WEB_COMPRESSION "Generate Brotli/Gzip compressed web assets when building with Emscripten" ON)
option(ENABLE_STATIC_CLI "Statically link the native CLI where the platform supports it" OFF)
option(FETCH_GTEST "Download GoogleTest when tests are enabled and it is not installed" OFF)
option(WORDS_WASM_PROFILING
    "Keep Wasm function names and expose benchmark-only bindings" OFF)
option(WORDS_WASM_SOURCE_MAPS
    "Generate Wasm source maps for source-level profiling" OFF)
option(WORDS_BUILD_MODULE "Build the C++ module (import words;)" OFF)
option(WORDS_INSTALL "Generate native install and package rules"
    ${PROJECT_IS_TOP_LEVEL})
set(WORDS_UNICODE_BACKEND "AUTO" CACHE STRING
    "Unicode backend used by words_core: AUTO, FULL, or COMPACT"
)
set_property(CACHE WORDS_UNICODE_BACKEND PROPERTY STRINGS AUTO FULL COMPACT)

message("Sanitizers: ${ENABLE_SANITIZERS}")

string(TOUPPER "${WORDS_UNICODE_BACKEND}" WORDS_UNICODE_BACKEND_NORMALIZED)
if(WORDS_UNICODE_BACKEND_NORMALIZED STREQUAL "AUTO")
    if(EMSCRIPTEN)
        set(WORDS_UNICODE_BACKEND_RESOLVED "COMPACT")
    else()
        set(WORDS_UNICODE_BACKEND_RESOLVED "FULL")
    endif()
elseif(WORDS_UNICODE_BACKEND_NORMALIZED MATCHES "^(FULL|COMPACT)$")
    set(WORDS_UNICODE_BACKEND_RESOLVED
        "${WORDS_UNICODE_BACKEND_NORMALIZED}"
    )
else()
    message(FATAL_ERROR
        "WORDS_UNICODE_BACKEND must be AUTO, FULL, or COMPACT"
    )
endif()
message(STATUS
    "words_core Unicode backend: ${WORDS_UNICODE_BACKEND_RESOLVED} "
    "(requested ${WORDS_UNICODE_BACKEND_NORMALIZED})"
)

if(ENABLE_STATIC_CLI AND ENABLE_SANITIZERS)
    message(FATAL_ERROR
        "ENABLE_STATIC_CLI and ENABLE_SANITIZERS require separate build trees"
    )
endif()

# Alpine's GCC toolchain defines _FORTIFY_SOURCE by default. Undefine the
# toolchain-provided value before selecting ours to avoid a redefinition
# warning becoming an error under -Werror. Keep this Linux-only: neither
# Apple platforms nor MinGW use glibc's fortify implementation.
add_library(words_project_warnings INTERFACE)
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(words_project_warnings INTERFACE
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3
    )
endif()

# words_core embeds the utf8proc objects, so the vendored copy must not install
# files that would collide with a system libutf8proc.
set(UTF8PROC_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/utf8proc SYSTEM)
if(NOT EMSCRIPTEN)
    add_subdirectory(vendor/json SYSTEM)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(STATUS "Setting G++ flags")
    target_compile_options(words_project_warnings INTERFACE
        -Wall -Werror -Wextra -Wformat-security -Wconversion -Wsign-conversion
    )
elseif(MSVC)
    message(STATUS "Setting MSVC flags")
    target_compile_options(words_project_warnings INTERFACE /W4 /WX /utf-8)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(STATUS "Setting Clang flags")
    target_compile_options(words_project_warnings INTERFACE
        -Werror -Weverything
        -Wno-c++98-compat
        -Wno-c++98-compat-pedantic
        -Wno-padded
        -Wno-global-constructors
        -Wno-exit-time-destructors
        -Wno-weak-vtables
        -Wno-documentation
        -Wno-documentation-unknown-command
        -Wno-unsafe-buffer-usage
    )
    # Newer Clang releases extend -Weverything. The two lifetime checks reject
    # sound code (clear() then reserve() on one reference, spans returned
    # through subspan()); the remaining lifetime checks stay fatal. -Wnrvo is a
    # performance hint. Probe each flag because older compilers reject it.
    include(CheckCXXCompilerFlag)
    foreach(warning IN ITEMS
            lifetime-safety-invalidation
            lifetime-safety-lifetimebound-violation
            nrvo
            lifetime-safety-intra-tu-suggestions)
        string(MAKE_C_IDENTIFIER "WORDS_HAS_W${warning}" has_warning)
        check_cxx_compiler_flag("-W${warning}" ${has_warning})
    endforeach()
    foreach(warning IN ITEMS
            lifetime-safety-invalidation
            lifetime-safety-lifetimebound-violation)
        string(MAKE_C_IDENTIFIER "WORDS_HAS_W${warning}" has_warning)
        if(${has_warning})
            target_compile_options(words_project_warnings INTERFACE
                "-Wno-${warning}"
            )
        endif()
    endforeach()
    if(WORDS_HAS_Wnrvo)
        target_compile_options(words_project_warnings INTERFACE
            -Wno-error=nrvo
        )
    endif()
endif()

if(ENABLE_TESTS)
    include(CTest)
    enable_testing()
    find_package(GTest QUIET)

    if(NOT GTest_FOUND AND FETCH_GTEST)
        include(FetchContent)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
        if(MSVC)
            # Keep GoogleTest on the same MSVC runtime selected by the parent.
            set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        endif()
        FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.17.0
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(googletest)

        if(TARGET gtest AND NOT TARGET GTest::GTest)
            add_library(GTest::GTest ALIAS gtest)
        endif()
        if(TARGET gtest_main AND NOT TARGET GTest::Main)
            add_library(GTest::Main ALIAS gtest_main)
        endif()
        if(TARGET GTest::GTest AND TARGET GTest::Main)
            set(GTest_FOUND TRUE)
        endif()
    endif()

    if(GTest_FOUND)
        message(STATUS "GTest found, enabling tests")
        include(GoogleTest)
    else()
        message(WARNING "GTest not found, tests will be disabled. Install GTest to enable testing.")
        set(ENABLE_TESTS OFF)
    endif()
endif()

add_library(words_project_sanitizers INTERFACE)
if(ENABLE_SANITIZERS)
    if(MSVC)
        target_compile_options(words_project_sanitizers INTERFACE
            /fsanitize=address /Zi
        )
        target_link_options(words_project_sanitizers INTERFACE
            /fsanitize=address /INCREMENTAL:NO
        )
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT WIN32)
        target_compile_options(words_project_sanitizers INTERFACE
            -fno-omit-frame-pointer
            -fsanitize=address,undefined,leak,float-divide-by-zero
            -g
        )
        target_link_options(words_project_sanitizers INTERFACE
            -fno-omit-frame-pointer
            -fsanitize=address,undefined,leak,float-divide-by-zero
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(WORDS_CLANG_SANITIZERS
            -fsanitize=address,undefined,implicit-conversion,unsigned-integer-overflow,float-divide-by-zero
        )
        set(WORDS_SANITIZER_IGNORELIST
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sanitizer-ignorelist.txt"
        )
        target_compile_options(words_project_sanitizers INTERFACE
            -fno-omit-frame-pointer
            ${WORDS_CLANG_SANITIZERS}
            "-fsanitize-ignorelist=${WORDS_SANITIZER_IGNORELIST}"
            -g
        )
        target_link_options(words_project_sanitizers INTERFACE
            -fno-omit-frame-pointer ${WORDS_CLANG_SANITIZERS}
        )
    else()
        message(WARNING
            "Sanitizers are not configured for ${CMAKE_CXX_COMPILER_ID}; disabling them"
        )
        set(ENABLE_SANITIZERS OFF)
    endif()
endif()

if(MSVC AND ENABLE_SANITIZERS)
    # MSVC's annotated STL requires every object in the final executable to
    # agree on ASan instrumentation. Instrument fetched GoogleTest directly
    # so its install(EXPORT) does not acquire a dependency on a project target.
    foreach(gtest_target IN ITEMS gtest gtest_main gmock gmock_main)
        if(TARGET ${gtest_target})
            target_compile_options(${gtest_target} PRIVATE
                /fsanitize=address /Zi
            )
        endif()
    endforeach()
endif()

function(words_apply_project_options target_name)
    # BUILD_INTERFACE keeps these build-only targets out of the exported package.
    target_link_libraries(${target_name} PRIVATE
        "$<BUILD_INTERFACE:words_project_warnings>"
    )
    if(ENABLE_SANITIZERS)
        target_link_libraries(${target_name} PRIVATE
            "$<BUILD_INTERFACE:words_project_sanitizers>"
        )
    endif()
endfunction()

add_library(words_core STATIC)
add_library(wordswasm::core ALIAS words_core)
set_target_properties(words_core PROPERTIES EXPORT_NAME core)
target_compile_features(words_core PUBLIC cxx_std_23)
target_sources(words_core PRIVATE
    src/artificial.cpp
    src/database.cpp
    src/engine.cpp
    src/lexeme.cpp
    src/lexer.cpp
    src/model.cpp
    src/projection.cpp
    src/semantics.cpp
    src/unicode_backend.cpp
)
target_include_directories(words_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_include_directories(words_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
# Either Unicode backend is an implementation detail: archive its objects in
# words_core so consumers link one library and never see backend headers.
if(WORDS_UNICODE_BACKEND_RESOLVED STREQUAL "COMPACT")
    target_compile_definitions(words_core PRIVATE
        WORDS_UNICODE_BACKEND_COMPACT=1
    )
    target_sources(words_core PRIVATE
        "$<TARGET_OBJECTS:unicode_backend_compact_poc>"
        "$<TARGET_OBJECTS:latin_unicode_poc>"
    )
else()
    target_compile_definitions(words_core PRIVATE
        WORDS_UNICODE_BACKEND_FULL=1
    )
    target_sources(words_core PRIVATE "$<TARGET_OBJECTS:utf8proc>")
    target_include_directories(words_core SYSTEM PRIVATE
        "$<TARGET_PROPERTY:utf8proc,INTERFACE_INCLUDE_DIRECTORIES>"
    )
    target_compile_definitions(words_core PRIVATE
        "$<TARGET_PROPERTY:utf8proc,INTERFACE_COMPILE_DEFINITIONS>"
    )
endif()
words_apply_project_options(words_core)
add_library(WordsWASM_lib ALIAS words_core)

if(NOT EMSCRIPTEN)
    # WHY: JSON is a presentation backend for the CLI and acceptance fixtures,
    # not part of the analysis engine or its WebAssembly build graph.
    add_library(words_json STATIC src/json.cpp)
    add_library(wordswasm::json ALIAS words_json)
    set_target_properties(words_json PROPERTIES EXPORT_NAME json)
    target_link_libraries(words_json
        PUBLIC words_core
        PRIVATE "$<BUILD_INTERFACE:nlohmann_json::nlohmann_json>"
    )
    words_apply_project_options(words_json)
endif()

if(WORDS_BUILD_MODULE)
    if(EMSCRIPTEN)
        message(FATAL_ERROR "WORDS_BUILD_MODULE is native-only")
    elseif(CMAKE_VERSION VERSION_LESS 3.28 OR
           NOT CMAKE_GENERATOR MATCHES "Ninja|Visual Studio")
        message(FATAL_ERROR
            "WORDS_BUILD_MODULE requires CMake 3.28+ and Ninja or Visual Studio"
        )
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
           CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        message(WARNING
            "GCC 14 module support is fragile; prefer GCC 15+ or Clang for "
            "WORDS_BUILD_MODULE"
        )
    endif()
    add_library(words_module STATIC)
    add_library(wordswasm::module ALIAS words_module)
    set_target_properties(words_module PROPERTIES
        EXPORT_NAME module
        CXX_SCAN_FOR_MODULES ON
    )
    # Repeated from words_core: consumers rebuild the BMI from this target's
    # own usage requirements.
    target_compile_features(words_module PUBLIC cxx_std_23)
    target_include_directories(words_module PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )
    target_sources(words_module PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS modules FILES modules/words.cppm
    )
    target_link_libraries(words_module PUBLIC words_json)
endif()

if(NOT EMSCRIPTEN)
    # The packer is explicit because its output is a release/test fixture, not
    # a prerequisite for consumers that link only the analysis library.
    add_executable(wwdb_poc_pack EXCLUDE_FROM_ALL
        whitakers-words/poc/compact-db/wwdb_poc_pack.cpp
    )
    target_include_directories(wwdb_poc_pack PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(wwdb_poc_pack PRIVATE nlohmann_json::nlohmann_json)
    words_apply_project_options(wwdb_poc_pack)
    if(WORDS_HAS_Wlifetime_safety_intra_tu_suggestions)
        # datasetId hashes this source, so do not annotate it for a warning.
        set_source_files_properties(
            whitakers-words/poc/compact-db/wwdb_poc_pack.cpp
            PROPERTIES COMPILE_OPTIONS
                -Wno-error=lifetime-safety-intra-tu-suggestions
        )
    endif()
endif()

if(EMSCRIPTEN)
    # Emscripten marks this setting compile+link. The database validator uses
    # an internal exception to construct LoadError; applying it only at link
    # time would let corrupt input escape past the intended catch boundary.
    target_compile_options(words_core PRIVATE
        -sDISABLE_EXCEPTION_CATCHING=0
    )

    add_executable(WordsWASM
        wasmsrc/main.cpp
    )
    set_target_properties(WordsWASM PROPERTIES
        OUTPUT_NAME words_wasm
        SUFFIX ".mjs"
    )

    target_link_libraries(WordsWASM
        PRIVATE words_core
        -lembind
    )
    words_apply_project_options(WordsWASM)
    target_compile_options(WordsWASM PRIVATE
        -sDISABLE_EXCEPTION_CATCHING=0
    )

    if(WORDS_WASM_PROFILING)
        target_compile_definitions(WordsWASM PRIVATE
            WORDS_WASM_PROFILING=1
        )
        # Keep optimized Wasm and minified JS, adding only the function-name
        # section needed by sampling profilers.  Profiling builds are not
        # release-size artifacts.
        target_link_options(WordsWASM PRIVATE
            --profiling-funcs
        )
    endif()

    if(WORDS_WASM_SOURCE_MAPS)
        # Source maps need line information in both the core objects and the
        # final link.  This is intentionally independent of the lighter
        # function-name-only profiling mode.
        target_compile_options(words_core PRIVATE -gsource-map)
        target_compile_options(WordsWASM PRIVATE -gsource-map)
        target_link_options(WordsWASM PRIVATE -gsource-map)
    endif()

    # WHY: Embind keeps ordinary analysis calls at the typed language boundary;
    # only the initial immutable database image crosses as a contiguous byte
    # array. There is no public allocator/pointer ABI to keep synchronized.
    target_link_options(WordsWASM PRIVATE
        -lembind
        -sWASM=1
        -sMODULARIZE=1
        -sEXPORT_ES6=1
        -sEXPORT_NAME=createWordsModule
        -sALLOW_MEMORY_GROWTH=1
        -sENVIRONMENT=web,worker,node
        -sFILESYSTEM=0
        -sDISABLE_EXCEPTION_CATCHING=0
        --emit-tsd words_wasm.d.ts
        -flto
    )

    add_custom_target(WordsWASM_browser_wrapper ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/wasmsrc/words-engine.mjs"
            "${CMAKE_CURRENT_BINARY_DIR}/words-engine.mjs"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/wasmsrc/words-engine.d.ts"
            "${CMAKE_CURRENT_BINARY_DIR}/words-engine.d.ts"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/wasmsrc/words-engine.d.mts"
            "${CMAKE_CURRENT_BINARY_DIR}/words-engine.d.mts"
        COMMENT "Copying the browser analysis wrapper"
        VERBATIM
    )
    add_dependencies(WordsWASM_browser_wrapper WordsWASM)

    if(ENABLE_WEB_COMPRESSION)
        find_program(BROTLI_EXECUTABLE brotli)
        find_program(GZIP_EXECUTABLE gzip)

        if(BROTLI_EXECUTABLE AND GZIP_EXECUTABLE)
            set(WEB_COMPRESSION_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/compress_web_assets.cmake")
            configure_file(
                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/compress_web_assets.cmake.in"
                "${WEB_COMPRESSION_SCRIPT}"
                @ONLY
            )

            add_custom_target(WordsWASM_assets ALL
                DEPENDS WordsWASM_browser_wrapper
                COMMAND "${CMAKE_COMMAND}" -P "${WEB_COMPRESSION_SCRIPT}"
                COMMENT "Generating compressed web assets"
                VERBATIM
            )
        else()
            message(WARNING "brotli/gzip not found; compressed web assets will not be generated")
        endif()
    endif()
else()
    set(WORDS_CLI_VERSION "development" CACHE STRING
        "Version reported by the native words_cli executable"
    )
    add_executable(words_cli src/main.cpp src/result_filters.cpp src/human_result.cpp)
    target_link_libraries(words_cli PRIVATE
        words_json
        nlohmann_json::nlohmann_json
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_libraries(words_cli PRIVATE stdc++exp)
    endif()
    target_compile_definitions(words_cli PRIVATE
        WORDS_CLI_VERSION="${WORDS_CLI_VERSION}"
    )
    if(WIN32)
        target_compile_definitions(words_cli PRIVATE NOMINMAX)
        target_link_libraries(words_cli PRIVATE shell32)
    endif()
    words_apply_project_options(words_cli)

    # A presentation-free profiling target.  Keep it out of the default build:
    # it exists to expose the engine hotpath to Callgrind, DHAT and PGO without
    # charging JSON construction to the analysis loop.
    add_executable(words_engine_benchmark EXCLUDE_FROM_ALL
        whitakers-words/benchmarks/engine_benchmark.cpp
    )
    target_link_libraries(words_engine_benchmark PRIVATE words_core)
    words_apply_project_options(words_engine_benchmark)

    # Measures only Database::load_poc after the WWDB image is resident.  This
    # keeps persisted-index A/B experiments separate from morphology and JSON.
    add_executable(words_database_load_benchmark EXCLUDE_FROM_ALL
        whitakers-words/benchmarks/database_load_benchmark.cpp
    )
    target_link_libraries(words_database_load_benchmark PRIVATE words_core)
    words_apply_project_options(words_database_load_benchmark)

    if(ENABLE_STATIC_CLI)
        if(BUILD_SHARED_LIBS)
            message(FATAL_ERROR
                "ENABLE_STATIC_CLI requires BUILD_SHARED_LIBS=OFF"
            )
        elseif(APPLE)
            message(STATUS
                "macOS CLI uses static project libraries and dynamic system libraries"
            )
        elseif(MSVC)
            message(FATAL_ERROR
                "ENABLE_STATIC_CLI on Windows requires a MinGW toolchain"
            )
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            target_link_options(words_cli PRIVATE -static)
            if(WIN32)
                target_link_options(words_cli PRIVATE
                    -static-libgcc -static-libstdc++
                )
            endif()
        else()
            message(FATAL_ERROR
                "ENABLE_STATIC_CLI is unsupported with ${CMAKE_CXX_COMPILER_ID}"
            )
        endif()
    endif()

    if(PROJECT_IS_TOP_LEVEL)
        add_subdirectory(tools)
        # Only this research tree needs Boost; do not make the SDK require it.
        include(CheckIncludeFileCXX)
        check_include_file_cxx(boost/multiprecision/cpp_int.hpp
            WORDS_HAS_BOOST_MULTIPRECISION)
        if(WORDS_HAS_BOOST_MULTIPRECISION)
            add_subdirectory(parsers_investigation)
        else()
            message(STATUS
                "Boost.Multiprecision not found; skipping parsers_investigation"
            )
        endif()
    endif()
endif()

if(ENABLE_TESTS AND GTest_FOUND)
    add_subdirectory(tests)
endif()

# The compact implementation remains beside its differential tests and
# generators for the A/B phase. words_core reaches it only through the private
# façade in src/unicode_backend.* when COMPACT is selected; research executables
# remain opt-in.
add_subdirectory(whitakers-words/poc/latin-unicode)

if(WORDS_INSTALL AND NOT EMSCRIPTEN)
    if(ENABLE_SANITIZERS)
        message(STATUS "Install and package rules are disabled with sanitizers")
    else()
        include(cmake/WordsInstall.cmake)
        if(PROJECT_IS_TOP_LEVEL)
            include(cmake/WordsPackaging.cmake)
        endif()
    endif()
endif()
