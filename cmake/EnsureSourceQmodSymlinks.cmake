# Copyright (C) 2026 Qore Technologies, s.r.o.

# Ensures that in-tree qmod symlinks point to the built AOT modules.
#
# The in-tree test suite anchors module lookup at the source qlib/ directory.
# Per-qmod build rules normally create these links, but format cleanup and CI
# artifact unpacking can leave built qmods without their source-tree links.
# This script is idempotent and only replaces symlinks, never real files.
#
# Inputs:
#   QORE_SOURCE_QLIB_DIR - source qlib directory
#   QORE_BUILD_QMOD_DIR  - build directory containing the AOT qmods
#   QORE_QCC_FORMAT_STAMP - optional qcc format stamp; qmods older than this
#                           file are stale and must not be linked

# Script mode does not inherit the policies of the project, and without CMP0009
# file(GLOB_RECURSE) follows symbolic links to directories and warns that the
# policy is not set.  Neither tree is to be descended through a link: the qmod
# directory of a split module links its resource directories (such as
# FhirRestDataProvider/fhir) back into the source qlib/, and only the qmods
# built into this tree and the links in the source tree are what this script
# manages.  Links to qmod files are still listed: CMP0009 only concerns links
# to directories.
cmake_policy(SET CMP0009 NEW)

if (NOT DEFINED QORE_SOURCE_QLIB_DIR OR NOT DEFINED QORE_BUILD_QMOD_DIR)
    message(FATAL_ERROR "QORE_SOURCE_QLIB_DIR and QORE_BUILD_QMOD_DIR must be defined")
endif()

if (NOT IS_DIRECTORY "${QORE_SOURCE_QLIB_DIR}")
    message(FATAL_ERROR "QORE_SOURCE_QLIB_DIR is not a directory: ${QORE_SOURCE_QLIB_DIR}")
endif()

if (NOT IS_DIRECTORY "${QORE_BUILD_QMOD_DIR}")
    return()
endif()

set(_created 0)
set(_fixed 0)
set(_removed 0)
set(_stale 0)

set(_qcc_format_timestamp "")
if (DEFINED QORE_QCC_FORMAT_STAMP AND NOT "${QORE_QCC_FORMAT_STAMP}" STREQUAL ""
        AND EXISTS "${QORE_QCC_FORMAT_STAMP}")
    file(TIMESTAMP "${QORE_QCC_FORMAT_STAMP}" _qcc_format_timestamp "%s" UTC)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/QoreQmodPathUtils.cmake")

# Flat modules have the same relative path in qlib and qlib-qmod. Split
# modules likewise use <name>/<name>.qmod in both trees.
file(GLOB_RECURSE _built_qmods LIST_DIRECTORIES false
    RELATIVE "${QORE_BUILD_QMOD_DIR}" "${QORE_BUILD_QMOD_DIR}/*.qmod")
foreach(_rel IN LISTS _built_qmods)
    set(_qmod "${QORE_BUILD_QMOD_DIR}/${_rel}")
    # a link is compared with the qmod by physical path: it may name the qmod otherwise (through a symbolic link, or
    # on macOS by /private/tmp/... where CMake names it /tmp/...)
    _qore_qmod_physical_path("${_qmod}" "${QORE_BUILD_QMOD_DIR}" _qmod_abs)
    set(_link "${QORE_SOURCE_QLIB_DIR}/${_rel}")
    get_filename_component(_link_dir "${_link}" DIRECTORY)
    get_filename_component(_name "${_link}" NAME_WE)

    # Do not create links for qmods built from sources outside qlib.
    if (NOT EXISTS "${_link_dir}/${_name}.qm")
        continue()
    endif()

    # A qcc format change invalidates every AOT qmod.  The build graph removes
    # source links when the format stamp changes, but configure-time healing
    # must not recreate those links from older artifacts before their targets
    # rebuild.  Equal timestamps are accepted for filesystems with one-second
    # timestamp precision; the qmod target itself depends on the format stamp
    # and performs the authoritative rebuild check.
    if (NOT "${_qcc_format_timestamp}" STREQUAL "")
        file(TIMESTAMP "${_qmod}" _qmod_timestamp "%s" UTC)
        if (_qmod_timestamp LESS _qcc_format_timestamp)
            # only a link to this stale artifact is removed; a link into another build tree belongs to that tree
            if (IS_SYMLINK "${_link}")
                file(READ_SYMLINK "${_link}" _current)
                _qore_qmod_physical_path("${_current}" "${_link_dir}" _current)
                if ("${_current}" STREQUAL "${_qmod_abs}")
                    file(REMOVE "${_link}")
                    math(EXPR _removed "${_removed} + 1")
                endif()
            endif()
            math(EXPR _stale "${_stale} + 1")
            continue()
        endif()
    endif()

    if (IS_SYMLINK "${_link}")
        file(READ_SYMLINK "${_link}" _current)
        _qore_qmod_physical_path("${_current}" "${_link_dir}" _current)
        if ("${_current}" STREQUAL "${_qmod_abs}")
            continue()
        endif()
        file(REMOVE "${_link}")
        file(CREATE_LINK "${_qmod}" "${_link}" SYMBOLIC)
        math(EXPR _fixed "${_fixed} + 1")
    elseif (EXISTS "${_link}")
        # Never replace a real file.
        continue()
    else()
        file(CREATE_LINK "${_qmod}" "${_link}" SYMBOLIC)
        math(EXPR _created "${_created} + 1")
    endif()
endforeach()

# Remove generated links whose build artifact no longer exists. Real files are
# never removed.
file(GLOB_RECURSE _source_qmods LIST_DIRECTORIES false
    "${QORE_SOURCE_QLIB_DIR}/*.qmod")
foreach(_link IN LISTS _source_qmods)
    if (IS_SYMLINK "${_link}")
        get_filename_component(_target "${_link}" REALPATH)
        if (NOT EXISTS "${_target}")
            file(REMOVE "${_link}")
            math(EXPR _removed "${_removed} + 1")
        endif()
    endif()
endforeach()

if (_created OR _fixed OR _removed OR _stale)
    message(STATUS
        "Source qmod symlinks ensured: ${_created} created, ${_fixed} fixed, "
        "${_removed} removed, ${_stale} stale artifact(s) skipped")
endif()
