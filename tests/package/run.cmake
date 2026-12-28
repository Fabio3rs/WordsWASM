# Installs the build tree, moves the prefix and builds consumers through
# find_package and through pkg-config.
set(staged_prefix "${test_binary}/staged")
set(test_prefix "${test_binary}/prefix")
set(consumer_build "${test_binary}/build")
file(REMOVE_RECURSE "${test_binary}")

execute_process(COMMAND "${CMAKE_COMMAND}" --install "${project_binary}"
    --prefix "${staged_prefix}" --config "${test_config}"
    COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${staged_prefix}" "${test_prefix}")

if(NOT EXISTS "${test_database}")
    message(STATUS "No WWDB at ${test_database}; skipping the analysis check")
    set(test_database "")
endif()

set(generator_args -G "${test_generator}")
if(test_platform)
    list(APPEND generator_args -A "${test_platform}")
endif()
if(test_toolset)
    list(APPEND generator_args -T "${test_toolset}")
endif()
if(test_toolchain)
    list(APPEND generator_args "-DCMAKE_TOOLCHAIN_FILE=${test_toolchain}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}"
    -S "${CMAKE_CURRENT_LIST_DIR}" -B "${consumer_build}" ${generator_args}
    "-DCMAKE_CXX_COMPILER=${test_compiler}" "-DCMAKE_CXX_FLAGS=${test_flags}"
    "-DCMAKE_BUILD_TYPE=${test_config}" "-Dtest_prefix=${test_prefix}"
    "-Dtest_version=${test_version}" "-Dtest_module=${test_module}"
    "-Dtest_database=${test_database}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${consumer_build}"
    --config "${test_config}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${consumer_build}"
    -C "${test_config}" --output-on-failure --no-tests=error
    COMMAND_ERROR_IS_FATAL ANY)

if(NOT test_pkg_config OR WIN32)
    message(STATUS "Skipping the pkg-config consumer")
    return()
endif()

# Restrict the search to the moved prefix so a system copy cannot satisfy it.
set(ENV{PKG_CONFIG_PATH} "")
set(ENV{PKG_CONFIG_LIBDIR} "${test_prefix}/${test_libdir}/pkgconfig")

function(pkg_query out)
    execute_process(COMMAND "${test_pkg_config}" ${ARGN} wordswasm
        OUTPUT_VARIABLE value OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

pkg_query(version --modversion)
if(NOT version STREQUAL test_version)
    message(FATAL_ERROR "pkg-config reports '${version}', not '${test_version}'")
endif()
pkg_query(module --variable=cxx_module_words)
if(NOT EXISTS "${module}")
    message(FATAL_ERROR "cxx_module_words '${module}' does not exist")
endif()

pkg_query(package_flags --cflags --libs)
separate_arguments(package_flags UNIX_COMMAND "${package_flags}")
separate_arguments(compiler_flags UNIX_COMMAND "${test_flags}")
execute_process(COMMAND "${test_compiler}" -std=c++23 ${compiler_flags}
    "${CMAKE_CURRENT_LIST_DIR}/consumer.cpp" ${package_flags}
    -o "${test_binary}/pkgconfig_consumer"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${test_binary}/pkgconfig_consumer" ${test_database}
    COMMAND_ERROR_IS_FATAL ANY)
