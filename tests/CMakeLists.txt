add_executable(words_tests
    artificial_test.cpp
    database_test.cpp
    engine_test.cpp
    json_projection_test.cpp
    lexer_test.cpp
    result_filters_test.cpp
    ../src/result_filters.cpp
)
# The test inspects the CLI-only JSON projection directly.  The analysis core
# and WebAssembly graph deliberately do not depend on that presentation layer.
target_link_libraries(words_tests PRIVATE
    words_json
    nlohmann_json::nlohmann_json
    GTest::GTest
    GTest::Main
)
words_apply_project_options(words_tests)
target_compile_definitions(words_tests PRIVATE
    WORDS_TEST_WWDB="${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-dense.wwdb"
    WORDS_TEST_SEARCH_WWDB="${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-search-only.wwdb"
)
gtest_discover_tests(words_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES LABELS unit
)

# Installs into a scratch prefix, moves it and builds external consumers. The
# relocation only makes sense when every install directory is relative.
if(WORDS_INSTALL AND NOT EMSCRIPTEN AND NOT ENABLE_SANITIZERS
   AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}"
   AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}"
   AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_DATADIR}")
    find_program(WORDS_PKG_CONFIG NAMES pkg-config pkgconf)
    add_test(
        NAME words_installed_package
        COMMAND "${CMAKE_COMMAND}"
            "-Dproject_binary=${PROJECT_BINARY_DIR}"
            "-Dtest_binary=${PROJECT_BINARY_DIR}/installed-test/$<CONFIG>"
            "-Dtest_config=$<CONFIG>"
            "-Dtest_generator=${CMAKE_GENERATOR}"
            "-Dtest_platform=${CMAKE_GENERATOR_PLATFORM}"
            "-Dtest_toolset=${CMAKE_GENERATOR_TOOLSET}"
            "-Dtest_toolchain=${CMAKE_TOOLCHAIN_FILE}"
            "-Dtest_compiler=${CMAKE_CXX_COMPILER}"
            "-Dtest_flags=${CMAKE_CXX_FLAGS}"
            "-Dtest_libdir=${CMAKE_INSTALL_LIBDIR}"
            "-Dtest_version=${PROJECT_VERSION}"
            "-Dtest_module=${WORDS_BUILD_MODULE}"
            "-Dtest_pkg_config=${WORDS_PKG_CONFIG}"
            "-Dtest_database=${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-dense.wwdb"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/package/run.cmake"
    )
    set_tests_properties(words_installed_package PROPERTIES LABELS package)
    if(TARGET words_module)
        add_dependencies(words_tests words_module)
    endif()
endif()

if(NOT EMSCRIPTEN)
    find_program(NODE_EXECUTABLE node)
    if(NODE_EXECUTABLE)
        add_test(
            NAME words_wasm_wrapper
            COMMAND "${NODE_EXECUTABLE}" --test
                "${CMAKE_CURRENT_SOURCE_DIR}/wasm_wrapper_test.mjs"
        )
        add_test(
            NAME words_client_filters
            COMMAND "${NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/client_filters_test.mjs"
                "$<TARGET_FILE:words_cli>"
                "${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-dense.wwdb"
        )
        set_tests_properties(words_client_filters PROPERTIES LABELS unit)
        add_test(
            NAME words_npm_dist_tag
            COMMAND "${NODE_EXECUTABLE}" --test
                "${CMAKE_CURRENT_SOURCE_DIR}/npm_dist_tag_test.mjs"
        )
        set_tests_properties(words_npm_dist_tag PROPERTIES LABELS unit)
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME words_human_cli
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/human_cli_test.py"
                "$<TARGET_FILE:words_cli>"
                "${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-dense.wwdb"
                "${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-search-only.wwdb"
        )
        set_tests_properties(words_human_cli PROPERTIES LABELS unit)
        add_test(
            NAME words_differential
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/differential_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --cpp "$<TARGET_FILE:words_cli>"
        )
        add_test(
            NAME words_configured_oracle
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/configured_oracle_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --cpp "$<TARGET_FILE:words_cli>"
        )
        add_test(
            NAME words_upstream_regressions
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/upstream_regression_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --cpp "$<TARGET_FILE:words_cli>"
        )
        set_tests_properties(words_upstream_regressions PROPERTIES LABELS unit)
        add_test(
            NAME words_aeneid_corpus
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/corpus_differential_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --cpp "$<TARGET_FILE:words_cli>"
                --coverage-output
                "${CMAKE_BINARY_DIR}/reports/grammar-coverage.json"
        )
        add_test(
            NAME words_quantity_import
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/quantity_import_test.py"
        )
        add_test(
            NAME words_quantity_suggestion
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/quantity_suggestion_test.py"
        )
        add_test(
            NAME words_lexical_expansion_audit
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/lexical_expansion_test.py"
        )
        add_test(
            NAME words_u16_appendix_poc
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/u16_appendix_poc_test.py"
        )
        add_test(
            NAME words_variable_width_appendix_poc
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/variable_width_appendix_poc_test.py"
        )
        add_test(
            NAME words_lexeme_review
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/lexeme_review_test.py"
        )
        add_test(
            NAME words_lexeme_decision_validation
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/lexeme_decision_validation_test.py"
        )
        add_test(
            NAME words_lexeme_compilation
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/lexeme_compilation_test.py"
        )
        add_test(
            NAME words_lexeme_import_integration
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/lexeme_import_integration_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --packer "$<TARGET_FILE:wwdb_poc_pack>"
                --cli "$<TARGET_FILE:words_cli>"
        )
        add_test(
            NAME words_packon_requirements
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/packon_requirements_test.py"
                --root "${CMAKE_SOURCE_DIR}"
        )
        add_test(
            NAME words_grammar_specializations
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/grammar_specializations_test.py"
        )
        add_test(
            NAME words_grammar_trace
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/validate_grammar_specializations.py"
                --root "${CMAKE_SOURCE_DIR}"
                --database
                "${CMAKE_SOURCE_DIR}/whitakers-words/poc/compact-db/output/words-poc-dense.wwdb"
                --profile dense
                --output "${CMAKE_BINARY_DIR}/reports/grammar-trace.json"
        )
        add_test(
            NAME words_rewrite_import
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/rewrite_import_test.py"
        )
        add_test(
            NAME words_persisted_stem_index
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/persisted_stem_index_test.py"
                --root "${CMAKE_SOURCE_DIR}"
                --packer "$<TARGET_FILE:wwdb_poc_pack>"
                --cli "$<TARGET_FILE:words_cli>"
        )
        add_test(
            NAME words_grammar_coverage
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/grammar_coverage_test.py"
        )
        # Building the unit-test target must also produce every executable
        # used by a unit-labeled test. The sanitizer workflow deliberately
        # builds only words_tests before running `ctest -L unit`.
        add_dependencies(words_tests wwdb_poc_pack words_cli)
    endif()
endif()

# Deliberately not registered with CTest/CI: latinae_quantity_audit_test.py is
# a local editorial audit.  Its optional witnesses live under untracked .study.
# Bibliographic witnesses used by that audit are cited by author/title,
# searchable section/expression, ISBN when applicable, and stable public URL.
