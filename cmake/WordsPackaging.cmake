# `cpack --config CPackConfig.cmake` packs the installed tree and
# `cpack --config CPackSourceConfig.cmake` packs the sources with submodules.
set(CPACK_PACKAGE_NAME "wordswasm")
set(CPACK_PACKAGE_VENDOR "WordsWASM")
set(CPACK_PACKAGE_CONTACT "Fabio Rossini Sluzala")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${PROJECT_SOURCE_DIR}/README.md")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_VERBATIM_VARIABLES ON)
set(CPACK_DEBIAN_PACKAGE_NAME "wordswasm-dev")
set(CPACK_DEBIAN_PACKAGE_SECTION "libdevel")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")

if(NOT DEFINED CPACK_GENERATOR)
    if(WIN32)
        set(CPACK_GENERATOR ZIP)
    else()
        set(CPACK_GENERATOR TGZ)
    endif()
endif()
if(NOT DEFINED CPACK_SOURCE_GENERATOR)
    set(CPACK_SOURCE_GENERATOR TGZ)
endif()

# CPack copies the working tree, not the Git index. Anchor the patterns to the
# source directory and drop everything .gitignore keeps local, notably .study.
string(REGEX REPLACE [[([][+.*^$()|?\\])]] [[\\\1]] words_source_pattern
    "${PROJECT_SOURCE_DIR}")
set(CPACK_SOURCE_IGNORE_FILES
    "^${words_source_pattern}/(build[^/]*|cmake-build-[^/]*|dist|release|wordswasm-roadmap|web/engine)/"
    "^${words_source_pattern}/(.*/)?([.][^/]+|__pycache__|node_modules)/"
    "/[.]git$" "CMakeUserPresets[.]json$" "[.]py[co]$" "~$")

include(CPack)
