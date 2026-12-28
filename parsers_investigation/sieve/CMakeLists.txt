# The part of the study meant to leave it: ranks readings, needs only the core.
# No JSON, no files and no training here; see ../WASM_SIEVE_PLAN.md.
# Used by the native study and by the browser prototype.
add_library(parsers_sieve STATIC
    crf_lattice.cpp
    lattice_crf.cpp
    model_image.cpp
    morphology_features.cpp
    neural_ranker.cpp
    ranking.cpp
    reading_lattice.cpp
)
target_link_libraries(parsers_sieve PUBLIC words_core)
target_include_directories(parsers_sieve INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
file(GLOB PARSERS_SIEVE_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.[ch]pp"
)
foreach(source IN LISTS PARSERS_SIEVE_FILES)
    file(STRINGS "${source}" forbidden
        REGEX "#include.*(nlohmann|<filesystem>|<fstream>|<iostream>|<cstdio>)"
    )
    if(forbidden)
        message(FATAL_ERROR "${source} must not use JSON or files: ${forbidden}")
    endif()
endforeach()
words_apply_project_options(parsers_sieve)
if(EMSCRIPTEN)
    target_compile_options(parsers_sieve PRIVATE -sDISABLE_EXCEPTION_CATCHING=0)
endif()
