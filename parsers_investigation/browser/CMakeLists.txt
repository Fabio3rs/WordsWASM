# Browser prototype of the sieve. Configure it on its own with emcmake; the
# product's page, bindings and packages are reused but not changed. README.md
# has the commands.
cmake_minimum_required(VERSION 3.25)
project(WordsSieveBrowser LANGUAGES C CXX)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Configure this directory with emcmake")
endif()

set(SIEVE_DATABASE "" CACHE FILEPATH "Full WWDB image, with meanings")
set(SIEVE_MODEL "" CACHE FILEPATH "CRF model (.wwcr)")
set(SIEVE_NETWORK "" CACHE FILEPATH "Neural ranker (.wwnr)")
foreach(asset IN ITEMS SIEVE_DATABASE SIEVE_MODEL SIEVE_NETWORK)
    if(NOT EXISTS "${${asset}}")
        message(FATAL_ERROR "Set ${asset} to an existing file")
    endif()
endforeach()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(ENABLE_WEB_COMPRESSION OFF CACHE BOOL "" FORCE)
set(words_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_subdirectory("${words_root}" words EXCLUDE_FROM_ALL)
add_subdirectory(../sieve sieve)

add_executable(sieve_wasm bindings.cpp)
target_link_libraries(sieve_wasm PRIVATE parsers_sieve words_core -lembind)
words_apply_project_options(sieve_wasm)
target_compile_options(sieve_wasm PRIVATE -sDISABLE_EXCEPTION_CATCHING=0)
# The same settings as the WordsWASM target, so that sizes can be compared.
target_link_options(sieve_wasm PRIVATE
    -sWASM=1
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sEXPORT_NAME=createWordsModule
    -sALLOW_MEMORY_GROWTH=1
    -sENVIRONMENT=web,worker,node
    -sFILESYSTEM=0
    -sDISABLE_EXCEPTION_CATCHING=0
    -flto
)
set(site "${CMAKE_CURRENT_BINARY_DIR}/site")
file(MAKE_DIRECTORY "${site}")
set_target_properties(sieve_wasm PROPERTIES
    OUTPUT_NAME words_wasm
    SUFFIX ".mjs"
    RUNTIME_OUTPUT_DIRECTORY "${site}"
)

# The page checks each model against the hash recorded here.
function(describe_asset variable path name)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SHA256 "${path}" hash)
    file(SIZE "${path}" bytes)
    set(${variable}
        "{\"file\": \"${name}\", \"bytes\": ${bytes}, \"sha256\": \"${hash}\"}"
        PARENT_SCOPE
    )
endfunction()
describe_asset(database "${SIEVE_DATABASE}" words.wwdb)
describe_asset(model "${SIEVE_MODEL}" latin.wwcr)
describe_asset(network "${SIEVE_NETWORK}" latin.wwnr)
file(CONFIGURE OUTPUT "${site}/assets.json" CONTENT
"{
  \"database\": ${database},
  \"model\": ${model},
  \"network\": ${network}
}
")

add_custom_target(sieve_site ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/index.html"
        "${CMAKE_CURRENT_SOURCE_DIR}/app.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/blocks.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/sieve.css"
        "${CMAKE_CURRENT_SOURCE_DIR}/sieve-engine.mjs"
        "${words_root}/wasmsrc/words-engine.mjs"
        "${words_root}/web/styles.css"
        "${words_root}/web/favicon.svg"
        "${site}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SIEVE_DATABASE}" "${site}/words.wwdb"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SIEVE_MODEL}" "${site}/latin.wwcr"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SIEVE_NETWORK}" "${site}/latin.wwnr"
    COMMENT "Copying the page, the database and the models"
    VERBATIM
)
add_dependencies(sieve_site sieve_wasm)
