# The external module path used by the core build and run_tests.sh.
option(QORE_BUILD_WITH_EXTERNAL_MODULES
       "Allow installed Qore modules to provide optional features in build outputs"
       ON)

set(_qore_external_dirs_help
    "Ordered semicolon-separated list of external Qore module directories for the build (default: <install> uses the install prefix)")
# A build directory configured before <install> became the default has QORE_EXTERNAL_MODULE_DIRS cached as the old
# default: an empty list, with the old help string.  CMake keeps a cached value, so such a build would go on
# compiling qmods without the installed modules, and the optional modules they try to load at runtime then make
# them stale (AOT-MODULE-STALE).  Old caches also used that help string for an explicit empty list.
# Passing an empty list during this reconfigure replaces the old help string and preserves the empty value.
get_property(_qore_external_dirs_cached_help CACHE QORE_EXTERNAL_MODULE_DIRS PROPERTY HELPSTRING)
if (DEFINED CACHE{QORE_EXTERNAL_MODULE_DIRS} AND "$CACHE{QORE_EXTERNAL_MODULE_DIRS}" STREQUAL ""
        AND _qore_external_dirs_cached_help MATCHES "\\(default: none\\)$")
    message(STATUS "QORE_EXTERNAL_MODULE_DIRS: replacing the empty list of the old default with <install>; "
        "configure with -DQORE_EXTERNAL_MODULE_DIRS= to search only in-tree modules")
    set(QORE_EXTERNAL_MODULE_DIRS "<install>" CACHE STRING "${_qore_external_dirs_help}" FORCE)
endif()
unset(_qore_external_dirs_cached_help)
set(QORE_EXTERNAL_MODULE_DIRS "<install>" CACHE STRING "${_qore_external_dirs_help}")
unset(_qore_external_dirs_help)
set(QORE_BUILD_EXTERNAL_MODULE_DIRS)
if (QORE_BUILD_WITH_EXTERNAL_MODULES)
    if(QORE_EXTERNAL_MODULE_DIRS STREQUAL "<install>")
        # Match QoreModuleManager::addStandardModulePaths(), including when the install prefix changes.
        set(_qore_external_dirs "${MODULE_VER_DIR}" "${USER_MODULE_VER_DIR}" "${MODULE_DIR}" "${USER_MODULE_DIR}")
        set(_qore_external_base "${CMAKE_INSTALL_PREFIX}")
    else()
        set(_qore_external_dirs "${QORE_EXTERNAL_MODULE_DIRS}")
        set(_qore_external_base "${CMAKE_SOURCE_DIR}")
    endif()
    foreach(dir IN LISTS _qore_external_dirs)
        get_filename_component(dir "${dir}" ABSOLUTE BASE_DIR "${_qore_external_base}")
        list(APPEND QORE_BUILD_EXTERNAL_MODULE_DIRS "${dir}")
    endforeach()
    list(REMOVE_DUPLICATES QORE_BUILD_EXTERNAL_MODULE_DIRS)
endif()

# Write the runner's record only when the search path changes.
string(REPLACE ";" ":" QORE_BUILD_EXTERNAL_MODULE_DIRS_STR "${QORE_BUILD_EXTERNAL_MODULE_DIRS}")
set(QORE_EXTERNAL_MODULE_DIRS_FILE "${CMAKE_BINARY_DIR}/qore-external-module-dirs.txt")
file(WRITE "${QORE_EXTERNAL_MODULE_DIRS_FILE}.in" "${QORE_BUILD_EXTERNAL_MODULE_DIRS_STR}\n")
configure_file("${QORE_EXTERNAL_MODULE_DIRS_FILE}.in" "${QORE_EXTERNAL_MODULE_DIRS_FILE}" COPYONLY)

# ARGN are in-tree directories in search order. Even an empty path must suppress the installed defaults.
function(qore_build_module_path out)
    set(dirs ${ARGN} ${QORE_BUILD_EXTERNAL_MODULE_DIRS})
    if (WIN32)
        string(REPLACE ";" "\\;" path "${dirs}")
    else()
        string(REPLACE ";" ":" path "${dirs}")
    endif()
    set(${out} "${path}" PARENT_SCOPE)
endfunction()

function(qore_build_module_env out)
    qore_build_module_path(path ${ARGN})
    set(${out} "QORE_MODULE_DIR=${path}" "QORE_MODULE_DIR_ONLY=1" PARENT_SCOPE)
endfunction()
