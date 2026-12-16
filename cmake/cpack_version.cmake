# Run by cpack (CPACK_PROJECT_CONFIG_FILE in packaging.cmake): versions the package from git.
#
#   0.<commits>+g<hash>          e.g. 0.412+g6127c11
#   0.<commits>+g<hash>.dirty    built with uncommitted changes
#
# The commit count orders packages built from one branch, so apt treats each later build as an
# upgrade. Without git it falls back to 0.
execute_process(COMMAND git rev-list --count HEAD
    WORKING_DIRECTORY "${CPACK_RAYDASH_SOURCE_DIR}"
    OUTPUT_VARIABLE count OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE countFailed)
execute_process(COMMAND git rev-parse --short=7 HEAD
    WORKING_DIRECTORY "${CPACK_RAYDASH_SOURCE_DIR}"
    OUTPUT_VARIABLE hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no
    WORKING_DIRECTORY "${CPACK_RAYDASH_SOURCE_DIR}"
    OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)

if(countFailed OR count STREQUAL "")
    set(CPACK_PACKAGE_VERSION "0")
else()
    set(CPACK_PACKAGE_VERSION "0.${count}+g${hash}")
    if(NOT dirty STREQUAL "")
        string(APPEND CPACK_PACKAGE_VERSION ".dirty")
    endif()
endif()
set(CPACK_DEBIAN_PACKAGE_VERSION "${CPACK_PACKAGE_VERSION}")
