cmake_minimum_required(VERSION 3.25)
project(wordswasm_installed_test LANGUAGES CXX)

set(components core json)
if(test_module)
    list(APPEND components module)
endif()
find_package(wordswasm ${test_version} CONFIG REQUIRED
    COMPONENTS ${components} PATHS "${test_prefix}" NO_DEFAULT_PATH)

enable_testing()
add_executable(header_consumer consumer.cpp)
target_link_libraries(header_consumer PRIVATE wordswasm::json)
add_test(NAME header_consumer COMMAND header_consumer ${test_database})

if(test_module)
    add_executable(module_consumer consumer.cpp)
    set_target_properties(module_consumer PROPERTIES CXX_SCAN_FOR_MODULES ON)
    target_compile_definitions(module_consumer PRIVATE WORDS_TEST_MODULE)
    target_link_libraries(module_consumer PRIVATE wordswasm::module)
    add_test(NAME module_consumer COMMAND module_consumer ${test_database})
elseif(TARGET wordswasm::module)
    message(FATAL_ERROR "Unexpected module target")
endif()
