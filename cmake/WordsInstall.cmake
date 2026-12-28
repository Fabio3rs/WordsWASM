include(CMakePackageConfigHelpers)

set(words_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/wordswasm")
set(words_module_dir "${CMAKE_INSTALL_DATADIR}/wordswasm/modules")
set(words_pc_dir "${CMAKE_INSTALL_LIBDIR}/pkgconfig")

configure_package_config_file(cmake/wordswasmConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/wordswasmConfig.cmake"
    INSTALL_DESTINATION "${words_package_dir}")
# docs/versioning.md allows C++ API changes between minor releases.
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/wordswasmConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)

# A prefix relative to the .pc file keeps CPack archives and
# `cmake --install --prefix` relocatable.
set(pc_prefix "${CMAKE_INSTALL_PREFIX}")
if(NOT IS_ABSOLUTE "${words_pc_dir}")
    file(RELATIVE_PATH pc_up "${CMAKE_INSTALL_PREFIX}/${words_pc_dir}"
        "${CMAKE_INSTALL_PREFIX}")
    string(REGEX REPLACE "/$" "" pc_up "${pc_up}")
    set(pc_prefix "\${pcfiledir}/${pc_up}")
endif()
set(pc_libdir "${CMAKE_INSTALL_LIBDIR}")
set(pc_includedir "${CMAKE_INSTALL_INCLUDEDIR}")
set(pc_module_dir "${words_module_dir}")
foreach(dir IN ITEMS pc_libdir pc_includedir pc_module_dir)
    if(NOT IS_ABSOLUTE "${${dir}}")
        set(${dir} "\${prefix}/${${dir}}")
    endif()
endforeach()
configure_file(cmake/wordswasm.pc.in wordswasm.pc @ONLY)

install(TARGETS words_core words_json EXPORT wordswasmTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(EXPORT wordswasmTargets NAMESPACE wordswasm::
    DESTINATION "${words_package_dir}")
install(TARGETS words_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
# words/detail holds the WWDB wire schema, which no public header includes.
install(DIRECTORY include/words DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.hpp" PATTERN "detail" EXCLUDE)

if(WORDS_BUILD_MODULE)
    install(TARGETS words_module EXPORT wordswasmModuleTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET CXX_MODULES DESTINATION "${words_module_dir}")
    install(EXPORT wordswasmModuleTargets NAMESPACE wordswasm::
        DESTINATION "${words_package_dir}" CXX_MODULES_DIRECTORY cxx-modules)
else()
    # pkg-config consumers compile the interface themselves.
    install(FILES modules/words.cppm DESTINATION "${words_module_dir}")
endif()

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/wordswasmConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/wordswasmConfigVersion.cmake"
    DESTINATION "${words_package_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/wordswasm.pc"
    DESTINATION "${words_pc_dir}")
install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/wordswasm")
install(FILES docs/versioning.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/wordswasm/docs")
