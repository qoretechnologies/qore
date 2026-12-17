# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
#
# Selects the qore that probes the optional external binary modules for qore-aot-probe.stamp (root CMakeLists.txt).
#
# The probe records which external modules the qlib qmods are compiled with, so it must run a qore of this build:
# the qore of this build's install prefix, of this version and with the module directories of this configuration,
# run without inherited library search variables, so that it loads the library of its own installation.  A qore found
# elsewhere (PATH, CMAKE_PREFIX_PATH, CMAKE_PROGRAM_PATH, or a cached path from an earlier configure) may be another
# installation with another library, which records the modules that it can load, not those that the qmods are
# compiled with.  The selection is made at every configure and never cached, so a configure before the install prefix
# has a qore records that no qore is available yet, and the next configure after the install probes with it.
#
# QORE_AOT_PROBE_QORE, when set, names the qore to probe with, used as given.  A relative path given with an untyped
# -D is relative to the directory that cmake runs in (CMake makes an untyped -D value of a FILEPATH entry absolute);
# any other relative path (a typed -D...:FILEPATH, an initial cache script, a cache editor) is relative to the
# build directory.  The probe loads the modules of the external module directories with it, so it must be able to
# load them: in a cross build, whose modules are built for the target, a qore of the build host records them as
# missing unless the directories hold modules that it can load.
#
# Uses: VERSION, MODULE_VER_DIR, CMAKE_INSTALL_FULL_BINDIR, CMAKE_EXECUTABLE_SUFFIX, CMAKE_CROSSCOMPILING and
# QORE_AOT_PROBE_QORE.

set(QORE_AOT_PROBE_QORE "" CACHE FILEPATH
    "qore to probe the optional external binary modules with (default: the install prefix's qore of this build)")

# the environment variables that would make a qore load a library other than that of its own installation
set(QORE_AOT_PROBE_ENV_UNSET
    --unset=LD_LIBRARY_PATH --unset=LD_PRELOAD
    --unset=DYLD_LIBRARY_PATH --unset=DYLD_FALLBACK_LIBRARY_PATH --unset=DYLD_INSERT_LIBRARIES)

# qore_aot_probe_interpreter(<exe-var> <origin-var>)
# Sets <exe-var> to the qore to probe with, or to an empty string if there is none, and <origin-var> to a one-line
# description of the choice (for the configure output and qore-aot-probe-origin.txt).
function(qore_aot_probe_interpreter exe_var origin_var)
    if (NOT "${QORE_AOT_PROBE_QORE}" STREQUAL "")
        get_filename_component(explicit "${QORE_AOT_PROBE_QORE}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
        if (NOT EXISTS "${explicit}" OR IS_DIRECTORY "${explicit}")
            message(FATAL_ERROR "QORE_AOT_PROBE_QORE: \"${QORE_AOT_PROBE_QORE}\" (${explicit}) is not a file")
        endif()
        set(${exe_var} "${explicit}" PARENT_SCOPE)
        set(${origin_var} "explicit: ${explicit} (QORE_AOT_PROBE_QORE)" PARENT_SCOPE)
        return()
    endif()
    set(candidate "${CMAKE_INSTALL_FULL_BINDIR}/qore${CMAKE_EXECUTABLE_SUFFIX}")
    set(${exe_var} "" PARENT_SCOPE)
    if (CMAKE_CROSSCOMPILING)
        set(${origin_var} "none: a cross build cannot run the qore of its install prefix; set QORE_AOT_PROBE_QORE"
            PARENT_SCOPE)
        return()
    endif()
    if (NOT EXISTS "${candidate}" OR IS_DIRECTORY "${candidate}")
        set(${origin_var} "none: no qore in the install prefix yet (${candidate})" PARENT_SCOPE)
        return()
    endif()
    # the library that the candidate loads must be of this version and have the module directories of this
    # configuration; a relative module directory (Windows) is relative to the installation, so only the version
    # can be compared there
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env ${QORE_AOT_PROBE_ENV_UNSET} QORE_MODULE_DIR= QORE_MODULE_DIR_ONLY=1
            "${candidate}" -ne
            "hash<auto> h = get_qore_library_info(); printf(\"%s\\n%s\\n\", h.VersionString, h.BinaryModuleVerDir);"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        OUTPUT_STRIP_TRAILING_WHITESPACE
        TIMEOUT 60)
    if (NOT rc EQUAL 0)
        string(STRIP "${err}" err)
        set(${origin_var} "none: ${candidate} does not run (${rc}: ${err})" PARENT_SCOPE)
        return()
    endif()
    string(REPLACE "\r" "" out "${out}")
    string(REPLACE "\n" ";" fields "${out}")
    list(LENGTH fields count)
    if (NOT count EQUAL 2)
        set(${origin_var} "none: ${candidate} reports no version and module directory" PARENT_SCOPE)
        return()
    endif()
    list(GET fields 0 version)
    list(GET fields 1 module_ver_dir)
    if (NOT version STREQUAL "${VERSION}")
        set(${origin_var} "none: ${candidate} is version ${version}, not ${VERSION}" PARENT_SCOPE)
        return()
    endif()
    if (IS_ABSOLUTE "${MODULE_VER_DIR}" AND NOT module_ver_dir STREQUAL "${MODULE_VER_DIR}")
        set(${origin_var}
            "none: ${candidate} uses the module directory ${module_ver_dir}, not ${MODULE_VER_DIR}" PARENT_SCOPE)
        return()
    endif()
    set(${exe_var} "${candidate}" PARENT_SCOPE)
    set(${origin_var} "install prefix: ${candidate} (version ${version}, ${module_ver_dir})" PARENT_SCOPE)
endfunction()
