# Browser prototype of the sieve. Configure it on its own with emcmake; the
# product's page, bindings and packages are reused but not changed. README.md
# has the commands.
cmake_minimum_required(VERSION 3.25)
project(WordsSieveBrowser LANGUAGES C CXX)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Configure this directory with emcmake")
endif()

set(SIEVE_DATABASE "" CACHE FILEPATH "Full WWDB image, with meanings")
set(SIEVE_DATABASE_URL "" CACHE STRING
    "Where the page finds the database, instead of a copy beside it"
)
set(SIEVE_MODEL "" CACHE FILEPATH "CRF model (.wwcr); empty downloads the release")
set(SIEVE_NETWORK "" CACHE FILEPATH "Neural ranker (.wwnr); empty downloads the release")

# The models are not in the repository: they derive from non-commercial treebanks
# and have a release of their own, whose tag must not start with "v".
set(SIEVE_RELEASE
    "https://github.com/Fabio3rs/WordsWASM/releases/download/sieve-model-v0.1"
    CACHE STRING "Where the released models are"
)
function(use_released variable name hash)
    if(${variable})
        return()
    endif()
    set(path "${CMAKE_CURRENT_BINARY_DIR}/models/${name}")
    file(DOWNLOAD "${SIEVE_RELEASE}/${name}" "${path}"
        EXPECTED_HASH "SHA256=${hash}" TLS_VERIFY ON
    )
    set(${variable} "${path}" PARENT_SCOPE)
endfunction()
use_released(SIEVE_MODEL latin.wwcr
    edb8400ba88b78fb734d54e65c2e17ee16e7a821e6c2e602bea15bfec05514d4
)
use_released(SIEVE_NETWORK latin.wwnr
    a2dd4b9c8937e7852853a559cf991f0143efbdb2b0be39e09514430e6c7050a2
)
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
if(SIEVE_DATABASE_URL)
    describe_asset(database "${SIEVE_DATABASE}" "${SIEVE_DATABASE_URL}")
    set(copy_database "")
else()
    describe_asset(database "${SIEVE_DATABASE}" words.wwdb)
    set(copy_database COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${SIEVE_DATABASE}" "${site}/words.wwdb"
    )
endif()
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
    ${copy_database}
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SIEVE_MODEL}" "${site}/latin.wwcr"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SIEVE_NETWORK}" "${site}/latin.wwnr"
    COMMENT "Copying the page, the database and the models"
    VERBATIM
)
add_dependencies(sieve_site sieve_wasm)
