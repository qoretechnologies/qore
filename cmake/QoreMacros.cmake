#
# Qore Programming Languages cmake macros
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#

include(CMakeParseArguments)

# The Ninja generators give Ninja the DEPFILE of a custom command as it is under policy CMP0116 OLD, the setting of a
# project whose cmake_minimum_required() is older than 3.20, as the Qore build's is.  qcc writes the target of a
# depfile as the absolute path of its output, and Ninja, which names the outputs of a build tree by paths relative to
# it, takes a depfile whose first target is not the output of its edge for an invalid one: every qmod was compiled
# again by every Ninja build (qore#7189).  With NEW, CMake rewrites each depfile for Ninja (cmake_transform_depfile)
# into one that names the paths as Ninja does; the depfile that qcc writes is left as it is for the module loader.
# The functions and macros of this file keep the policy settings of their definition, so this applies to every rule
# they create, in the Qore build and in a project that loads this file with find_package(Qore), whatever the
# project's own setting; the file's policy scope (pushed here, popped at its end) keeps the setting from the code that
# includes it, also where include() pushes none (CMP0011 not set, as in a script run with cmake -P).  CMake before
# 3.20 has no such policy and no rewriting.  Every depfile of these rules names its paths absolutely, so NEW, which
# reads a relative path as relative to the current binary directory instead of the top one, changes nothing else.
cmake_policy(PUSH)
if (POLICY CMP0116)
    cmake_policy(SET CMP0116 NEW)
endif ()

if (NOT DEFINED QORE_CMAKE_DIR)
    get_filename_component(QORE_CMAKE_DIR "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
endif ()

# Atomic link outputs (see design/atomic-link-outputs.md).
#
# Invariant: every executable, shared library and module (add_library(MODULE), i.e. every binary .qmod) built by a
# project that includes this file is linked to "<target>.partial" and renamed over "<target>" only after the link
# succeeds, so the target path holds the previous complete output or the new complete output, never a partial one.
#
# Why: GNU BFD ld truncates its output in place (unlink, then O_CREAT|O_TRUNC) and writes it during the link. A make
# killed with SIGKILL mid-link cannot apply .DELETE_ON_ERROR, which covers only the signals make catches, so it left a
# short or empty binary newer than its inputs; the next incremental make treated it as up to date and installed it
# (Qorus once installed a 0-byte qwf this way).
#
# How: CMake's own rule for the platform is kept and only its "-o <TARGET>" operand changes. The rule becomes a
# two-element command LIST (link, then rename), never one string joined with "&&": the Makefile generator runs
# link.txt through "cmake -E cmake_link_script", one command per list element, without a shell. A rule without
# "-o <TARGET>" fails the configure, as linking it in place would silently break the invariant.
#
# The macro is idempotent: a rule that already contains the marker "-o <TARGET>.partial" is left alone, so including
# this file more than once (Qore's own build, find_package(Qore) from a module) and Qorus's cmake/QorusLinker.cmake,
# which uses the same marker, apply it exactly once. It is a macro, run in the including scope after project() has
# enabled C and/or CXX, because the rule variables are directory-scoped (a function's set() would not reach the
# caller); subdirectories added afterwards inherit the rules. A language enabled after this file is included keeps
# CMake's in-place rule unless QORE_ATOMIC_LINK_RULES() is called again. MSVC-style compilers, whose rules have no
# "-o", are not changed.
macro (QORE_ATOMIC_LINK_RULES)
    foreach (_qore_atomic_link_lang C CXX)
        if (MSVC OR "${CMAKE_${_qore_atomic_link_lang}_COMPILER_FRONTEND_VARIANT}" STREQUAL "MSVC")
            continue()
        endif ()
        foreach (_qore_atomic_link_rule LINK_EXECUTABLE CREATE_SHARED_LIBRARY CREATE_SHARED_MODULE)
            set(_qore_atomic_link_var CMAKE_${_qore_atomic_link_lang}_${_qore_atomic_link_rule})
            # not defined: the language is not enabled
            if (NOT DEFINED ${_qore_atomic_link_var})
                continue()
            endif ()
            set(_qore_atomic_link_cmds "${${_qore_atomic_link_var}}")
            if (_qore_atomic_link_cmds MATCHES "-o <TARGET>\\.partial")
                continue()
            endif ()
            list(LENGTH _qore_atomic_link_cmds _qore_atomic_link_count)
            if (NOT _qore_atomic_link_count EQUAL 1)
                message(FATAL_ERROR "Qore: ${_qore_atomic_link_var} has ${_qore_atomic_link_count} commands; "
                    "expected one link command to redirect to <TARGET>.partial: ${_qore_atomic_link_cmds}")
            endif ()
            string(REGEX REPLACE "-o <TARGET>( |$)" "-o <TARGET>.partial\\1" _qore_atomic_link_partial
                "${_qore_atomic_link_cmds}")
            if (_qore_atomic_link_partial STREQUAL _qore_atomic_link_cmds)
                message(FATAL_ERROR "Qore: ${_qore_atomic_link_var} does not write \"-o <TARGET>\", so its output "
                    "cannot be linked to <TARGET>.partial and renamed into place: ${_qore_atomic_link_cmds}")
            endif ()
            set(${_qore_atomic_link_var} "${_qore_atomic_link_partial}"
                "\"${CMAKE_COMMAND}\" -E rename <TARGET>.partial <TARGET>")
        endforeach ()
    endforeach ()
    unset(_qore_atomic_link_lang)
    unset(_qore_atomic_link_rule)
    unset(_qore_atomic_link_var)
    unset(_qore_atomic_link_cmds)
    unset(_qore_atomic_link_count)
    unset(_qore_atomic_link_partial)
endmacro (QORE_ATOMIC_LINK_RULES)
QORE_ATOMIC_LINK_RULES()

# Global list to collect user module names for documentation cross-referencing
set(QORE_USER_MODULE_NAMES "" CACHE INTERNAL "List of user module names for doc cross-referencing")

# a module built against a Qore build tree (QORE_IN_BUILD_TREE, set by QoreConfig.cmake) runs the documentation
# tools of that tree, which are scripts in its source tree, with the tree's qore, as the qore on PATH is another
# Qore or none at all
if (NOT DEFINED QORE_QDX_COMMAND)
    if (QORE_IN_BUILD_TREE)
        set(QORE_QDX_COMMAND ${QORE_EXECUTABLE} ${QORE_QDX_EXECUTABLE})
    else ()
        set(QORE_QDX_COMMAND ${QORE_QDX_EXECUTABLE})
    endif ()
endif ()

# Sets <steps> to the commands that link the types of the language and of other modules in the documentation of a user
# module, to be run before doxygen, and <post_args> to the arguments for the post-processing of its pages.  Both are
# empty with a qdx of an earlier version, which refuses the options (its pages have no such links).
function(_qore_qdx_type_link_args steps post_args doxyfile)
    set(${steps} "" PARENT_SCOPE)
    set(${post_args} "" PARENT_SCOPE)
    # qdx is a script: its options are read from it, as it may not run before the build
    list(GET QORE_QDX_COMMAND -1 _qdx)
    if (NOT IS_ABSOLUTE "${_qdx}")
        find_program(_qore_qdx_path "${_qdx}" PATHS ENV PATH NO_DEFAULT_PATH)
        set(_qdx "${_qore_qdx_path}")
        unset(_qore_qdx_path CACHE)
    endif ()
    if (NOT EXISTS "${_qdx}")
        return()
    endif ()
    file(STRINGS "${_qdx}" _options REGEX "\"(U,use-namespaces|F,doxyfile=s)\"")
    list(LENGTH _options _count)
    if (_count EQUAL 2)
        set(${steps} COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --use-namespaces
            "${doxyfile}" PARENT_SCOPE)
        set(${post_args} "--doxyfile=${doxyfile}" PARENT_SCOPE)
    endif ()
endfunction()

option(QORE_GENERATE_JAVA_BINDINGS "Generate Java bindings with module documentation (requires JNI)" ON)

# Every module's documentation target writes its Java bindings with qjar into the one ${CMAKE_BINARY_DIR}/java
# tree, so the directory cannot be a BYPRODUCTS of these targets: Ninja requires each output to come from a single
# rule ("multiple rules generate java"), and a directory output also makes "ninja clean" fail, as it cannot remove a
# directory that is not empty.  The targets name it as a file to remove in a clean instead, which both generators
# remove recursively, as a Makefile clean removed the BYPRODUCTS directory before.  The qjar runs of different
# modules write the classes of their own module only, so they can run in parallel.
function (_qore_java_bindings_clean _target)
    set_property(TARGET ${_target} APPEND PROPERTY ADDITIONAL_CLEAN_FILES ${CMAKE_BINARY_DIR}/java)
endfunction()

# the binary modules that the documentation tools load: qdx requires astparser and Qdx, whose Util module requires
# yaml, json and reflection, and qjar requires reflection; a documentation target built in the same tree as these
# modules depends on them, as the tools cannot run before the modules are built
if (NOT DEFINED QORE_DOC_TOOL_MODULES)
    set(QORE_DOC_TOOL_MODULES astparser reflection yaml json)
endif ()

if (NOT DEFINED QORE_QJAR_COMMAND)
    if (QORE_IN_BUILD_TREE)
        set(QORE_QJAR_COMMAND ${QORE_EXECUTABLE} ${QORE_QJAR_EXECUTABLE})
    else ()
        set(QORE_QJAR_COMMAND ${QORE_QJAR_EXECUTABLE})
    endif ()
endif ()
# the modules of a Qore build tree, which its documentation tools load, come before any other module directory of
# the documentation tools; empty for an installed Qore
set(_QORE_DOCS_BUILDTREE_MODULE_PATH "")
if (QORE_IN_BUILD_TREE AND DEFINED QORE_BUILDTREE_USER_MODULE_PATH)
    set(_QORE_DOCS_BUILDTREE_MODULE_PATH "${QORE_BUILDTREE_USER_MODULE_PATH}")
endif ()
if (NOT DEFINED QORE_BINARY_MODULE_INSTALL_COMPONENT)
    set(QORE_BINARY_MODULE_INSTALL_COMPONENT Unspecified)
endif()
if (NOT DEFINED QORE_QM_SOURCE_INSTALL_COMPONENT)
    set(QORE_QM_SOURCE_INSTALL_COMPONENT Unspecified)
endif()
if (NOT DEFINED QORE_QMOD_INSTALL_COMPONENT)
    set(QORE_QMOD_INSTALL_COMPONENT Unspecified)
endif()
# the qmod AOT compile of a user module takes QORE_QMOD_COMPILE_ENV[_<name>] and QORE_QMOD_COMPILE_DEPENDS[_<name>]
# (see QORE_EXTERNAL_USER_MODULE(); qore#8654)
set(QORE_HAVE_QMOD_COMPILE_ENV TRUE)
# qore_external_user_module() reads QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT (flat or per-module)
set(QORE_HAVE_EXTERNAL_USER_MODULE_METADATA_LAYOUT TRUE)
if (NOT DEFINED QORE_DOC_DEFINES)
    set(_QORE_DOC_DEFINES_LIST QORE_QDX_RUN)
    if (WIN32 OR MSYS OR MINGW)
        list(APPEND _QORE_DOC_DEFINES_LIST Windows)
    else (WIN32 OR MSYS OR MINGW)
        list(APPEND _QORE_DOC_DEFINES_LIST Unix)
    endif (WIN32 OR MSYS OR MINGW)
    string(TOLOWER "${CMAKE_BUILD_TYPE}" _QORE_DOC_BUILD_TYPE_LWR)
    if (_QORE_DOC_BUILD_TYPE_LWR MATCHES "debug")
        list(APPEND _QORE_DOC_DEFINES_LIST QoreDebug)
    endif ()
    if (DEFINED HAVE_TERMIOS_H AND HAVE_TERMIOS_H)
        list(APPEND _QORE_DOC_DEFINES_LIST HAVE_TERMIOS)
    endif ()
    string(REPLACE ";" "," QORE_DOC_DEFINES "${_QORE_DOC_DEFINES_LIST}")
    if (DEFINED ENV{QORE_DOC_DEFINES})
        set(_QORE_DOC_DEFINES_ENV "$ENV{QORE_DOC_DEFINES}")
        string(REGEX REPLACE "[ \t\r\n]+" "," _QORE_DOC_DEFINES_ENV "${_QORE_DOC_DEFINES_ENV}")
        if (QORE_DOC_DEFINES AND _QORE_DOC_DEFINES_ENV)
            set(QORE_DOC_DEFINES "${QORE_DOC_DEFINES},${_QORE_DOC_DEFINES_ENV}")
        elseif (_QORE_DOC_DEFINES_ENV)
            set(QORE_DOC_DEFINES "${_QORE_DOC_DEFINES_ENV}")
        endif ()
    endif ()
endif ()
# Pass this assignment list through cmake -E env. VERBATIM can quote a whole
# assignment when paths contain spaces or tildes, which is not a shell assignment.
if (NOT DEFINED QORE_DOCS_ENV)
    if (DEFINED QORE_MODULE_DIR_FOR_DOCS)
        set(_qore_docs_module_dir "${QORE_MODULE_DIR_FOR_DOCS}")
    elseif (DEFINED ENV{QORE_MODULE_DIR})
        set(_qore_docs_module_dir "$ENV{QORE_MODULE_DIR}")
    endif ()
    if (NOT "${_QORE_DOCS_BUILDTREE_MODULE_PATH}" STREQUAL "")
        if ("${_qore_docs_module_dir}" STREQUAL "")
            set(_qore_docs_module_dir "${_QORE_DOCS_BUILDTREE_MODULE_PATH}")
        else ()
            set(_qore_docs_module_dir "${_QORE_DOCS_BUILDTREE_MODULE_PATH}:${_qore_docs_module_dir}")
        endif ()
    endif ()
    if (DEFINED _qore_docs_module_dir)
        set(QORE_DOCS_ENV QORE_MODULE_DIR=${_qore_docs_module_dir} QORE_DOC_DEFINES=${QORE_DOC_DEFINES})
    else ()
        set(QORE_DOCS_ENV QORE_DOC_DEFINES=${QORE_DOC_DEFINES})
    endif ()
    unset(_qore_docs_module_dir)
endif ()

function(QORE_WRITE_IF_CHANGED _path _content)
    get_filename_component(_qore_write_if_changed_dir "${_path}" DIRECTORY)
    if (_qore_write_if_changed_dir)
        file(MAKE_DIRECTORY "${_qore_write_if_changed_dir}")
    endif ()

    set(_current)
    if (EXISTS "${_path}")
        file(READ "${_path}" _current)
    endif ()
    if (NOT "${_current}" STREQUAL "${_content}")
        file(WRITE "${_path}" "${_content}")
    endif ()
endfunction()

function(QORE_CONTENT_DIGEST_TARGET _target)
    set(options ALL)
    set(oneValueArgs OUTPUT STAMP INPUT_LIST)
    set(multiValueArgs INPUTS DEPENDS)
    cmake_parse_arguments(_QORE_CDT "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if (NOT _QORE_CDT_OUTPUT)
        message(FATAL_ERROR "QORE_CONTENT_DIGEST_TARGET(${_target}) requires OUTPUT")
    endif ()
    if (_QORE_CDT_INPUT_LIST AND _QORE_CDT_INPUTS)
        message(FATAL_ERROR "QORE_CONTENT_DIGEST_TARGET(${_target}) accepts INPUT_LIST or INPUTS, not both")
    endif ()
    if (NOT _QORE_CDT_INPUT_LIST AND NOT _QORE_CDT_INPUTS)
        message(FATAL_ERROR "QORE_CONTENT_DIGEST_TARGET(${_target}) requires INPUT_LIST or INPUTS")
    endif ()

    if (_QORE_CDT_STAMP)
        set(_qore_cdt_stamp "${_QORE_CDT_STAMP}")
    else ()
        set(_qore_cdt_stamp "${_QORE_CDT_OUTPUT}.stamp")
    endif ()

    if (_QORE_CDT_INPUT_LIST)
        set(_qore_cdt_input_list "${_QORE_CDT_INPUT_LIST}")
        set(_qore_cdt_input_deps "${_qore_cdt_input_list}")
    else ()
        set(_qore_cdt_input_list "${CMAKE_CURRENT_BINARY_DIR}/${_target}-inputs.txt")
        set(_qore_cdt_input_content)
        foreach(_qore_cdt_input ${_QORE_CDT_INPUTS})
            string(APPEND _qore_cdt_input_content "${_qore_cdt_input}\n")
        endforeach()
        QORE_WRITE_IF_CHANGED("${_qore_cdt_input_list}" "${_qore_cdt_input_content}")
        set(_qore_cdt_input_deps "${_qore_cdt_input_list}" ${_QORE_CDT_INPUTS})
    endif ()

    set(_qore_cdt_script "${QORE_CMAKE_DIR}/QoreWriteContentDigest.cmake")
    add_custom_command(
        OUTPUT ${_qore_cdt_stamp}
        BYPRODUCTS ${_QORE_CDT_OUTPUT}
        COMMAND ${CMAKE_COMMAND}
            -DINPUT_LIST=${_qore_cdt_input_list}
            -DOUTPUT=${_QORE_CDT_OUTPUT}
            -DSUCCESS_STAMP=${_qore_cdt_stamp}
            -P ${_qore_cdt_script}
        DEPENDS
            ${_qore_cdt_script}
            ${_qore_cdt_input_deps}
            ${_QORE_CDT_DEPENDS}
        COMMENT "Checking ${_target} input content"
        VERBATIM
    )

    if (_QORE_CDT_ALL)
        add_custom_target(${_target} ALL DEPENDS ${_qore_cdt_stamp})
    else ()
        add_custom_target(${_target} DEPENDS ${_qore_cdt_stamp})
    endif ()
endfunction()

# Returns the in-tree binary-module directories as a colon-separated QORE_MODULE_DIR fragment.
#
# Binary modules are emitted to <build>/modules/<name>/<name>-api-<ver>.qmod, and none of those
# directories is on the module path by default.  Without them, a user module that %requires an
# in-tree binary module (ex: a module using json's jws_sign()) resolves the *installed* copy of
# that module at AOT parse time, so anything added to the module in this tree is invisible.  The
# artifact still compiles, but every slot referencing the new symbol fails to register at runtime.
#
# The list is derived from the source tree because the binary directories do not exist yet on a
# fresh configure; entries that never materialize are simply ignored when the path is searched.
function(QORE_GET_BINARY_MODULE_PATH _out_var)
    set(_qore_bm_path "")
    file(GLOB _qore_bm_dirs LIST_DIRECTORIES true "${CMAKE_SOURCE_DIR}/modules/*")
    foreach (_qore_bm_dir ${_qore_bm_dirs})
        if (IS_DIRECTORY "${_qore_bm_dir}")
            get_filename_component(_qore_bm_name "${_qore_bm_dir}" NAME)
            if (_qore_bm_path STREQUAL "")
                set(_qore_bm_path "${CMAKE_BINARY_DIR}/modules/${_qore_bm_name}")
            else ()
                set(_qore_bm_path "${_qore_bm_path}:${CMAKE_BINARY_DIR}/modules/${_qore_bm_name}")
            endif ()
        endif ()
    endforeach ()
    set(${_out_var} "${_qore_bm_path}" PARENT_SCOPE)
endfunction()

#! Returns the LD_LIBRARY_PATH for AOT compilation and metadata extraction
# Search the module build directory and the selected Qore library. Do not append the configuring shell's
# LD_LIBRARY_PATH: a reconfigure during install with a different environment changes the generated commands
# and CMake removes their outputs before installation (qore#9116).
function(QORE_GET_AOT_LIBRARY_PATH _out_var)
    set(_qore_aot_library_path "${CMAKE_BINARY_DIR}")
    if (DEFINED QORE_LIBRARY AND IS_ABSOLUTE "${QORE_LIBRARY}")
        get_filename_component(_qore_aot_library_dir "${QORE_LIBRARY}" DIRECTORY)
        string(APPEND _qore_aot_library_path ":${_qore_aot_library_dir}")
    endif()
    set(${_out_var} "${_qore_aot_library_path}" PARENT_SCOPE)
endfunction()

function(QORE_GET_QCC_COMMAND _out_var)
    if (TARGET qcc)
        set(_qore_qcc_command $<TARGET_FILE:qcc>)
    elseif (DEFINED QORE_QCC_EXECUTABLE AND NOT "${QORE_QCC_EXECUTABLE}" STREQUAL "")
        set(_qore_qcc_command ${QORE_QCC_EXECUTABLE})
    else ()
        message(FATAL_ERROR "qcc is required but neither target qcc nor QORE_QCC_EXECUTABLE is available")
    endif ()
    set(${_out_var} ${_qore_qcc_command} PARENT_SCOPE)
endfunction()

function(QORE_GET_QCC_DEPS _out_var)
    set(options TRACK_BINARY)
    set(oneValueArgs QCC_COMMAND)
    cmake_parse_arguments(_QORE_GQD "${options}" "${oneValueArgs}" "" ${ARGN})

    if (_QORE_GQD_QCC_COMMAND)
        set(_qore_qcc_command "${_QORE_GQD_QCC_COMMAND}")
    else ()
        QORE_GET_QCC_COMMAND(_qore_qcc_command)
    endif ()

    # Resolving the stamp and deciding whether to track the library are separate
    # questions.  They used to share one if/elseif chain, which made the library
    # dependency below reachable only when NO format stamp variable was set --
    # and QoreConfig.cmake always sets QORE_QCC_FORMAT_STAMP, for a build-tree
    # qore as much as an installed one.  Every out-of-tree consumer therefore
    # took the first branch, and the library dependency this function documents
    # was dead code: object manifests carried the stamp and no trace of libqore.
    set(_deps)
    set(_qore_qcc_format_stamp)
    if (DEFINED QORE_QCC_FORMAT_STAMP AND NOT "${QORE_QCC_FORMAT_STAMP}" STREQUAL "")
        set(_qore_qcc_format_stamp "${QORE_QCC_FORMAT_STAMP}")
    elseif (DEFINED QCC_FORMAT_STAMP AND NOT "${QCC_FORMAT_STAMP}" STREQUAL "")
        set(_qore_qcc_format_stamp "${QCC_FORMAT_STAMP}")
    elseif (IS_ABSOLUTE "${_qore_qcc_command}" AND EXISTS "${_qore_qcc_command}")
        get_filename_component(_qore_qcc_dir "${_qore_qcc_command}" DIRECTORY)
        set(_qore_qcc_candidate_stamp "${_qore_qcc_dir}/qcc-format.stamp")
        if (EXISTS "${_qore_qcc_candidate_stamp}")
            set(_qore_qcc_format_stamp "${_qore_qcc_candidate_stamp}")
        endif ()
    endif ()
    if (_qore_qcc_format_stamp)
        list(APPEND _deps ${_qore_qcc_format_stamp})
    endif ()

    # The format stamp only advances when one of the curated qcc format sources
    # changes, but AOT output is generated by libqore, whose codegen spans far
    # more of the library than that list names.  An installed qore that changed
    # codegen anywhere else therefore leaves every consumer .qo silently stale,
    # which surfaces much later as a link or deferred-resolution error naming a
    # file the developer never touched.  A reinstall is rare and a full .qo
    # rebuild is cheap, so against an installed qore the library itself is the
    # dependency; in a build tree the curated list alone keeps iteration fast,
    # and a configure-time audit keeps that list honest (see CMakeLists.txt).
    #
    # QORE_IN_BUILD_TREE is exported by QoreConfig.cmake.  qore's own build
    # defines neither it nor QORE_LIBRARY, so it is in-tree by both tests.
    if (NOT QORE_IN_BUILD_TREE AND DEFINED QORE_LIBRARY
            AND IS_ABSOLUTE "${QORE_LIBRARY}" AND EXISTS "${QORE_LIBRARY}")
        list(APPEND _deps ${QORE_LIBRARY})
    endif ()

    if (_QORE_GQD_TRACK_BINARY OR NOT _deps)
        if (IS_ABSOLUTE "${_qore_qcc_command}" AND EXISTS "${_qore_qcc_command}")
            list(APPEND _deps ${_qore_qcc_command})
        endif ()
    endif ()
    set(${_out_var} ${_deps} PARENT_SCOPE)
endfunction()

function(QORE_QCC_SIDECAR_PATHS _output)
    set(options)
    set(oneValueArgs DEPFILE INDEX_JSON STATUS_JSON SUCCESS_STAMP CONTENT_STAMP
        COMPILE_CONTRACT_STAMP AGGREGATE_CONTRACT_STAMP DECLARATION_CONTRACT_STAMP MANIFEST_JSON)
    cmake_parse_arguments(_QORE_QSP "${options}" "${oneValueArgs}" "" ${ARGN})

    if (_QORE_QSP_DEPFILE)
        set(${_QORE_QSP_DEPFILE} "${_output}.d" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_INDEX_JSON)
        set(${_QORE_QSP_INDEX_JSON} "${_output}.idx.json" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_STATUS_JSON)
        set(${_QORE_QSP_STATUS_JSON} "${_output}.status.json" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_SUCCESS_STAMP)
        set(${_QORE_QSP_SUCCESS_STAMP} "${_output}.stamp" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_CONTENT_STAMP)
        set(${_QORE_QSP_CONTENT_STAMP} "${_output}.content.stamp" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_COMPILE_CONTRACT_STAMP)
        set(${_QORE_QSP_COMPILE_CONTRACT_STAMP}
            "${_output}.compile-contract.stamp" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_AGGREGATE_CONTRACT_STAMP)
        set(${_QORE_QSP_AGGREGATE_CONTRACT_STAMP}
            "${_output}.aggregate-contract.stamp" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_DECLARATION_CONTRACT_STAMP)
        set(${_QORE_QSP_DECLARATION_CONTRACT_STAMP}
            "${_output}.declaration-contract.stamp" PARENT_SCOPE)
    endif ()
    if (_QORE_QSP_MANIFEST_JSON)
        set(${_QORE_QSP_MANIFEST_JSON} "${_output}.source.manifest.json" PARENT_SCOPE)
    endif ()
endfunction()

function(QORE_QCC_SIDECAR_FLAGS _out_var _output)
    set(options ALL DEPFILE INDEX_JSON STATUS_JSON SUCCESS_STAMP CONTENT_STAMP
        COMPILE_CONTRACT_STAMP AGGREGATE_CONTRACT_STAMP DECLARATION_CONTRACT_STAMP MANIFEST_JSON
        SKIP_IF_MANIFEST_CURRENT
        QO_INPUT_CONTENT_STAMPS COMPILE_CONTRACT_DEPENDENCIES
        SCRIPT_AGGREGATE_NATIVE_REGISTERS)
    set(oneValueArgs DEPFILE_TARGET QOLINK_MAP AGGREGATE_SYMBOL SCRIPT_AGGREGATE)
    cmake_parse_arguments(_QORE_QSF "${options}" "${oneValueArgs}" "" ${ARGN})

    if (_QORE_QSF_ALL)
        set(_QORE_QSF_DEPFILE TRUE)
        set(_QORE_QSF_INDEX_JSON TRUE)
        set(_QORE_QSF_STATUS_JSON TRUE)
        set(_QORE_QSF_SUCCESS_STAMP TRUE)
        set(_QORE_QSF_CONTENT_STAMP TRUE)
        set(_QORE_QSF_COMPILE_CONTRACT_STAMP TRUE)
        set(_QORE_QSF_AGGREGATE_CONTRACT_STAMP TRUE)
        set(_QORE_QSF_DECLARATION_CONTRACT_STAMP TRUE)
        set(_QORE_QSF_COMPILE_CONTRACT_DEPENDENCIES TRUE)
        set(_QORE_QSF_MANIFEST_JSON TRUE)
        set(_QORE_QSF_SKIP_IF_MANIFEST_CURRENT TRUE)
    endif ()

    set(_flags)
    if (_QORE_QSF_DEPFILE)
        list(APPEND _flags "--depfile=${_output}.d")
    endif ()
    if (_QORE_QSF_DEPFILE_TARGET)
        list(APPEND _flags "--depfile-target=${_QORE_QSF_DEPFILE_TARGET}")
    endif ()
    if (_QORE_QSF_INDEX_JSON)
        list(APPEND _flags "--write-index-json=${_output}.idx.json")
    endif ()
    if (_QORE_QSF_STATUS_JSON)
        list(APPEND _flags "--write-status-json=${_output}.status.json")
    endif ()
    if (_QORE_QSF_SUCCESS_STAMP)
        list(APPEND _flags "--success-stamp=${_output}.stamp")
    endif ()
    if (_QORE_QSF_CONTENT_STAMP)
        list(APPEND _flags "--content-stamp=${_output}.content.stamp")
    endif ()
    if (_QORE_QSF_COMPILE_CONTRACT_STAMP)
        list(APPEND _flags
            "--compile-contract-stamp=${_output}.compile-contract.stamp")
    endif ()
    if (_QORE_QSF_AGGREGATE_CONTRACT_STAMP)
        list(APPEND _flags
            "--aggregate-contract-stamp=${_output}.aggregate-contract.stamp")
    endif ()
    if (_QORE_QSF_DECLARATION_CONTRACT_STAMP)
        list(APPEND _flags
            "--declaration-contract-stamp=${_output}.declaration-contract.stamp")
    endif ()
    if (_QORE_QSF_COMPILE_CONTRACT_DEPENDENCIES)
        list(APPEND _flags "--depfile-compile-contract-stamps")
    endif ()
    if (_QORE_QSF_MANIFEST_JSON)
        list(APPEND _flags "--write-manifest=${_output}.source.manifest.json")
    endif ()
    if (_QORE_QSF_SKIP_IF_MANIFEST_CURRENT)
        list(APPEND _flags "--skip-if-manifest-current")
    endif ()
    if (_QORE_QSF_QO_INPUT_CONTENT_STAMPS)
        list(APPEND _flags "--depfile-qo-input-content-stamps")
    endif ()
    if (_QORE_QSF_QOLINK_MAP)
        list(APPEND _flags "--qolink-map=${_QORE_QSF_QOLINK_MAP}")
    endif ()
    if (_QORE_QSF_AGGREGATE_SYMBOL)
        list(APPEND _flags "--aggregate-symbol=${_QORE_QSF_AGGREGATE_SYMBOL}")
    endif ()
    if (_QORE_QSF_SCRIPT_AGGREGATE)
        list(APPEND _flags "--script-aggregate=${_QORE_QSF_SCRIPT_AGGREGATE}")
    endif ()
    if (_QORE_QSF_SCRIPT_AGGREGATE_NATIVE_REGISTERS)
        list(APPEND _flags "--script-aggregate-native-registers")
    endif ()

    set(${_out_var} ${_flags} PARENT_SCOPE)
endfunction()

# The identity that names a source's objects and sidecars: the same rule as qore_aot_script_source_id() in libqore,
# which names the objects of a batch compile (qcc -c --output-dir).  It is the real path with every byte outside
# [A-Za-z0-9_] replaced by "_"; when that is longer than 128 bytes (QORE_AOT_SOURCE_ID_MAX), it is "_h", the first 32
# hex digits of the SHA-256 digest of the real path, "_" and the last 93 bytes of the replaced path, so that the file
# names derived from it fit within the file-name limit (NAME_MAX) whatever the length of the path (qore#8136)
function(QORE_QCC_SOURCE_ID _out_var _path)
    get_filename_component(_qore_qcc_source_id_abs "${_path}" ABSOLUTE)
    get_filename_component(_qore_qcc_source_id_real "${_qore_qcc_source_id_abs}" REALPATH)
    string(REGEX REPLACE "[^A-Za-z0-9_]" "_" _qore_qcc_source_id "${_qore_qcc_source_id_real}")
    string(LENGTH "${_qore_qcc_source_id}" _qore_qcc_source_id_len)
    if (_qore_qcc_source_id_len GREATER 128)
        string(SHA256 _qore_qcc_source_id_hash "${_qore_qcc_source_id_real}")
        string(SUBSTRING "${_qore_qcc_source_id_hash}" 0 32 _qore_qcc_source_id_hash)
        math(EXPR _qore_qcc_source_id_tail "${_qore_qcc_source_id_len} - 93")
        string(SUBSTRING "${_qore_qcc_source_id}" ${_qore_qcc_source_id_tail} -1 _qore_qcc_source_id)
        set(_qore_qcc_source_id "_h${_qore_qcc_source_id_hash}_${_qore_qcc_source_id}")
    endif ()
    set(${_out_var} "${_qore_qcc_source_id}" PARENT_SCOPE)
endfunction()

function(QORE_QCC_HELPER_PATH _out_var _name)
    if ("${_name}" STREQUAL "qore-qo-incremental"
            AND DEFINED QORE_QCC_INCREMENTAL_HELPER
            AND NOT "${QORE_QCC_INCREMENTAL_HELPER}" STREQUAL "")
        set(_qore_qcc_helper "${QORE_QCC_INCREMENTAL_HELPER}")
    elseif ("${_name}" STREQUAL "qore-qo-source-order"
            AND DEFINED QORE_QCC_SOURCE_ORDER_HELPER
            AND NOT "${QORE_QCC_SOURCE_ORDER_HELPER}" STREQUAL "")
        set(_qore_qcc_helper "${QORE_QCC_SOURCE_ORDER_HELPER}")
    elseif ("${_name}" STREQUAL "qore-qo-batch-bootstrap"
            AND DEFINED QORE_QCC_BATCH_BOOTSTRAP_HELPER
            AND NOT "${QORE_QCC_BATCH_BOOTSTRAP_HELPER}" STREQUAL "")
        set(_qore_qcc_helper "${QORE_QCC_BATCH_BOOTSTRAP_HELPER}")
    elseif ("${_name}" STREQUAL "qore-qo-incremental-plan"
            AND DEFINED QORE_QCC_INCREMENTAL_PLAN_HELPER
            AND NOT "${QORE_QCC_INCREMENTAL_PLAN_HELPER}" STREQUAL "")
        set(_qore_qcc_helper "${QORE_QCC_INCREMENTAL_PLAN_HELPER}")
    elseif ("${_name}" STREQUAL "qore-qo-prune"
            AND DEFINED QORE_QCC_PRUNE_HELPER
            AND NOT "${QORE_QCC_PRUNE_HELPER}" STREQUAL "")
        set(_qore_qcc_helper "${QORE_QCC_PRUNE_HELPER}")
    elseif (DEFINED QORE_CMAKE_DIR AND EXISTS "${QORE_CMAKE_DIR}/${_name}")
        set(_qore_qcc_helper "${QORE_CMAKE_DIR}/${_name}")
    elseif (EXISTS "${CMAKE_CURRENT_LIST_DIR}/../tools/${_name}")
        get_filename_component(_qore_qcc_helper "${CMAKE_CURRENT_LIST_DIR}/../tools/${_name}" REALPATH)
    elseif (EXISTS "${CMAKE_CURRENT_LIST_DIR}/${_name}")
        set(_qore_qcc_helper "${CMAKE_CURRENT_LIST_DIR}/${_name}")
    else ()
        message(FATAL_ERROR "cannot find Qore qcc helper ${_name}")
    endif ()
    set(${_out_var} "${_qore_qcc_helper}" PARENT_SCOPE)
endfunction()

# Resets the dependencies the Makefile generators consolidated from depfiles for
# the named targets, so that the next build reads them again from the depfiles
# that exist now.
#
# CMake keeps a target's consolidated dependencies when the depfiles that
# produced them no longer exist, and before CMake 4.0 it appends a rewritten
# depfile to them instead of replacing its previous entry.  An object group
# configured by an earlier QoreMacros.cmake gave every object recipe a depfile,
# and on an 895-source group the result was 1.7 GB of dependencies per target
# that every build had to read and write again, plus the temporary copies of
# interrupted rewrites.  Configuring rebuilds them from scratch; reading the
# group's remaining depfiles again costs a fraction of a second.
function(_QORE_QCC_RESET_COMPILER_DEPENDS)
    foreach(_qore_qcc_target ${ARGN})
        set(_qore_qcc_target_dir
            "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${_qore_qcc_target}.dir")
        if (NOT EXISTS "${_qore_qcc_target_dir}/compiler_depend.internal")
            continue()
        endif ()
        file(GLOB _qore_qcc_leftovers
            "${_qore_qcc_target_dir}/compiler_depend.make.tmp*"
            "${_qore_qcc_target_dir}/compiler_depend.internal.tmp*")
        file(REMOVE "${_qore_qcc_target_dir}/compiler_depend.internal"
            ${_qore_qcc_leftovers})
        # What CMake itself writes for a target whose dependencies were never
        # built; the target's build.make includes this file unconditionally.
        file(WRITE "${_qore_qcc_target_dir}/compiler_depend.make"
            "# Empty compiler generated dependencies file for ${_qore_qcc_target}.\n"
            "# This may be replaced when dependencies are built.\n")
    endforeach()
endfunction()

# Sets _out_var to the COMMAND that a custom command with a DEPFILE in target
# _target runs first, so that the Makefile generators read its depfile from
# scratch the next time; empty where that is not needed.
#
# The Makefile generators before CMake 4.0 append a rewritten "custom" depfile
# to the dependencies they consolidated from it before (cmDependsCompiler::
# CheckDependencies() in CMakeFiles/<target>.dir/compiler_depend.internal and
# .make) instead of replacing them, so a file that the command depended on once
# stays a dependency forever.  When that file is removed, the command is out of
# date in every build, and every rebuild appends another copy of its depfile.
# Removing the consolidated file makes CMake read the target's depfiles again
# when it next checks the target's dependencies, which keeps only what the
# command's current depfile names.  It is removed when the command runs, as
# the depfile is rewritten then; CMake 4.0 replaces the dependencies itself.
function(_QORE_DEPFILE_FRESH_READ_COMMAND _out_var _target)
    set(_qore_depfile_fresh_read_command)
    if (CMAKE_GENERATOR MATCHES "Makefiles" AND CMAKE_VERSION VERSION_LESS 4.0)
        set(_qore_depfile_fresh_read_command
            COMMAND ${CMAKE_COMMAND} -E rm -f
                "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${_target}.dir/compiler_depend.internal")
    endif ()
    set(${_out_var} ${_qore_depfile_fresh_read_command} PARENT_SCOPE)
endfunction()

# Sets _out_var to the extra DEPENDS of a custom command whose DEPFILE another rule rewrites (qore#7189)
#
# The Ninja generators give Ninja a copy of the depfile of a custom command under policy CMP0116 NEW (see the
# beginning of this file): CMake's cmake_transform_depfile, which runs with the command and so rewrites the copy only
# when the command runs.  A depfile that another rule rewrites (the group stamps of QORE_QCC_COMPILE_OBJECTS, whose
# depfiles the group's incremental plan rewrites for the next build) would then reach Ninja only after the command
# had run again for another reason, and an input it adds would not make the command run.  So with Ninja, the command
# also depends on its depfile: a rewrite makes it run, which refreshes the copy; the depfiles are written only when
# their content changes, so that happens only then.  The depfile is the output of a rule of its own that makes one
# naming only _target when there is none (a removed object directory, a first build; QoreEnsureDepfile.cmake), so
# Ninja never refuses the build for a missing input, nor takes an empty depfile for a missing one in every build; the
# command that writes it later replaces it.  A first build runs the command again in the next build (the depfile that
# it, or the incremental plan, writes for the next build is newer than its output), and so does the build after a
# rewrite by another rule; a command that writes its own depfile after it touches its output dates the depfile back
# (QORE_QCC_DEPFILE_DATE_BACK, see tools/qore-qo-batch-bootstrap), so that it does not.  The Makefile generators read
# the depfile itself.
function(_QORE_DEPFILE_REWRITTEN_ELSEWHERE_DEPENDS _out_var _depfile _target)
    set(_qore_depfile_depends)
    if (CMAKE_GENERATOR MATCHES "Ninja")
        add_custom_command(OUTPUT ${_depfile}
            COMMAND ${CMAKE_COMMAND} -DDEPFILE=${_depfile} -DTARGET=${_target}
                -P ${QORE_CMAKE_DIR}/QoreEnsureDepfile.cmake
            VERBATIM)
        set(_qore_depfile_depends ${_depfile})
    endif ()
    set(${_out_var} ${_qore_depfile_depends} PARENT_SCOPE)
endfunction()

function(_QORE_QCC_REGISTER_MANAGED_DIRS)
    foreach(_qore_qcc_managed_dir ${ARGN})
        get_filename_component(_qore_qcc_managed_dir_abs
            "${_qore_qcc_managed_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        set_property(GLOBAL APPEND PROPERTY QORE_QCC_MANAGED_DIRS
            "${_qore_qcc_managed_dir_abs}")
    endforeach()
endfunction()

function(_QORE_QCC_REGISTER_MANAGED_FILES)
    foreach(_qore_qcc_managed_file ${ARGN})
        get_filename_component(_qore_qcc_managed_file_abs
            "${_qore_qcc_managed_file}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        set_property(GLOBAL APPEND PROPERTY QORE_QCC_MANAGED_FILES
            "${_qore_qcc_managed_file_abs}")
    endforeach()
endfunction()

function(_QORE_QCC_OBJECT_ARTIFACT_PATHS _out_var _output)
    set(${_out_var}
        "${_output}"
        "${_output}.d"
        "${_output}.idx.json"
        "${_output}.status.json"
        "${_output}.content.stamp"
        "${_output}.compile-contract.stamp"
        "${_output}.aggregate-contract.stamp"
        "${_output}.declaration-contract.stamp"
        # Published like the other contracts, but not required to exist: a build
        # configured without --depfile-declaration-contract-stamps never asks for
        # one, and an object that publishes no body contract still writes an empty
        # file rather than none.  It is listed here so the pruner recognises it as
        # this object's rather than as a stale artifact to remove.
        "${_output}.body-contract.stamp"
        # The body-contract rows this object baked, written beside it only when it baked one
        # (see qcc's write_aot_body_contract_imports()); the scheduler digests just those rows.
        "${_output}.body-contract-imports"
        # The build-group sources this object's code needs declared wherever it is loaded, written beside it only
        # when it needs one (see qcc's write_aot_load_requires()); the scheduler closes preload sets over them.
        "${_output}.load-requires"
        "${_output}.stamp"
        "${_output}.source.manifest.json"
        "${_output}.source-parse-defines"
        "${_output}.lock"
        PARENT_SCOPE)
endfunction()

function(_QORE_QCC_LINK_ARTIFACT_PATHS _out_var _output)
    set(${_out_var}
        "${_output}"
        "${_output}.d"
        "${_output}.idx.json"
        "${_output}.status.json"
        "${_output}.content.stamp"
        "${_output}.stamp"
        "${_output}.qolink.json"
        "${_output}.qolink.manifest.json"
        "${_output}.qolink-context"
        PARENT_SCOPE)
endfunction()

function(_QORE_QCC_SCRIPT_ARTIFACT_PATHS _out_var _output)
    set(options INDEX_JSON)
    cmake_parse_arguments(_QORE_QSAP "${options}" "" "" ${ARGN})
    set(_qore_qcc_script_artifacts
        "${_output}"
        "${_output}.status.json"
        "${_output}.content.stamp"
        "${_output}.stamp"
        "${_output}.script-aggregate.manifest.json"
        "${_output}.script-aggregate-context")
    if (_QORE_QSAP_INDEX_JSON)
        list(APPEND _qore_qcc_script_artifacts "${_output}.idx.json")
    endif ()
    set(${_out_var} ${_qore_qcc_script_artifacts} PARENT_SCOPE)
endfunction()

# Reconcile all registered qcc outputs below explicit managed roots. Call this
# once after declaring every object group, qo-link aggregate, and script
# aggregate that belongs to the roots.
function(QORE_QCC_FINALIZE_MANAGED_OUTPUTS)
    set(options)
    set(oneValueArgs OUTPUT_ROOT SCRIPT_ROOT PLAN MANIFEST)
    cmake_parse_arguments(_QORE_QFM "${options}" "${oneValueArgs}" "" ${ARGN})

    if (NOT _QORE_QFM_OUTPUT_ROOT OR NOT _QORE_QFM_SCRIPT_ROOT)
        message(FATAL_ERROR
            "QORE_QCC_FINALIZE_MANAGED_OUTPUTS requires OUTPUT_ROOT and SCRIPT_ROOT")
    endif ()
    get_filename_component(_qore_qfm_output_root
        "${_QORE_QFM_OUTPUT_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    get_filename_component(_qore_qfm_script_root
        "${_QORE_QFM_SCRIPT_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    get_filename_component(_qore_qfm_binary_root "${CMAKE_BINARY_DIR}" ABSOLUTE)
    if (_QORE_QFM_PLAN)
        get_filename_component(_qore_qfm_plan
            "${_QORE_QFM_PLAN}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else ()
        set(_qore_qfm_plan "${CMAKE_CURRENT_BINARY_DIR}/.qore-qcc-managed-outputs.plan")
    endif ()
    if (_QORE_QFM_MANIFEST)
        get_filename_component(_qore_qfm_manifest
            "${_QORE_QFM_MANIFEST}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else ()
        set(_qore_qfm_manifest "${CMAKE_CURRENT_BINARY_DIR}/.qore-qcc-managed-outputs.manifest")
    endif ()

    get_property(_qore_qfm_dirs GLOBAL PROPERTY QORE_QCC_MANAGED_DIRS)
    get_property(_qore_qfm_files GLOBAL PROPERTY QORE_QCC_MANAGED_FILES)
    list(REMOVE_DUPLICATES _qore_qfm_dirs)
    list(REMOVE_DUPLICATES _qore_qfm_files)
    list(SORT _qore_qfm_dirs)
    list(SORT _qore_qfm_files)

    set(_qore_qfm_content
        "format=1\nbinary_root=${_qore_qfm_binary_root}\noutput_root=${_qore_qfm_output_root}\nscript_root=${_qore_qfm_script_root}\n")
    foreach(_qore_qfm_dir ${_qore_qfm_dirs})
        string(APPEND _qore_qfm_content "managed_dir=${_qore_qfm_dir}\n")
    endforeach()
    foreach(_qore_qfm_file ${_qore_qfm_files})
        string(APPEND _qore_qfm_content "expected_file=${_qore_qfm_file}\n")
    endforeach()
    QORE_WRITE_IF_CHANGED("${_qore_qfm_plan}" "${_qore_qfm_content}")

    QORE_QCC_HELPER_PATH(_qore_qfm_helper qore-qo-prune)
    set(_qore_qfm_command "${_qore_qfm_helper}")
    if (DEFINED QORE_EXECUTABLE AND EXISTS "${QORE_EXECUTABLE}")
        set(_qore_qfm_command
            "${QORE_EXECUTABLE}" --exec-mode=ast "${_qore_qfm_helper}")
    endif ()
    execute_process(
        COMMAND ${_qore_qfm_command} "${_qore_qfm_plan}" "${_qore_qfm_manifest}"
        RESULT_VARIABLE _qore_qfm_result
        OUTPUT_VARIABLE _qore_qfm_output
        ERROR_VARIABLE _qore_qfm_error)
    if (NOT _qore_qfm_result EQUAL 0)
        message(FATAL_ERROR
            "qore-qo-prune failed:\n${_qore_qfm_output}${_qore_qfm_error}")
    endif ()
    if (_qore_qfm_output)
        string(STRIP "${_qore_qfm_output}" _qore_qfm_output)
        message(STATUS "${_qore_qfm_output}")
    endif ()
endfunction()

function(QORE_QCC_APPEND_CONTEXT _out_var _key)
    set(_qore_qcc_context "${${_out_var}}")
    foreach(_qore_qcc_context_value ${ARGN})
        string(APPEND _qore_qcc_context "${_key}=${_qore_qcc_context_value}\n")
    endforeach()
    set(${_out_var} "${_qore_qcc_context}" PARENT_SCOPE)
endfunction()

function(QORE_QCC_LOAD_MODULE_TARGET_DEPS _out_var)
    set(_qore_qcc_load_module_target_deps)
    foreach(_qore_qcc_module ${ARGN})
        if (_qore_qcc_module MATCHES "^[A-Za-z0-9_.+-]+$")
            # The generator expression is resolved after all CMakeLists have
            # been read, so it also finds qmod targets declared after the qcc
            # consumer.  External modules simply contribute no dependency.
            list(APPEND _qore_qcc_load_module_target_deps
                "$<TARGET_NAME_IF_EXISTS:${_qore_qcc_module}-qmod>")
        endif ()
    endforeach()
    set(${_out_var} ${_qore_qcc_load_module_target_deps} PARENT_SCOPE)
endfunction()

# Set QORE_QCC_TIMINGS=ON to collect optional Python 3.7+ measurements under
# <build>/qcc-timings/<run_id>.jsonl. Each wrapper invocation writes one shard,
# one line per compiler attempt (numbered from 1), including retries. A rule
# without a compile has one line with null compiler fields. The wrapper and
# build-relative output identify the object or batch stamp. qcc_rc and rule_rc
# are shell statuses. qcc_start_ns, qcc_exit_ns and rule_end_ns are monotonic
# offsets from rule entry. wall_start_ns is Unix time in nanoseconds.
# qcc renames objects internally, so publish_ns stays null. output_ctime and
# output_mtime are Unix nanoseconds sampled after qcc exits. For a batch both
# come from the group object with the latest ctime (mtime breaks ties). Each
# field predating the attempt or missing is null. A metadata change alone can
# update ctime. The outcome is retry for a superseded attempt, failed for
# an error, observed for a fresh timestamp, or unchanged otherwise.
# Logging failures leave rule status alone.
#
# Compile a source group through one shared parse. BOOTSTRAP_AGGREGATE_OUTPUT
# and BOOTSTRAP_AGGREGATE_SYMBOL optionally emit a script aggregate during the
# initial batch build; CONTEXT and MANIFEST_INPUTS let its later standalone
# rule adopt the same manifest without reparsing.
function(QORE_QCC_COMPILE_OBJECTS _out_var)
    set(options WARNINGS_ARE_ERRORS BOOTSTRAP_AGGREGATE_NATIVE_REGISTERS)
    set(oneValueArgs GROUP OUTPUT_DIR SCRIPT_DIR INCLUDE_DIR MODULE_DIR METADATA_COMPRESSION
        STAMPS_VAR CONTENT_STAMPS_VAR COMPILE_CONTRACT_STAMPS_VAR
        AGGREGATE_CONTRACT_STAMPS_VAR
        ORDER_TARGETS_VAR CONTEXT_VAR GENERATION_MAP_VAR GENERATION_TARGET_VAR
        BOOTSTRAP_AGGREGATE_OUTPUT
        BOOTSTRAP_AGGREGATE_SYMBOL BOOTSTRAP_AGGREGATE_CONTEXT)
    set(multiValueArgs SOURCES STUBS LOAD_MODULES PARSE_DEFINES PARSE_OPTIONS
        MANIFEST_INPUTS DEPENDS BOOTSTRAP_AGGREGATE_MANIFEST_INPUTS)
    cmake_parse_arguments(_QORE_QCO "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if (NOT _QORE_QCO_GROUP)
        message(FATAL_ERROR "QORE_QCC_COMPILE_OBJECTS(${_out_var}) requires GROUP")
    endif ()
    if ((NOT _QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT
            AND _QORE_QCO_BOOTSTRAP_AGGREGATE_SYMBOL)
            OR (_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT
            AND NOT _QORE_QCO_BOOTSTRAP_AGGREGATE_SYMBOL))
        message(FATAL_ERROR
            "QORE_QCC_COMPILE_OBJECTS(${_out_var}) requires both "
            "BOOTSTRAP_AGGREGATE_OUTPUT and BOOTSTRAP_AGGREGATE_SYMBOL")
    endif ()
    string(REGEX REPLACE "[^A-Za-z0-9_]" "_" _qore_qcc_group_id "${_QORE_QCO_GROUP}")
    if (_qore_qcc_group_id MATCHES "^[0-9]")
        set(_qore_qcc_group_id "qcc_${_qore_qcc_group_id}")
    endif ()
    if ("${_qore_qcc_group_id}" STREQUAL "")
        set(_qore_qcc_group_id "qcc_group")
    endif ()
    if (NOT _QORE_QCO_OUTPUT_DIR)
        set(_QORE_QCO_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/qo/${_qore_qcc_group_id}")
    endif ()
    if (NOT _QORE_QCO_SCRIPT_DIR)
        set(_QORE_QCO_SCRIPT_DIR "${CMAKE_CURRENT_BINARY_DIR}/qo-scripts/${_qore_qcc_group_id}")
    endif ()
    if (NOT _QORE_QCO_INCLUDE_DIR)
        set(_QORE_QCO_INCLUDE_DIR "$ENV{QORE_INCLUDE_DIR}")
    endif ()
    if (NOT _QORE_QCO_MODULE_DIR)
        set(_QORE_QCO_MODULE_DIR "$ENV{QORE_MODULE_DIR}")
    endif ()

    file(MAKE_DIRECTORY "${_QORE_QCO_OUTPUT_DIR}")
    file(MAKE_DIRECTORY "${_QORE_QCO_SCRIPT_DIR}")

    QORE_GET_QCC_COMMAND(_qore_qcc_command)
    QORE_GET_QCC_DEPS(_qore_qcc_deps QCC_COMMAND "${_qore_qcc_command}")
    QORE_QCC_HELPER_PATH(_qore_qcc_incremental_helper qore-qo-incremental)
    QORE_QCC_HELPER_PATH(_qore_qcc_source_order_helper qore-qo-source-order)
    QORE_QCC_HELPER_PATH(_qore_qcc_batch_bootstrap_helper qore-qo-batch-bootstrap)
    QORE_QCC_HELPER_PATH(_qore_qcc_incremental_plan_helper qore-qo-incremental-plan)
    set(_qore_qcc_compile "'${_qore_qcc_command}'")
    set(_qore_qcc_incremental_rule "${_qore_qcc_incremental_helper}")
    set(_qore_qcc_batch_bootstrap_rule "${_qore_qcc_batch_bootstrap_helper}")
    if (QORE_QCC_TIMINGS)
        # The planner needs executable paths. Leave the helpers in place so their
        # lock re-execs and sibling lookups still use the original tools directory.
        get_filename_component(_timing_dir "${_qore_qcc_incremental_helper}" DIRECTORY)
        set(_timer "${_timing_dir}/qore-qo-timing")
        if (NOT EXISTS "${_timer}")
            QORE_QCC_HELPER_PATH(_timer qore-qo-timing)
        endif()
        set(_qore_qcc_compile "'${_timer}' compile ${_qore_qcc_compile}")
        foreach(_kind batch_bootstrap incremental)
            string(REPLACE "_" "-" _name "qore-qo-${_kind}")
            set(_rule "${_QORE_QCO_SCRIPT_DIR}/timed-${_name}")
            set(_script "#!/bin/sh\n")
            if (_kind STREQUAL "incremental")
                string(APPEND _script "export QORE_QCC_BATCH_BOOTSTRAP_HELPER='${_qore_qcc_batch_bootstrap_rule}'\n")
            endif()
            string(APPEND _script "exec '${_timer}' '${CMAKE_BINARY_DIR}' ${_name} '${_qore_qcc_${_kind}_helper}' \"\$@\"\n")
            QORE_WRITE_IF_CHANGED("${_rule}" "${_script}")
            file(CHMOD "${_rule}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
            set(_qore_qcc_${_kind}_rule "${_rule}")
        endforeach()
    endif()
    set(_qore_qcc_source_order_command ${_qore_qcc_source_order_helper})
    if (DEFINED QORE_EXECUTABLE AND EXISTS "${QORE_EXECUTABLE}")
        set(_qore_qcc_source_order_command
            ${QORE_EXECUTABLE} ${_qore_qcc_source_order_helper})
    endif ()

    set(_qore_qcc_outputs)
    set(_qore_qcc_stamps)
    set(_qore_qcc_content_stamps)
    set(_qore_qcc_compile_contract_stamps)
    set(_qore_qcc_aggregate_contract_stamps)
    set(_qore_qcc_order_targets)
    #! The group's order target: what a consumer waits for before reading objects.
    set(_qore_qcc_group_order_target "qore_qcc_${_qore_qcc_group_id}_objects")
    set(_qore_qcc_abs_sources)
    set(_qore_qcc_source_content_digests)
    set(_qore_qcc_managed_files)
    set(_qore_qcc_source_content_map_content)
    set(_qore_qcc_index 0)
    foreach(_qore_qcc_source ${_QORE_QCO_SOURCES})
        get_filename_component(_qore_qcc_abs_source "${_qore_qcc_source}" ABSOLUTE)
        get_filename_component(_qore_qcc_real_source "${_qore_qcc_abs_source}" REALPATH)
        QORE_QCC_SOURCE_ID(_qore_qcc_source_id "${_qore_qcc_real_source}")
        set(_qore_qcc_output "${_QORE_QCO_OUTPUT_DIR}/${_qore_qcc_source_id}.qo")
        set(_qore_qcc_source_content_digest
            "${_QORE_QCO_SCRIPT_DIR}/source-content/${_qore_qcc_source_id}.sha256")

        list(APPEND _qore_qcc_abs_sources "${_qore_qcc_real_source}")
        list(APPEND _qore_qcc_source_content_digests
            "${_qore_qcc_source_content_digest}")
        string(APPEND _qore_qcc_source_content_map_content
            "${_qore_qcc_real_source}\t${_qore_qcc_source_content_digest}\n")
        list(APPEND _qore_qcc_outputs "${_qore_qcc_output}")
        list(APPEND _qore_qcc_stamps "${_qore_qcc_output}.stamp")
        list(APPEND _qore_qcc_content_stamps "${_qore_qcc_output}.content.stamp")
        list(APPEND _qore_qcc_compile_contract_stamps
            "${_qore_qcc_output}.compile-contract.stamp")
        list(APPEND _qore_qcc_aggregate_contract_stamps
            "${_qore_qcc_output}.aggregate-contract.stamp")
        # The same target for every source: ORDER_TARGETS_VAR is a per-source
        # list in the caller's contract, and one entry per source keeps a caller
        # that indexes it by source working while the build tool sees one target.
        list(APPEND _qore_qcc_order_targets "${_qore_qcc_group_order_target}")
        _QORE_QCC_OBJECT_ARTIFACT_PATHS(_qore_qcc_object_artifacts
            "${_qore_qcc_output}")
        list(APPEND _qore_qcc_managed_files ${_qore_qcc_object_artifacts})
        math(EXPR _qore_qcc_index "${_qore_qcc_index} + 1")
    endforeach()

    set(_qore_qcc_source_content_map
        "${_QORE_QCO_SCRIPT_DIR}/source-content.map")
    set(_qore_qcc_source_content_stamp
        "${_QORE_QCO_SCRIPT_DIR}/source-content.stamp")
    set(_qore_qcc_source_content_target
        "qore_qcc_${_qore_qcc_group_id}_source_content")
    set(_qore_qcc_source_content_script
        "${QORE_CMAKE_DIR}/QoreWriteSourceContentDigests.cmake")
    QORE_WRITE_IF_CHANGED("${_qore_qcc_source_content_map}"
        "${_qore_qcc_source_content_map_content}")
    add_custom_command(
        OUTPUT ${_qore_qcc_source_content_stamp}
        BYPRODUCTS ${_qore_qcc_source_content_digests}
        COMMAND ${CMAKE_COMMAND}
            -DINPUT_MAP=${_qore_qcc_source_content_map}
            -DSUCCESS_STAMP=${_qore_qcc_source_content_stamp}
            -P ${_qore_qcc_source_content_script}
        DEPENDS
            ${_qore_qcc_source_content_script}
            ${_qore_qcc_source_content_map}
            ${_qore_qcc_abs_sources}
        COMMENT "Checking ${_QORE_QCO_GROUP} source content"
        VERBATIM)
    add_custom_target(${_qore_qcc_source_content_target}
        DEPENDS ${_qore_qcc_source_content_stamp})

    set(_qore_qcc_context_path "${_QORE_QCO_SCRIPT_DIR}/.qcc-context")
    set(_qore_qcc_context "format=1\nkind=qcc-object-group\ngroup=${_QORE_QCO_GROUP}\nqcc=${_qore_qcc_command}\n")
    string(APPEND _qore_qcc_context "qore_include_dir=${_QORE_QCO_INCLUDE_DIR}\n")
    string(APPEND _qore_qcc_context "qore_module_dir=${_QORE_QCO_MODULE_DIR}\n")
    string(APPEND _qore_qcc_context "metadata_compression=${_QORE_QCO_METADATA_COMPRESSION}\n")
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context qcc_dep ${_qore_qcc_deps})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context stub ${_QORE_QCO_STUBS})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context load_module ${_QORE_QCO_LOAD_MODULES})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context parse_define ${_QORE_QCO_PARSE_DEFINES})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context parse_option ${_QORE_QCO_PARSE_OPTIONS})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context input ${_qore_qcc_abs_sources})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context source_content_digest
        ${_qore_qcc_source_content_digests})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context output ${_qore_qcc_outputs})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context manifest_input ${_QORE_QCO_MANIFEST_INPUTS})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context bootstrap_aggregate_output
        ${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context bootstrap_aggregate_symbol
        ${_QORE_QCO_BOOTSTRAP_AGGREGATE_SYMBOL})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context bootstrap_aggregate_context
        ${_QORE_QCO_BOOTSTRAP_AGGREGATE_CONTEXT})
    QORE_QCC_APPEND_CONTEXT(_qore_qcc_context bootstrap_aggregate_manifest_input
        ${_QORE_QCO_BOOTSTRAP_AGGREGATE_MANIFEST_INPUTS})
    QORE_WRITE_IF_CHANGED("${_qore_qcc_context_path}" "${_qore_qcc_context}")

    set(_qore_qcc_source_symbols "${_QORE_QCO_SCRIPT_DIR}/source-symbols.manifest")

    set(_qore_qcc_manifest_input_flags)
    foreach(_qore_qcc_manifest_input
            ${_qore_qcc_context_path}
            ${_qore_qcc_source_symbols}
            ${_qore_qcc_deps}
            ${_QORE_QCO_MANIFEST_INPUTS})
        list(APPEND _qore_qcc_manifest_input_flags "--manifest-input=${_qore_qcc_manifest_input}")
    endforeach()

    set(_qore_qcc_direct_deps_prefix "QORE_QCC_DIRECT_DEPS_${_qore_qcc_group_id}")
    set(_qore_qcc_direct_deps_cmake "${_QORE_QCO_SCRIPT_DIR}/direct-deps.cmake")
    set(_qore_qcc_build_deps_prefix "QORE_QCC_BUILD_DEPS_${_qore_qcc_group_id}")
    set(_qore_qcc_build_deps_cmake "${_QORE_QCO_SCRIPT_DIR}/build-deps.cmake")

    # The strongly connected components of the required-edge graph. Each one is
    # an atomic build unit that publishes a single generation record, so the
    # records must be registered as expected managed outputs: their names encode
    # component membership, and a component that gains or loses a member has to
    # leave a prunable stale record rather than an unrecognized file.
    set(_qore_qcc_scc_prefix "QORE_QCC_SCC_${_qore_qcc_group_id}")
    set(_qore_qcc_scc_cmake "${_QORE_QCO_SCRIPT_DIR}/scc-map.cmake")

    # The dependency graph a build step schedules against, frozen by the
    # incremental planner before anything compiles.
    #
    # qcc records the compile contract of every provider a source was compiled
    # against, and qore-qo-source-order promotes those depfile entries to
    # required edges, so a compile changes the strongly connected components
    # that decide other objects' preloads, locks and publication targets. Every
    # recipe that runs while part of the group is compiling therefore reads the
    # graph from this snapshot instead of from the live depfiles.
    #
    # It is deliberately NOT set for the batch bootstrap: that target compiles
    # the whole group under the group lock and must publish against the graph
    # its own compiles produce. The planner re-freezes immediately afterwards.
    set(_qore_qcc_graph_snapshot "${_qore_qcc_context_path}.graph-snapshot.json")
    execute_process(
        COMMAND ${_qore_qcc_source_order_command}
            --cmake-plan
            ${_qore_qcc_group_id}
            ${_qore_qcc_context_path}
        ERROR_VARIABLE _qore_qcc_plan_error
        RESULT_VARIABLE _qore_qcc_plan_result
    )
    if (NOT _qore_qcc_plan_result EQUAL 0)
        message(FATAL_ERROR
            "qore-qo-source-order failed for ${_QORE_QCO_GROUP}: ${_qore_qcc_plan_error}")
    endif ()
    include("${_qore_qcc_direct_deps_cmake}")
    include("${_qore_qcc_build_deps_cmake}")
    include("${_qore_qcc_scc_cmake}")

    # Source content no longer causes a CMake configure, so keep the qcc symbol
    # provider manifest current at build time.  This target is one group-wide
    # barrier: it incrementally rescans only changed sources through the helper's
    # cache, before either the batch bootstrap or a standalone object compile can
    # consume the manifest.
    set(_qore_qcc_source_symbols_stamp
        "${_qore_qcc_source_symbols}.stamp")
    set(_qore_qcc_source_symbols_target
        "qore_qcc_${_qore_qcc_group_id}_source_symbols")
    add_custom_command(
        OUTPUT ${_qore_qcc_source_symbols_stamp}
        BYPRODUCTS
            ${_qore_qcc_source_symbols}
            ${_qore_qcc_source_symbols}.cache
        COMMAND ${_qore_qcc_source_order_command}
            --source-symbol-manifest
            ${_qore_qcc_source_symbols}
            ${_qore_qcc_context_path}
        COMMAND ${CMAKE_COMMAND} -E touch
            ${_qore_qcc_source_symbols_stamp}
        DEPENDS
            ${_qore_qcc_source_content_stamp}
            ${_qore_qcc_source_content_digests}
            ${_qore_qcc_context_path}
            ${_qore_qcc_source_order_helper}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Updating ${_QORE_QCO_GROUP} source symbol manifest"
        VERBATIM)
    add_custom_target(${_qore_qcc_source_symbols_target}
        DEPENDS ${_qore_qcc_source_symbols_stamp})
    add_dependencies(${_qore_qcc_source_symbols_target}
        ${_qore_qcc_source_content_target})

    # Source-content changes are handled by the build-time incremental planner,
    # which recomputes the live SCC graph from the current depfiles before any
    # object recipe can run. Registering every source here forced a complete
    # CMake configure after every implementation edit (25s for Qorus) and only
    # regenerated a static copy of the same graph. Source additions/removals
    # still reconfigure through the caller's CONFIGURE_DEPENDS glob or source
    # list, while helper/manifest changes retain their configure-time contract.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        ${_qore_qcc_source_order_helper}
        ${_QORE_QCO_MANIFEST_INPUTS})

    set(_qore_qcc_stub_flags)
    foreach(_qore_qcc_stub ${_QORE_QCO_STUBS})
        list(APPEND _qore_qcc_stub_flags "--stub=${_qore_qcc_stub}")
    endforeach()
    set(_qore_qcc_load_flags)
    foreach(_qore_qcc_module ${_QORE_QCO_LOAD_MODULES})
        list(APPEND _qore_qcc_load_flags -l ${_qore_qcc_module})
    endforeach()
    QORE_QCC_LOAD_MODULE_TARGET_DEPS(_qore_qcc_load_module_target_deps
        ${_QORE_QCO_LOAD_MODULES})
    set(_qore_qcc_define_flags)
    foreach(_qore_qcc_define ${_QORE_QCO_PARSE_DEFINES})
        list(APPEND _qore_qcc_define_flags "--define=${_qore_qcc_define}")
    endforeach()
    set(_qore_qcc_parse_option_flags)
    foreach(_qore_qcc_parse_option ${_QORE_QCO_PARSE_OPTIONS})
        list(APPEND _qore_qcc_parse_option_flags "--parse-option=${_qore_qcc_parse_option}")
    endforeach()
    set(_qore_qcc_source_symbol_flags "--source-symbol-manifest=${_qore_qcc_source_symbols}")
    set(_qore_qcc_metadata_compression_flags)
    if (_QORE_QCO_METADATA_COMPRESSION)
        list(APPEND _qore_qcc_metadata_compression_flags
            "--aot-metadata-compression=${_QORE_QCO_METADATA_COMPRESSION}")
    endif ()
    set(_qore_qcc_warning_flags)
    if (_QORE_QCO_WARNINGS_ARE_ERRORS)
        list(APPEND _qore_qcc_warning_flags --warnings-are-errors)
    endif ()
    set(_qore_qcc_bootstrap_aggregate_flags)
    set(_qore_qcc_bootstrap_aggregate_dir "${_QORE_QCO_OUTPUT_DIR}")
    if (_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT)
        list(APPEND _qore_qcc_bootstrap_aggregate_flags
            "--batch-script-aggregate=${_QORE_QCO_BOOTSTRAP_AGGREGATE_SYMBOL}"
            "--batch-script-aggregate-output=${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}"
            "--write-status-json=${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.status.json"
            "--success-stamp=${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.stamp"
            "--content-stamp=${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.content.stamp"
            "--write-manifest=${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.script-aggregate.manifest.json")
        if (_QORE_QCO_BOOTSTRAP_AGGREGATE_NATIVE_REGISTERS)
            list(APPEND _qore_qcc_bootstrap_aggregate_flags
                --script-aggregate-native-registers)
        endif ()
        foreach(_qore_qcc_aggregate_manifest_input
                ${_QORE_QCO_BOOTSTRAP_AGGREGATE_CONTEXT}
                ${_qore_qcc_deps}
                ${_QORE_QCO_BOOTSTRAP_AGGREGATE_MANIFEST_INPUTS})
            list(APPEND _qore_qcc_bootstrap_aggregate_flags
                "--batch-script-aggregate-manifest-input=${_qore_qcc_aggregate_manifest_input}")
        endforeach()
        get_filename_component(_qore_qcc_bootstrap_aggregate_dir
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}" DIRECTORY)
        if (NOT _qore_qcc_bootstrap_aggregate_dir)
            set(_qore_qcc_bootstrap_aggregate_dir
                "${CMAKE_CURRENT_BINARY_DIR}")
        endif ()
    endif ()

    set(_qore_qcc_single_script "${_QORE_QCO_SCRIPT_DIR}/qcc-single.sh")
    set(_qore_qcc_single_cmd "#!/bin/sh\nset -e\nsrc=$1\nout=$2\npreload_dir=$3\nif [ -z \"$preload_dir\" ]; then\n    preload_dir='${_QORE_QCO_OUTPUT_DIR}'\nfi\nextra_parse_define_file=\${QORE_QCC_SOURCE_PARSE_DEFINE_FILE:-}\nmanifest_input_file=\${QORE_QCC_SOURCE_MANIFEST_INPUT_FILE:-}\nset --\nif [ -n \"$extra_parse_define_file\" ] && [ -f \"$extra_parse_define_file\" ]; then\n    set -- \"$@\" \"--manifest-input=$extra_parse_define_file\"\n    while IFS= read -r def; do\n        [ -n \"$def\" ] || continue\n        set -- \"$@\" \"--define=$def\"\n    done < \"$extra_parse_define_file\"\nfi\nif [ -n \"$manifest_input_file\" ] && [ -f \"$manifest_input_file\" ]; then\n    while IFS= read -r dep; do\n        [ -n \"$dep\" ] || continue\n        set -- \"$@\" \"--manifest-input=$dep\"\n    done < \"$manifest_input_file\"\nfi\nQORE_INCLUDE_DIR='${_QORE_QCO_INCLUDE_DIR}' QORE_MODULE_DIR='${_QORE_QCO_MODULE_DIR}' ${_qore_qcc_compile}")
    foreach(_qore_qcc_arg
            ${_qore_qcc_warning_flags}
            ${_qore_qcc_stub_flags}
            ${_qore_qcc_load_flags}
            ${_qore_qcc_define_flags}
            ${_qore_qcc_parse_option_flags}
            ${_qore_qcc_source_symbol_flags}
            ${_qore_qcc_metadata_compression_flags}
            ${_qore_qcc_manifest_input_flags})
        set(_qore_qcc_single_cmd "${_qore_qcc_single_cmd} '${_qore_qcc_arg}'")
    endforeach()
    set(_qore_qcc_single_cmd "${_qore_qcc_single_cmd} -c -L \"$preload_dir\" --manifest-skip-qo-library-inputs \"$@\" --depfile=\"$out.d\" --depfile-target=\"$out.stamp\" --depfile-compile-contract-stamps --depfile-declaration-contract-stamps --depfile-source-content-map='${_qore_qcc_source_content_map}' --write-index-json=\"$out.idx.json\" --write-status-json=\"$out.status.json\" --success-stamp=\"$out.stamp\" --content-stamp=\"$out.content.stamp\" --compile-contract-stamp=\"$out.compile-contract.stamp\" --aggregate-contract-stamp=\"$out.aggregate-contract.stamp\" --declaration-contract-stamp=\"$out.declaration-contract.stamp\" --body-contract-stamp=\"$out.body-contract.stamp\" --write-manifest=\"$out.source.manifest.json\" --skip-if-manifest-current -o \"$out\" \"$src\"\n")
    QORE_WRITE_IF_CHANGED("${_qore_qcc_single_script}" "${_qore_qcc_single_cmd}")

    list(LENGTH _qore_qcc_abs_sources _qore_qcc_count)
    if (_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT
            AND _qore_qcc_count LESS 2)
        message(FATAL_ERROR
            "QORE_QCC_COMPILE_OBJECTS(${_out_var}) bootstrap aggregate "
            "requires at least two sources")
    endif ()
    set(_qore_qcc_bootstrap_stamp)
    set(_qore_qcc_bootstrap_target)
    set(_qore_qcc_external_inputs_stamp)
    set(_qore_qcc_subset_script)
    # CMake 3.28+ can tell Unix Makefiles that these recipes are jobserver
    # clients. This is essential with older GNU make (including Apple's 3.81),
    # whose pipe descriptors are closed for ordinary recipes. GNU make 4.4's
    # named-FIFO jobserver works without it, but marking the recipes is harmless
    # and gives both protocols the same bounded parallelism.
    set(_qore_qcc_job_server_args)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28
            AND CMAKE_GENERATOR MATCHES "Makefiles")
        set(_qore_qcc_job_server_args JOB_SERVER_AWARE TRUE)
    endif ()
    if (_qore_qcc_count GREATER 1)
        # Both group-level build stamps live in the OBJECT tree, beside the
        # generation records whose currency they assert -- not in the script
        # directory, which holds configure output.  A stamp that outlives the
        # artifacts it describes is a lie the build tool believes: with these in
        # the script directory, `rm -rf <OUTPUT_DIR>` removed every published
        # generation and left the plan stamp asserting they were current, so the
        # build tool had no reason to reach the coordinator and every reason to
        # run the object recipes behind it.  Recovering from that took a wipe of
        # both trees and a `cmake` re-run, neither of which the resulting error
        # named.  Keeping the assertion in the tree it is about makes removing the
        # object directory a complete invalidation by construction.
        set(_qore_qcc_bootstrap_stamp
            "${${_qore_qcc_scc_prefix}_GENERATION_DIR}/.qcc-batch-bootstrap.stamp")
        set(_qore_qcc_bootstrap_target "qore_qcc_${_qore_qcc_group_id}_batch_bootstrap")
        # Every build input from outside the group that any member recorded: the
        # toolchain, loaded modules, stubs and includes.  The coordinator rewrites
        # the depfile when that set changes, and a move in any of them reaches the
        # bootstrap below, whose currency check compares them against every
        # member's stamp and hands the stale components to the coordinator.
        #
        # This replaces a DEPFILE on every object recipe.  Behind the coordinator
        # those depfiles decided nothing -- a recipe checks only group sources, so
        # one that ran because a module moved found its component current -- and
        # with the Makefile generators before CMake 4.0 they cost a great deal:
        # each rewritten depfile is APPENDED to the target's consolidated
        # dependencies rather than replacing its previous entry, and every target
        # that consumes the object stamps carries its own copy.  On an 895-source
        # group that reached 1.7 GB per target and 50 seconds of CMake dependency
        # scanning in every incremental build.  One depfile that changes only when
        # the set of external inputs changes has neither cost.
        set(_qore_qcc_external_inputs_stamp
            "${${_qore_qcc_scc_prefix}_GENERATION_DIR}/.qcc-external-inputs.stamp")
        # the group's incremental plan rewrites the depfile (qore#7189)
        _QORE_DEPFILE_REWRITTEN_ELSEWHERE_DEPENDS(_qore_qcc_external_inputs_depends
            "${_qore_qcc_external_inputs_stamp}.d" "${_qore_qcc_external_inputs_stamp}")
        add_custom_command(OUTPUT ${_qore_qcc_external_inputs_stamp}
            COMMAND ${CMAKE_COMMAND} -E make_directory
                ${${_qore_qcc_scc_prefix}_GENERATION_DIR}
            COMMAND ${CMAKE_COMMAND} -E touch ${_qore_qcc_external_inputs_stamp}
            DEPENDS ${_qore_qcc_external_inputs_depends}
            DEPFILE ${_qore_qcc_external_inputs_stamp}.d
            COMMENT "Checking ${_QORE_QCO_GROUP} build inputs from outside the group"
            VERBATIM)
        set(_qore_qcc_batch_script "${_QORE_QCO_SCRIPT_DIR}/qcc-batch.sh")
        set(_qore_qcc_batch_cmd "#!/bin/sh\nset -e\nQORE_INCLUDE_DIR='${_QORE_QCO_INCLUDE_DIR}' QORE_MODULE_DIR='${_QORE_QCO_MODULE_DIR}' exec ${_qore_qcc_compile}")
        foreach(_qore_qcc_arg
                ${_qore_qcc_warning_flags}
                ${_qore_qcc_stub_flags}
                ${_qore_qcc_load_flags}
                ${_qore_qcc_define_flags}
                ${_qore_qcc_parse_option_flags}
                ${_qore_qcc_source_symbol_flags}
                ${_qore_qcc_metadata_compression_flags}
                ${_qore_qcc_manifest_input_flags})
            set(_qore_qcc_batch_cmd "${_qore_qcc_batch_cmd} '${_qore_qcc_arg}'")
        endforeach()
        set(_qore_qcc_batch_cmd "${_qore_qcc_batch_cmd} -c")
        foreach(_qore_qcc_arg ${_qore_qcc_bootstrap_aggregate_flags})
            set(_qore_qcc_batch_cmd "${_qore_qcc_batch_cmd} '${_qore_qcc_arg}'")
        endforeach()
        set(_qore_qcc_batch_cmd "${_qore_qcc_batch_cmd} --batch-build-sidecars --depfile-compile-contract-stamps --depfile-declaration-contract-stamps --depfile-source-content-map='${_qore_qcc_source_content_map}' --output-dir='${_QORE_QCO_OUTPUT_DIR}' --depfile-dir='${_QORE_QCO_OUTPUT_DIR}' --depfile='${_qore_qcc_bootstrap_stamp}.d' --depfile-target='${_qore_qcc_bootstrap_stamp}'")
        foreach(_qore_qcc_source ${_qore_qcc_abs_sources})
            set(_qore_qcc_batch_cmd "${_qore_qcc_batch_cmd} '${_qore_qcc_source}'")
        endforeach()
        string(APPEND _qore_qcc_batch_cmd "\n")
        QORE_WRITE_IF_CHANGED("${_qore_qcc_batch_script}" "${_qore_qcc_batch_cmd}")

        # One shared parse over PART of the group: the sources named on the
        # command line are compiled together, and the members the caller did not
        # name are preloaded from the object directory as sibling `.qo` decls.
        #
        # Without this the only shared parse a build could run was the whole
        # group, and the coordinator had to choose between compiling components
        # one at a time and reparsing every source in the group.  For a group
        # whose components are mostly singletons that made one edit to a member
        # of a 35-source component -- or to a source with a handful of consumers
        # -- reparse hundreds of sources that were already current.
        #
        # It deliberately writes no group-level artifacts: the batch stamp
        # depfile and the bootstrap aggregate describe the WHOLE group, and a
        # partial parse cannot honestly rewrite either.
        set(_qore_qcc_subset_script "${_QORE_QCO_SCRIPT_DIR}/qcc-subset.sh")
        set(_qore_qcc_subset_cmd "#!/bin/sh\nset -e\npreload_dir=$1\nshift\nQORE_INCLUDE_DIR='${_QORE_QCO_INCLUDE_DIR}' QORE_MODULE_DIR='${_QORE_QCO_MODULE_DIR}' exec ${_qore_qcc_compile}")
        foreach(_qore_qcc_arg
                ${_qore_qcc_warning_flags}
                ${_qore_qcc_stub_flags}
                ${_qore_qcc_load_flags}
                ${_qore_qcc_define_flags}
                ${_qore_qcc_parse_option_flags}
                ${_qore_qcc_source_symbol_flags}
                ${_qore_qcc_metadata_compression_flags}
                ${_qore_qcc_manifest_input_flags})
            set(_qore_qcc_subset_cmd "${_qore_qcc_subset_cmd} '${_qore_qcc_arg}'")
        endforeach()
        set(_qore_qcc_subset_cmd "${_qore_qcc_subset_cmd} -c -L \"$preload_dir\" --batch-build-sidecars --depfile-compile-contract-stamps --depfile-declaration-contract-stamps --depfile-source-content-map='${_qore_qcc_source_content_map}' --output-dir='${_QORE_QCO_OUTPUT_DIR}' --depfile-dir='${_QORE_QCO_OUTPUT_DIR}' \"$@\"\n")
        QORE_WRITE_IF_CHANGED("${_qore_qcc_subset_script}" "${_qore_qcc_subset_cmd}")

        # the group's incremental plan rewrites the depfile too, in its shared-parse batch (qore#7189)
        _QORE_DEPFILE_REWRITTEN_ELSEWHERE_DEPENDS(_qore_qcc_bootstrap_depfile_depends
            "${_qore_qcc_bootstrap_stamp}.d" "${_qore_qcc_bootstrap_stamp}")
        # with Ninja, the helper dates the depfile that its batch writes back to the stamp it touched before, so that
        # the stamp's own run does not make the next build run it again (see the function above)
        set(_qore_qcc_bootstrap_date_back)
        if (CMAKE_GENERATOR MATCHES "Ninja")
            set(_qore_qcc_bootstrap_date_back "QORE_QCC_DEPFILE_DATE_BACK=1")
        endif ()
        add_custom_command(OUTPUT ${_qore_qcc_bootstrap_stamp}
            # Dates the group's last whole-group publication for the frozen
            # dependency graph.  It cannot be the stamp above: that one is also
            # the build tool's ordering token, so this recipe touches it even
            # when it publishes nothing.
            BYPRODUCTS ${_qore_qcc_bootstrap_stamp}.publication
            COMMAND ${CMAKE_COMMAND} -E make_directory ${_QORE_QCO_OUTPUT_DIR}
            COMMAND ${CMAKE_COMMAND} -E make_directory
                ${_qore_qcc_bootstrap_aggregate_dir}
            COMMAND ${CMAKE_COMMAND} -E env
                "QORE_QCC_QORE_EXECUTABLE=${QORE_EXECUTABLE}"
                ${_qore_qcc_bootstrap_date_back}
                ${_qore_qcc_batch_bootstrap_rule}
                    ${_qore_qcc_context_path}
                    ${_qore_qcc_bootstrap_stamp}
                    ${_qore_qcc_batch_script}
                    ${_qore_qcc_source_order_helper}
            DEPENDS
                ${_qore_qcc_batch_script}
                ${_qore_qcc_context_path}
                ${_qore_qcc_source_symbols}
                ${_qore_qcc_external_inputs_stamp}
                ${_QORE_QCO_STUBS}
                ${_QORE_QCO_DEPENDS}
                ${_qore_qcc_load_module_target_deps}
                ${_qore_qcc_deps}
                ${_qore_qcc_batch_bootstrap_helper}
                ${_qore_qcc_source_order_helper}
                ${_QORE_QCO_MANIFEST_INPUTS}
                ${_QORE_QCO_BOOTSTRAP_AGGREGATE_CONTEXT}
                ${_QORE_QCO_BOOTSTRAP_AGGREGATE_MANIFEST_INPUTS}
                ${_qore_qcc_bootstrap_depfile_depends}
            DEPFILE ${_qore_qcc_bootstrap_stamp}.d
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            COMMENT "qcc -c: batch bootstrapping ${_QORE_QCO_GROUP} (${_qore_qcc_count} sources)"
            ${_qore_qcc_job_server_args}
            VERBATIM)
        add_custom_target(${_qore_qcc_bootstrap_target}
            DEPENDS ${_qore_qcc_bootstrap_stamp})
        add_dependencies(${_qore_qcc_bootstrap_target}
            ${_qore_qcc_source_content_target}
            ${_qore_qcc_source_symbols_target})
    endif ()

    # Decide how to rebuild the group before any per-object recipe occupies a
    # build-tool worker. Without this barrier a broad semantic invalidation
    # starts one recursive helper per object; each traverses the same component
    # closure and then sleeps behind the same locks, exhausting GNU Make's
    # jobserver while only one or two qcc processes do useful work. The planner
    # keeps small invalidations on the standalone path and sends a broad stale
    # closure through one shared parse with parallel LLVM emission.
    set(_qore_qcc_incremental_plan_stamp)
    set(_qore_qcc_incremental_plan_target)
    if (_qore_qcc_count GREATER 1)
        # In the object tree with the batch stamp above, for the same reason.
        set(_qore_qcc_incremental_plan_stamp
            "${${_qore_qcc_scc_prefix}_GENERATION_DIR}/.qcc-incremental-plan.stamp")
        set(_qore_qcc_incremental_plan_target
            "qore_qcc_${_qore_qcc_group_id}_incremental_plan")
        add_custom_command(
            OUTPUT ${_qore_qcc_incremental_plan_stamp}
            BYPRODUCTS ${_qore_qcc_graph_snapshot}
            COMMAND ${CMAKE_COMMAND} -E env
                "QORE_QCC_QORE_EXECUTABLE=${QORE_EXECUTABLE}"
                "QORE_QCC_GRAPH_SNAPSHOT=${_qore_qcc_graph_snapshot}"
                "QORE_QCC_SUBSET_SCRIPT=${_qore_qcc_subset_script}"
                "QORE_QCC_EXTERNAL_INPUTS_STAMP=${_qore_qcc_external_inputs_stamp}"
                "QORE_QCC_PLAN_TOOL=${_qore_qcc_command}"
                ${_qore_qcc_incremental_plan_helper}
                    ${_qore_qcc_context_path}
                    ${_qore_qcc_incremental_plan_stamp}
                    ${_qore_qcc_bootstrap_stamp}
                    ${_qore_qcc_batch_script}
                    ${_qore_qcc_single_script}
                    ${_qore_qcc_source_order_helper}
                    ${_qore_qcc_incremental_rule}
                    ${_qore_qcc_batch_bootstrap_rule}
            DEPENDS
                ${_qore_qcc_source_content_stamp}
                ${_qore_qcc_source_content_digests}
                ${_qore_qcc_bootstrap_stamp}
                ${_qore_qcc_context_path}
                ${_qore_qcc_batch_script}
                ${_qore_qcc_subset_script}
                ${_qore_qcc_single_script}
                ${_qore_qcc_incremental_plan_helper}
                ${_qore_qcc_incremental_helper}
                ${_qore_qcc_source_order_helper}
                ${_qore_qcc_batch_bootstrap_helper}
                # Everything an object recipe treats as a build input, so that
                # the planner is reached whenever any of them moves. Without
                # these the planner could conclude that nothing is stale while
                # the object recipes behind it each concluded otherwise, and
                # then compile concurrently -- which is the very fan-out the
                # planner exists to replace.
                ${_QORE_QCO_STUBS}
                ${_QORE_QCO_DEPENDS}
                ${_qore_qcc_load_module_target_deps}
                ${_qore_qcc_deps}
                ${_QORE_QCO_MANIFEST_INPUTS}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            COMMENT "Planning ${_QORE_QCO_GROUP} incremental qcc build"
            ${_qore_qcc_job_server_args}
            VERBATIM)
        add_custom_target(${_qore_qcc_incremental_plan_target}
            DEPENDS ${_qore_qcc_incremental_plan_stamp})
        add_dependencies(${_qore_qcc_incremental_plan_target}
            ${_qore_qcc_source_content_target}
            ${_qore_qcc_bootstrap_target})
    endif ()

    if (_qore_qcc_count GREATER 0)
        math(EXPR _qore_qcc_last "${_qore_qcc_count} - 1")
        # One order target for the whole group, not one per source.
        #
        # The per-source targets predate the coordinator.  They gave the build
        # tool the condensation DAG so object recipes could be ordered against
        # each other, which cost one custom target per source and one dependency
        # edge per condensation edge: a 868-source group emitted 868 targets and
        # some 16,000 edges, and a 1,511-source project spent 12 seconds of make
        # bookkeeping deciding to build ONE of them and 46 seconds on a no-op
        # build -- before any recipe ran.
        #
        # The coordinator makes that ordering redundant: it plans the whole group
        # once, compiles every stale component in dependency order, and only then
        # lets the object recipes run.  What still has to hold is that the
        # coordinator is reached first, and one target expresses that just as well
        # as 868 did.
        add_custom_target(${_qore_qcc_group_order_target}
            DEPENDS ${_qore_qcc_stamps})
        add_dependencies(${_qore_qcc_group_order_target}
            ${_qore_qcc_source_content_target}
            ${_qore_qcc_source_symbols_target})
        if (_qore_qcc_bootstrap_target)
            add_dependencies(${_qore_qcc_group_order_target}
                ${_qore_qcc_bootstrap_target})
        endif ()
        if (_qore_qcc_incremental_plan_target)
            add_dependencies(${_qore_qcc_group_order_target}
                ${_qore_qcc_incremental_plan_target})
        endif ()

        # A group with a coordinator tracks what its members read from outside the
        # group through one depfile (see the external-input stamp above); only a
        # single-source group, which has no coordinator, gives its one recipe the
        # depfile qcc writes.
        set(_qore_qcc_object_depfile_args)
        foreach(_qore_qcc_idx RANGE 0 ${_qore_qcc_last})
            list(GET _qore_qcc_abs_sources ${_qore_qcc_idx} _qore_qcc_source)
            list(GET _qore_qcc_source_content_digests ${_qore_qcc_idx}
                _qore_qcc_source_content_digest)
            list(GET _qore_qcc_outputs ${_qore_qcc_idx} _qore_qcc_output)
            set(_qore_qcc_stamp "${_qore_qcc_output}.stamp")
            if (NOT _qore_qcc_external_inputs_stamp)
                set(_qore_qcc_object_depfile_args DEPFILE ${_qore_qcc_output}.d)
            endif ()
            set(_qore_qcc_direct_deps_var "${_qore_qcc_direct_deps_prefix}_${_qore_qcc_idx}")
            set(_qore_qcc_direct_deps ${${_qore_qcc_direct_deps_var}})
            set(_qore_qcc_direct_dep_compile_contract_stamps)
            set(_qore_qcc_direct_dep_source_content_digests)
            foreach(_qore_qcc_direct_dep ${_qore_qcc_direct_deps})
                list(APPEND _qore_qcc_direct_dep_compile_contract_stamps
                    "${_qore_qcc_direct_dep}.compile-contract.stamp")
                list(FIND _qore_qcc_outputs "${_qore_qcc_direct_dep}" _qore_qcc_direct_dep_idx)
                if (NOT _qore_qcc_direct_dep_idx EQUAL -1)
                    list(GET _qore_qcc_source_content_digests
                        ${_qore_qcc_direct_dep_idx}
                        _qore_qcc_direct_dep_source_content_digest)
                    list(APPEND _qore_qcc_direct_dep_source_content_digests
                        ${_qore_qcc_direct_dep_source_content_digest})
                endif ()
            endforeach()
            # Ninja decides which edges are dirty when the build starts, so the aggregate contract, which the build
            # rewrites (qcc writes it with the object, and the coordinator, which runs before this recipe, when it
            # compiles a stale component), is this recipe's byproduct there: Ninja checks it again when the recipe
            # has run (restat), and a script aggregate that depends on it runs when it changed and only then.  A
            # Makefile generator checks a prerequisite when it reaches it, after this recipe, and gets the rule
            # without a prerequisite below instead.  Only the script aggregates read this contract; the compile and
            # declaration contracts, which the members of the group read, keep their rules with each generator: the
            # coordinator compiles the consumers of a changed contract itself, and as byproducts they would make the
            # recipes of a cyclic component depend on each other (qore#8175).
            set(_qore_qcc_aggregate_contract_byproduct)
            if (CMAKE_GENERATOR MATCHES "Ninja")
                set(_qore_qcc_aggregate_contract_byproduct ${_qore_qcc_output}.aggregate-contract.stamp)
            endif ()
            add_custom_command(OUTPUT ${_qore_qcc_stamp}
                BYPRODUCTS
                    ${_qore_qcc_output}
                    ${_qore_qcc_output}.d
                    ${_qore_qcc_output}.idx.json
                    ${_qore_qcc_output}.status.json
                    ${_qore_qcc_output}.content.stamp
                    ${_qore_qcc_output}.source.manifest.json
                    ${_qore_qcc_output}.source-parse-defines
                    ${_qore_qcc_aggregate_contract_byproduct}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_QORE_QCO_OUTPUT_DIR}
                COMMAND ${CMAKE_COMMAND} -E env
                    "QORE_QCC_BATCH_BOOTSTRAP_STAMP=${_qore_qcc_bootstrap_stamp}"
                    "QORE_QCC_SUBSET_SCRIPT=${_qore_qcc_subset_script}"
                    "QORE_QCC_PREREQUISITES_ORDERED=1"
                    "QORE_QCC_QORE_EXECUTABLE=${QORE_EXECUTABLE}"
                    "QORE_QCC_GRAPH_SNAPSHOT=${_qore_qcc_graph_snapshot}"
                    "QORE_QCC_PLAN_TOOL=${_qore_qcc_command}"
                    ${_qore_qcc_incremental_rule}
                        ${_qore_qcc_output}
                        ${_qore_qcc_source}
                        ${_qore_qcc_single_script}
                DEPENDS
                    # Every target that consumes an object stamp must reach
                    # the coordinator before this recipe. CMake duplicates
                    # custom commands into independent consuming targets;
                    # ordering only the exported group target leaves direct
                    # stamp consumers free to compile alongside the planner.
                    ${_qore_qcc_incremental_plan_target}
                    ${_qore_qcc_source_content_digest}
                    ${_qore_qcc_source_content_map}
                    ${_qore_qcc_source_symbols}
                    ${_qore_qcc_single_script}
                    ${_qore_qcc_context_path}
                    ${_qore_qcc_bootstrap_stamp}
                    ${_QORE_QCO_STUBS}
                    ${_QORE_QCO_DEPENDS}
                    ${_qore_qcc_load_module_target_deps}
                    ${_qore_qcc_deps}
                    ${_qore_qcc_direct_dep_source_content_digests}
                    ${_qore_qcc_direct_dep_compile_contract_stamps}
                    ${_qore_qcc_incremental_helper}
                    ${_qore_qcc_source_order_helper}
                    ${_QORE_QCO_MANIFEST_INPUTS}
                ${_qore_qcc_object_depfile_args}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "qcc -c: compiling ${_QORE_QCO_GROUP} ${_qore_qcc_source} (.qo)"
                ${_qore_qcc_job_server_args}
                VERBATIM)
            # qcc writes this content-preserving file with the main success
            # stamp. Give Make generators a rule without a timestamp
            # prerequisite. Provider sources trigger the consumer wrapper,
            # which synchronously updates providers before checking the
            # contract; tying this rule to the provider stamp would make GNU
            # Make rebuild callers after a comment-only edit.
            add_custom_command(
                OUTPUT ${_qore_qcc_output}.compile-contract.stamp
                COMMAND ${CMAKE_COMMAND} -E true
                VERBATIM)
            # This content-preserving contract is the aggregate's semantic
            # dependency. Like the compile contract above, it must not inherit
            # the always-touched object success stamp as a timestamp input.
            if (NOT _qore_qcc_aggregate_contract_byproduct)
                add_custom_command(
                    OUTPUT ${_qore_qcc_output}.aggregate-contract.stamp
                    COMMAND ${CMAKE_COMMAND} -E true
                    VERBATIM)
            endif ()
            # The declaration contract consumers depend on, the same way.
            add_custom_command(
                OUTPUT ${_qore_qcc_output}.declaration-contract.stamp
                COMMAND ${CMAKE_COMMAND} -E true
                VERBATIM)
        endforeach()
    endif ()

    # The object set's single published identity. Consumers take the map as a qcc
    # manifest input, so a consumer may skip only while its own manifest names
    # the same completed component generations; sampling member sidecars one at a
    # time cannot express that, because the members of one component are
    # published together and no per-member file says which generation it belongs
    # to. The map is content-preserving and the stamp is always touched, which is
    # what keeps an unchanged generation from relinking.
    set(_qore_qcc_generation_map "${_QORE_QCO_SCRIPT_DIR}/.qcc-generation.map")
    set(_qore_qcc_generation_stamp "${_QORE_QCO_SCRIPT_DIR}/.qcc-generation.stamp")
    set(_qore_qcc_generation_target "qore_qcc_${_qore_qcc_group_id}_generation")
    add_custom_command(
        OUTPUT ${_qore_qcc_generation_stamp}
        BYPRODUCTS ${_qore_qcc_generation_map}
        COMMAND ${CMAKE_COMMAND} -E env
            "QORE_QCC_QORE_EXECUTABLE=${QORE_EXECUTABLE}"
            "QORE_QCC_GRAPH_SNAPSHOT=${_qore_qcc_graph_snapshot}"
            ${_qore_qcc_source_order_command}
                --scc-generation-map ${_qore_qcc_generation_map}
                ${_qore_qcc_context_path}
        COMMAND ${CMAKE_COMMAND} -E touch ${_qore_qcc_generation_stamp}
        DEPENDS
            ${_qore_qcc_stamps}
            ${_qore_qcc_context_path}
            ${_qore_qcc_source_order_helper}
        COMMENT "Recording ${_QORE_QCO_GROUP} object generations"
        VERBATIM)
    add_custom_target(${_qore_qcc_generation_target}
        DEPENDS ${_qore_qcc_generation_stamp})
    if (CMAKE_GENERATOR MATCHES "Makefiles")
        _QORE_QCC_RESET_COMPILER_DEPENDS(
            ${_qore_qcc_source_content_target}
            ${_qore_qcc_source_symbols_target}
            ${_qore_qcc_bootstrap_target}
            ${_qore_qcc_incremental_plan_target}
            ${_qore_qcc_group_order_target}
            ${_qore_qcc_generation_target})
    endif ()
    # Multi-source groups are already brought to one coherent generation by
    # the planner.  Depending on every per-object convenience target here makes
    # large consumers traverse hundreds of recursive Make targets even when
    # nothing changed.  The generation stamp still has file dependencies on
    # every object stamp above, so missing/corrupt partial output is recovered;
    # the planner is the one target-level ordering barrier needed before those
    # file dependencies are examined.  Keep the per-object dependency for a
    # single-source group, which has no planner.
    if (_qore_qcc_incremental_plan_target)
        add_dependencies(${_qore_qcc_generation_target}
            ${_qore_qcc_incremental_plan_target})
    elseif (_qore_qcc_count GREATER 0)
        add_dependencies(${_qore_qcc_generation_target}
            ${_qore_qcc_group_order_target})
    endif ()

    set_source_files_properties(${_qore_qcc_outputs}
        PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set_source_files_properties(${_qore_qcc_stamps} ${_qore_qcc_content_stamps}
        ${_qore_qcc_compile_contract_stamps}
        ${_qore_qcc_aggregate_contract_stamps}
        PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)

    list(APPEND _qore_qcc_managed_files
        "${_qore_qcc_context_path}"
        "${_qore_qcc_context_path}.source-order-v2.json"
        "${_qore_qcc_graph_snapshot}"
        "${_qore_qcc_source_content_map}"
        "${_qore_qcc_source_content_stamp}"
        ${_qore_qcc_source_content_digests}
        "${_qore_qcc_source_symbols}"
        "${_qore_qcc_source_symbols}.cache"
        "${_qore_qcc_source_symbols_stamp}"
        "${_qore_qcc_direct_deps_cmake}"
        "${_qore_qcc_build_deps_cmake}"
        "${_qore_qcc_scc_cmake}"
        "${_qore_qcc_single_script}"
        "${_qore_qcc_generation_map}"
        "${_qore_qcc_generation_stamp}"
        ${${_qore_qcc_scc_prefix}_RECORDS})
    _QORE_QCC_REGISTER_MANAGED_DIRS("${${_qore_qcc_scc_prefix}_GENERATION_DIR}")
    if (_qore_qcc_batch_script)
        list(APPEND _qore_qcc_managed_files
            "${_qore_qcc_batch_script}"
            "${_qore_qcc_subset_script}"
            "${_qore_qcc_bootstrap_stamp}"
            "${_qore_qcc_bootstrap_stamp}.d"
            "${_qore_qcc_bootstrap_stamp}.d.inputs"
            # Dates the group's last shared parse for the frozen dependency
            # graph; see the batch bootstrap helper.
            "${_qore_qcc_bootstrap_stamp}.publication"
            "${_qore_qcc_external_inputs_stamp}"
            "${_qore_qcc_external_inputs_stamp}.d")
    endif ()
    if (_qore_qcc_incremental_plan_stamp)
        list(APPEND _qore_qcc_managed_files
            "${_qore_qcc_incremental_plan_stamp}")
    endif ()
    _QORE_QCC_REGISTER_MANAGED_DIRS(
        "${_QORE_QCO_OUTPUT_DIR}"
        "${_QORE_QCO_SCRIPT_DIR}"
        "${_QORE_QCO_SCRIPT_DIR}/source-content")
    if (_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT)
        get_filename_component(_qore_qcc_bootstrap_output_dir
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}" DIRECTORY)
        _QORE_QCC_REGISTER_MANAGED_DIRS("${_qore_qcc_bootstrap_output_dir}")
        list(APPEND _qore_qcc_managed_files
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}"
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.status.json"
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.stamp"
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.content.stamp"
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_OUTPUT}.script-aggregate.manifest.json"
            "${_QORE_QCO_BOOTSTRAP_AGGREGATE_CONTEXT}")
    endif ()
    _QORE_QCC_REGISTER_MANAGED_FILES(${_qore_qcc_managed_files})

    set(${_out_var} ${_qore_qcc_outputs} PARENT_SCOPE)
    if (_QORE_QCO_STAMPS_VAR)
        set(${_QORE_QCO_STAMPS_VAR} ${_qore_qcc_stamps} PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_CONTENT_STAMPS_VAR)
        set(${_QORE_QCO_CONTENT_STAMPS_VAR} ${_qore_qcc_content_stamps} PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_COMPILE_CONTRACT_STAMPS_VAR)
        set(${_QORE_QCO_COMPILE_CONTRACT_STAMPS_VAR}
            ${_qore_qcc_compile_contract_stamps} PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_AGGREGATE_CONTRACT_STAMPS_VAR)
        set(${_QORE_QCO_AGGREGATE_CONTRACT_STAMPS_VAR}
            ${_qore_qcc_aggregate_contract_stamps} PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_ORDER_TARGETS_VAR)
        set(${_QORE_QCO_ORDER_TARGETS_VAR} ${_qore_qcc_order_targets} PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_CONTEXT_VAR)
        set(${_QORE_QCO_CONTEXT_VAR} "${_qore_qcc_context_path}" PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_GENERATION_MAP_VAR)
        set(${_QORE_QCO_GENERATION_MAP_VAR} "${_qore_qcc_generation_map}" PARENT_SCOPE)
    endif ()
    if (_QORE_QCO_GENERATION_TARGET_VAR)
        set(${_QORE_QCO_GENERATION_TARGET_VAR} "${_qore_qcc_generation_target}"
            PARENT_SCOPE)
    endif ()
endfunction()

function(QORE_QCC_LINK_OBJECTS _out_var)
    set(options WARNINGS_ARE_ERRORS ALLOW_UNRESOLVED_IMPORTS)
    set(oneValueArgs OUTPUT INCLUDE_DIR MODULE_DIR AGGREGATE_SYMBOL STAMP_VAR
        CONTENT_STAMP_VAR LINK_MAP_VAR INDEX_JSON_VAR STATUS_JSON_VAR MANIFEST_JSON_VAR)
    set(multiValueArgs INPUTS INPUT_CONTENT_STAMPS INPUT_ORDER_TARGETS MANIFEST_INPUTS DEPENDS
        OBJECT_GENERATION_MAPS OBJECT_GENERATION_TARGETS)
    cmake_parse_arguments(_QORE_QLO "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if (NOT _QORE_QLO_OUTPUT)
        message(FATAL_ERROR "QORE_QCC_LINK_OBJECTS(${_out_var}) requires OUTPUT")
    endif ()
    if (NOT _QORE_QLO_AGGREGATE_SYMBOL)
        message(FATAL_ERROR "QORE_QCC_LINK_OBJECTS(${_out_var}) requires AGGREGATE_SYMBOL")
    endif ()
    if (NOT _QORE_QLO_INCLUDE_DIR)
        set(_QORE_QLO_INCLUDE_DIR "$ENV{QORE_INCLUDE_DIR}")
    endif ()
    if (NOT _QORE_QLO_MODULE_DIR)
        set(_QORE_QLO_MODULE_DIR "$ENV{QORE_MODULE_DIR}")
    endif ()
    get_filename_component(_qore_qlo_dir "${_QORE_QLO_OUTPUT}" DIRECTORY)
    file(MAKE_DIRECTORY "${_qore_qlo_dir}")
    QORE_GET_QCC_COMMAND(_qore_qcc_command)
    QORE_GET_QCC_DEPS(_qore_qcc_deps QCC_COMMAND "${_qore_qcc_command}")

    set(_qore_qlo_link_map "${_QORE_QLO_OUTPUT}.qolink.json")
    set(_qore_qlo_context "${_QORE_QLO_OUTPUT}.qolink-context")
    set(_qore_qlo_manifest "${_QORE_QLO_OUTPUT}.qolink.manifest.json")
    set(_qore_qlo_idx "${_QORE_QLO_OUTPUT}.idx.json")
    set(_qore_qlo_status "${_QORE_QLO_OUTPUT}.status.json")
    set(_qore_qlo_content_stamp "${_QORE_QLO_OUTPUT}.content.stamp")
    set(_qore_qlo_stamp "${_QORE_QLO_OUTPUT}.stamp")
    set(_qore_qlo_depfile "${_QORE_QLO_OUTPUT}.d")
    set(_qore_qlo_link_flags)
    if (_QORE_QLO_ALLOW_UNRESOLVED_IMPORTS)
        list(APPEND _qore_qlo_link_flags --allow-unresolved-imports)
    endif ()
    set(_qore_qlo_warning_flags)
    if (_QORE_QLO_WARNINGS_ARE_ERRORS)
        list(APPEND _qore_qlo_warning_flags --warnings-are-errors)
    endif ()
    set(_qore_qlo_aggregate_symbol "${_QORE_QLO_AGGREGATE_SYMBOL}")

    set(_qore_qlo_context_content "format=1\nkind=qcc-link-qo\nqcc=${_qore_qcc_command}\n")
    string(APPEND _qore_qlo_context_content "aggregate_symbol=${_qore_qlo_aggregate_symbol}\n")
    QORE_QCC_APPEND_CONTEXT(_qore_qlo_context_content link_flag ${_qore_qlo_link_flags})
    QORE_QCC_APPEND_CONTEXT(_qore_qlo_context_content input ${_QORE_QLO_INPUTS})
    QORE_QCC_APPEND_CONTEXT(_qore_qlo_context_content manifest_input ${_QORE_QLO_MANIFEST_INPUTS})
    QORE_QCC_APPEND_CONTEXT(_qore_qlo_context_content object_generation_map
        ${_QORE_QLO_OBJECT_GENERATION_MAPS})
    QORE_WRITE_IF_CHANGED("${_qore_qlo_context}" "${_qore_qlo_context_content}")
    set(_qore_qlo_manifest_input_flags "--manifest-input=${_qore_qlo_context}")
    # A linker may skip only while its own manifest names the same completed
    # object generations, so the generation map is a manifest input like any other
    # build input. It must never infer a generation by sampling member files.
    foreach(_qore_qlo_manifest_input ${_qore_qcc_deps} ${_QORE_QLO_MANIFEST_INPUTS}
            ${_QORE_QLO_OBJECT_GENERATION_MAPS})
        list(APPEND _qore_qlo_manifest_input_flags "--manifest-input=${_qore_qlo_manifest_input}")
    endforeach()

    add_custom_command(OUTPUT ${_qore_qlo_stamp}
        BYPRODUCTS
            ${_QORE_QLO_OUTPUT}
            ${_qore_qlo_link_map}
            ${_qore_qlo_manifest}
            ${_qore_qlo_depfile}
            ${_qore_qlo_idx}
            ${_qore_qlo_status}
            ${_qore_qlo_content_stamp}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_qore_qlo_dir}
        COMMAND ${CMAKE_COMMAND} -E env
            "QORE_INCLUDE_DIR=${_QORE_QLO_INCLUDE_DIR}"
            "QORE_MODULE_DIR=${_QORE_QLO_MODULE_DIR}"
            ${_qore_qcc_command}
                ${_qore_qlo_warning_flags}
                --link-qo
                ${_qore_qlo_link_flags}
                -o ${_QORE_QLO_OUTPUT}
                --aggregate-symbol=${_qore_qlo_aggregate_symbol}
                --qolink-map=${_qore_qlo_link_map}
                --depfile=${_qore_qlo_depfile}
                --depfile-target=${_qore_qlo_stamp}
                --depfile-qo-input-content-stamps
                --write-index-json=${_qore_qlo_idx}
                --write-status-json=${_qore_qlo_status}
                --success-stamp=${_qore_qlo_stamp}
                --content-stamp=${_qore_qlo_content_stamp}
                ${_qore_qlo_manifest_input_flags}
                --write-manifest=${_qore_qlo_manifest}
                --skip-if-manifest-current
                ${_QORE_QLO_INPUTS}
        DEPENDS
            ${_QORE_QLO_INPUT_ORDER_TARGETS}
            ${_QORE_QLO_INPUT_CONTENT_STAMPS}
            ${_QORE_QLO_OBJECT_GENERATION_TARGETS}
            ${_QORE_QLO_OBJECT_GENERATION_MAPS}
            ${_qore_qlo_context}
            ${_qore_qcc_deps}
            ${_QORE_QLO_DEPENDS}
            ${_QORE_QLO_MANIFEST_INPUTS}
        DEPFILE ${_qore_qlo_depfile}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "qcc --link-qo: ${_QORE_QLO_OUTPUT}"
        VERBATIM)
    set_source_files_properties(${_QORE_QLO_OUTPUT}
        PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set_source_files_properties(${_qore_qlo_stamp}
        PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)
    _QORE_QCC_LINK_ARTIFACT_PATHS(_qore_qlo_managed_files "${_QORE_QLO_OUTPUT}")
    _QORE_QCC_REGISTER_MANAGED_DIRS("${_qore_qlo_dir}")
    _QORE_QCC_REGISTER_MANAGED_FILES(${_qore_qlo_managed_files})
    set(${_out_var} "${_QORE_QLO_OUTPUT}" PARENT_SCOPE)
    if (_QORE_QLO_STAMP_VAR)
        set(${_QORE_QLO_STAMP_VAR} "${_qore_qlo_stamp}" PARENT_SCOPE)
    endif ()
    if (_QORE_QLO_CONTENT_STAMP_VAR)
        set(${_QORE_QLO_CONTENT_STAMP_VAR} "${_qore_qlo_content_stamp}" PARENT_SCOPE)
    endif ()
    if (_QORE_QLO_LINK_MAP_VAR)
        set(${_QORE_QLO_LINK_MAP_VAR} "${_qore_qlo_link_map}" PARENT_SCOPE)
    endif ()
    if (_QORE_QLO_INDEX_JSON_VAR)
        set(${_QORE_QLO_INDEX_JSON_VAR} "${_qore_qlo_idx}" PARENT_SCOPE)
    endif ()
    if (_QORE_QLO_STATUS_JSON_VAR)
        set(${_QORE_QLO_STATUS_JSON_VAR} "${_qore_qlo_status}" PARENT_SCOPE)
    endif ()
    if (_QORE_QLO_MANIFEST_JSON_VAR)
        set(${_QORE_QLO_MANIFEST_JSON_VAR} "${_qore_qlo_manifest}" PARENT_SCOPE)
    endif ()
endfunction()

function(QORE_QCC_SCRIPT_AGGREGATE _out_var)
    set(options WARNINGS_ARE_ERRORS NATIVE_REGISTERS)
    set(oneValueArgs OUTPUT AGGREGATE INCLUDE_DIR MODULE_DIR METADATA_COMPRESSION
        STAMP_VAR CONTENT_STAMP_VAR INDEX_JSON_VAR STATUS_JSON_VAR MANIFEST_JSON_VAR)
    # OBJECT_GENERATION_TARGETS orders this aggregate after the object set's
    # generations are published. It deliberately takes no generation MAP: an
    # aggregate is compiled from SOURCES in one parse and never reads a member
    # `.qo`, so its output is a function of the sources, not of which object
    # generation is current. Keying its skip decision on object generations would
    # only stop it from adopting the fused batch-bootstrap output, with nothing
    # gained -- the qo-link path is where object generations are consumed.
    set(multiValueArgs SOURCES INPUT_CONTENT_STAMPS INPUT_AGGREGATE_CONTRACT_STAMPS
        INPUT_ORDER_TARGETS STUBS LOAD_MODULES PARSE_DEFINES PARSE_OPTIONS
        MANIFEST_INPUTS DEPENDS
        OBJECT_GENERATION_TARGETS)
    cmake_parse_arguments(_QORE_QSA "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if (NOT _QORE_QSA_OUTPUT)
        message(FATAL_ERROR "QORE_QCC_SCRIPT_AGGREGATE(${_out_var}) requires OUTPUT")
    endif ()
    if (NOT _QORE_QSA_AGGREGATE)
        message(FATAL_ERROR "QORE_QCC_SCRIPT_AGGREGATE(${_out_var}) requires AGGREGATE")
    endif ()
    if (NOT _QORE_QSA_INCLUDE_DIR)
        set(_QORE_QSA_INCLUDE_DIR "$ENV{QORE_INCLUDE_DIR}")
    endif ()
    if (NOT _QORE_QSA_MODULE_DIR)
        set(_QORE_QSA_MODULE_DIR "$ENV{QORE_MODULE_DIR}")
    endif ()
    get_filename_component(_qore_qsa_dir "${_QORE_QSA_OUTPUT}" DIRECTORY)
    file(MAKE_DIRECTORY "${_qore_qsa_dir}")
    QORE_GET_QCC_COMMAND(_qore_qcc_command)
    QORE_GET_QCC_DEPS(_qore_qcc_deps QCC_COMMAND "${_qore_qcc_command}")

    set(_qore_qsa_manifest "${_QORE_QSA_OUTPUT}.script-aggregate.manifest.json")
    set(_qore_qsa_context "${_QORE_QSA_OUTPUT}.script-aggregate-context")
    set(_qore_qsa_idx "${_QORE_QSA_OUTPUT}.idx.json")
    set(_qore_qsa_status "${_QORE_QSA_OUTPUT}.status.json")
    set(_qore_qsa_content_stamp "${_QORE_QSA_OUTPUT}.content.stamp")
    set(_qore_qsa_stamp "${_QORE_QSA_OUTPUT}.stamp")
    set(_qore_qsa_stub_flags)
    foreach(_qore_qsa_stub ${_QORE_QSA_STUBS})
        list(APPEND _qore_qsa_stub_flags "--stub=${_qore_qsa_stub}")
    endforeach()
    set(_qore_qsa_load_flags)
    foreach(_qore_qsa_module ${_QORE_QSA_LOAD_MODULES})
        list(APPEND _qore_qsa_load_flags -l ${_qore_qsa_module})
    endforeach()
    QORE_QCC_LOAD_MODULE_TARGET_DEPS(_qore_qsa_load_module_target_deps
        ${_QORE_QSA_LOAD_MODULES})
    set(_qore_qsa_define_flags)
    foreach(_qore_qsa_define ${_QORE_QSA_PARSE_DEFINES})
        list(APPEND _qore_qsa_define_flags "--define=${_qore_qsa_define}")
    endforeach()
    set(_qore_qsa_parse_option_flags)
    foreach(_qore_qsa_parse_option ${_QORE_QSA_PARSE_OPTIONS})
        list(APPEND _qore_qsa_parse_option_flags "--parse-option=${_qore_qsa_parse_option}")
    endforeach()
    set(_qore_qsa_metadata_flags)
    if (_QORE_QSA_METADATA_COMPRESSION)
        list(APPEND _qore_qsa_metadata_flags
            "--aot-metadata-compression=${_QORE_QSA_METADATA_COMPRESSION}")
    endif ()
    set(_qore_qsa_warning_flags)
    if (_QORE_QSA_WARNINGS_ARE_ERRORS)
        list(APPEND _qore_qsa_warning_flags --warnings-are-errors)
    endif ()
    set(_qore_qsa_native_flags)
    if (_QORE_QSA_NATIVE_REGISTERS)
        list(APPEND _qore_qsa_native_flags --script-aggregate-native-registers)
    endif ()
    set(_qore_qsa_index_byproducts)
    set(_qore_qsa_index_flags)
    set(_qore_qsa_index_cleanup)
    if (_QORE_QSA_INDEX_JSON_VAR)
        list(APPEND _qore_qsa_index_byproducts ${_qore_qsa_idx})
        list(APPEND _qore_qsa_index_flags --write-index-json=${_qore_qsa_idx})
    else ()
        file(REMOVE "${_qore_qsa_idx}")
        set(_qore_qsa_index_cleanup
            COMMAND ${CMAKE_COMMAND} -E rm -f ${_qore_qsa_idx})
    endif ()

    # Prefer the stricter per-source aggregate contract when the object helper
    # provides it. It describes declarations, signatures, constants, and parse
    # context visible to a declaration-only script aggregate. Native bodies,
    # slots, initialization, locations, and debug metadata are registered from
    # each per-source object, so implementation-only edits can rebuild and
    # relink that object without scheduling the whole-program aggregate. Keep
    # content stamps as the compatibility fallback for older workflows.
    set(_qore_qsa_input_contracts ${_QORE_QSA_INPUT_AGGREGATE_CONTRACT_STAMPS})
    if (NOT _qore_qsa_input_contracts)
        set(_qore_qsa_input_contracts ${_QORE_QSA_INPUT_CONTENT_STAMPS})
    endif ()

    set(_qore_qsa_context_content "format=1\nkind=qcc-script-aggregate\nqcc=${_qore_qcc_command}\n")
    string(APPEND _qore_qsa_context_content "aggregate=${_QORE_QSA_AGGREGATE}\n")
    string(APPEND _qore_qsa_context_content "qore_include_dir=${_QORE_QSA_INCLUDE_DIR}\n")
    string(APPEND _qore_qsa_context_content "qore_module_dir=${_QORE_QSA_MODULE_DIR}\n")
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content stub ${_QORE_QSA_STUBS})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content load_module ${_QORE_QSA_LOAD_MODULES})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content parse_define ${_QORE_QSA_PARSE_DEFINES})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content parse_option ${_QORE_QSA_PARSE_OPTIONS})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content input ${_QORE_QSA_SOURCES})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content input_aggregate_contract
        ${_QORE_QSA_INPUT_AGGREGATE_CONTRACT_STAMPS})
    QORE_QCC_APPEND_CONTEXT(_qore_qsa_context_content manifest_input ${_QORE_QSA_MANIFEST_INPUTS})
    QORE_WRITE_IF_CHANGED("${_qore_qsa_context}" "${_qore_qsa_context_content}")
    set(_qore_qsa_manifest_input_flags "--manifest-input=${_qore_qsa_context}")
    foreach(_qore_qsa_manifest_input ${_qore_qcc_deps} ${_QORE_QSA_MANIFEST_INPUTS})
        list(APPEND _qore_qsa_manifest_input_flags "--manifest-input=${_qore_qsa_manifest_input}")
    endforeach()

    add_custom_command(OUTPUT ${_qore_qsa_stamp}
        BYPRODUCTS
            ${_QORE_QSA_OUTPUT}
            ${_qore_qsa_manifest}
            ${_qore_qsa_index_byproducts}
            ${_qore_qsa_status}
            ${_qore_qsa_content_stamp}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_qore_qsa_dir}
        ${_qore_qsa_index_cleanup}
        COMMAND ${CMAKE_COMMAND} -E env
            "QORE_INCLUDE_DIR=${_QORE_QSA_INCLUDE_DIR}"
            "QORE_MODULE_DIR=${_QORE_QSA_MODULE_DIR}"
            ${_qore_qcc_command}
                ${_qore_qsa_warning_flags}
                -c
                -o ${_QORE_QSA_OUTPUT}
                --script-aggregate=${_QORE_QSA_AGGREGATE}
                ${_qore_qsa_native_flags}
                ${_qore_qsa_index_flags}
                --write-status-json=${_qore_qsa_status}
                --success-stamp=${_qore_qsa_stamp}
                --content-stamp=${_qore_qsa_content_stamp}
                --write-manifest=${_qore_qsa_manifest}
                --skip-if-manifest-current
                ${_qore_qsa_stub_flags}
                ${_qore_qsa_load_flags}
                ${_qore_qsa_define_flags}
                ${_qore_qsa_parse_option_flags}
                ${_qore_qsa_metadata_flags}
                ${_qore_qsa_manifest_input_flags}
                ${_QORE_QSA_SOURCES}
        DEPENDS
            ${_QORE_QSA_INPUT_ORDER_TARGETS}
            ${_qore_qsa_input_contracts}
            ${_QORE_QSA_OBJECT_GENERATION_TARGETS}
            ${_QORE_QSA_STUBS}
            ${_qore_qsa_context}
            ${_qore_qsa_load_module_target_deps}
            ${_qore_qcc_deps}
            ${_QORE_QSA_DEPENDS}
            ${_QORE_QSA_MANIFEST_INPUTS}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "qcc --script-aggregate: ${_QORE_QSA_AGGREGATE}"
        VERBATIM)

    set_source_files_properties(${_QORE_QSA_OUTPUT}
        PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set_source_files_properties(${_qore_qsa_stamp}
        PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)
    if (_QORE_QSA_INDEX_JSON_VAR)
        _QORE_QCC_SCRIPT_ARTIFACT_PATHS(_qore_qsa_managed_files
            "${_QORE_QSA_OUTPUT}" INDEX_JSON)
    else ()
        _QORE_QCC_SCRIPT_ARTIFACT_PATHS(_qore_qsa_managed_files
            "${_QORE_QSA_OUTPUT}")
    endif ()
    _QORE_QCC_REGISTER_MANAGED_DIRS("${_qore_qsa_dir}")
    _QORE_QCC_REGISTER_MANAGED_FILES(${_qore_qsa_managed_files})
    set(${_out_var} "${_QORE_QSA_OUTPUT}" PARENT_SCOPE)
    if (_QORE_QSA_STAMP_VAR)
        set(${_QORE_QSA_STAMP_VAR} "${_qore_qsa_stamp}" PARENT_SCOPE)
    endif ()
    if (_QORE_QSA_CONTENT_STAMP_VAR)
        set(${_QORE_QSA_CONTENT_STAMP_VAR} "${_qore_qsa_content_stamp}" PARENT_SCOPE)
    endif ()
    if (_QORE_QSA_INDEX_JSON_VAR)
        set(${_QORE_QSA_INDEX_JSON_VAR} "${_qore_qsa_idx}" PARENT_SCOPE)
    endif ()
    if (_QORE_QSA_STATUS_JSON_VAR)
        set(${_QORE_QSA_STATUS_JSON_VAR} "${_qore_qsa_status}" PARENT_SCOPE)
    endif ()
    if (_QORE_QSA_MANIFEST_JSON_VAR)
        set(${_QORE_QSA_MANIFEST_JSON_VAR} "${_qore_qsa_manifest}" PARENT_SCOPE)
    endif ()
endfunction()

#
# Create C++ code using the new value API from the QPP files
#
#  _cpp_files : output list of filenames created in CMAKE_CURRENT_BINARY_DIR.
#
# Optional one-value keyword args:
#  DOXLIST   : output list variable — receives the generated .dox.h paths.
#  METALIST  : output list variable — receives the generated .meta.json
#              metadata paths (used for `qore_install_qpp_metadata`).
#  STUBLIST  : output list variable — receives the generated .stub.qc
#              compile-time Qore-syntax stub paths.  When set, qpp is
#              invoked with `--stub-output=<path>` so the stub file is
#              built alongside the .cpp.  Stubs are consumed by qcc's
#              `--stub=<path>` flag in AOT pipelines that need Qore-
#              syntax declarations of the C++-backed classes qpp emits.
#              Omit the keyword (or pass an empty target variable) to
#              skip stub generation entirely — most core/library callers
#              that don't feed an AOT pipeline should leave this unset.
#
# Set QORE_DOX_TABLE_STRICT to make malformed documentation tables (see
# design/doc-tables.md) fail the build instead of only emitting a warning.
#
# usage:
# set(MY_QPP foo.qpp bar.qpp)
# qore_wrap_qpp_value(MY_CPP ${MY_QPP})
# qore_wrap_qpp_value(MY_CPP DOXLIST MY_DOX METALIST MY_META STUBLIST MY_STUB ${MY_QPP})
# qore_wrap_qpp_value(MY_CPP APILIST MY_API ${MY_QPP})
#
# APILIST <var> also writes each file's API metadata (<name>.api.json: the metadata without documentation and source
# path, qpp --api-metadata) and appends its path to <var>; libqore's builtin API identity is a digest of them
# (cmake/QoreWriteBuiltinApiIdentity.cmake, qore#7183)
#
MACRO (QORE_WRAP_QPP_VALUE _cpp_files)
    set(options)
    set(oneValueArgs DOXLIST METALIST STUBLIST APILIST)
    set(multiValueArgs OPTIONS)

    cmake_parse_arguments(_WRAP_QPP "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    # QPP persists source filenames in JSON, stubs and builtin reflection data.
    # Honor the native compiler's reproducible-build maps for these strings too;
    # leave #line directives to the compiler's separate debug-prefix mapping.
    set(_qore_qpp_prefix_args)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _qore_qpp_build_type)
    separate_arguments(_qore_qpp_cxx_flags NATIVE_COMMAND
        "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_qore_qpp_build_type}}")
    foreach(_qore_qpp_flag IN LISTS _qore_qpp_cxx_flags)
        if (_qore_qpp_flag MATCHES "^-ffile-prefix-map=(.+)$")
            list(APPEND _qore_qpp_prefix_args "--file-prefix-map=${CMAKE_MATCH_1}")
        endif()
    endforeach()

    FOREACH (it ${_WRAP_QPP_UNPARSED_ARGUMENTS})
        GET_FILENAME_COMPONENT(_outfile ${it} NAME_WE)
        GET_FILENAME_COMPONENT(_infile ${it} ABSOLUTE)
        SET(_cppfile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.cpp)
        SET(_doxfile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.dox.h)
        SET(_metafile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.meta.json)

        # Stub output is opt-in: the caller must pass STUBLIST <var> to
        # activate it, otherwise qpp is not told to produce a stub and
        # no .stub.qc file is listed as an OUTPUT.  Callers outside AOT
        # pipelines don't need stubs and shouldn't pay the generation
        # cost (or the extra dependency edge).
        SET(_stub_arg)
        SET(_stub_outputs)
        IF(_WRAP_QPP_STUBLIST)
            SET(_stubfile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.stub.qc)
            SET(_stub_arg --stub-output=${_stubfile})
            SET(_stub_outputs ${_stubfile})
        ENDIF(_WRAP_QPP_STUBLIST)

        # API metadata output is opt-in, as stub output is (APILIST <var>)
        SET(_api_arg)
        SET(_api_outputs)
        IF(_WRAP_QPP_APILIST)
            SET(_apifile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.api.json)
            SET(_api_arg --api-metadata=${_apifile})
            SET(_api_outputs ${_apifile})
        ENDIF(_WRAP_QPP_APILIST)

        SET(_table_arg)
        IF(QORE_DOX_TABLE_STRICT)
            SET(_table_arg --table-strict)
        ENDIF(QORE_DOX_TABLE_STRICT)

        ADD_CUSTOM_COMMAND(OUTPUT ${_cppfile} ${_doxfile} ${_metafile} ${_stub_outputs} ${_api_outputs}
                           COMMAND ${QORE_QPP_EXECUTABLE}
                           ARGS --javadoc=${CMAKE_CURRENT_BINARY_DIR}/java --output=${_cppfile} --dox-output=${_doxfile} --metadata=${_metafile} ${_table_arg} ${_stub_arg} ${_api_arg} ${_qore_qpp_prefix_args} ${_infile}
                           MAIN_DEPENDENCY ${_infile}
                           DEPENDS ${QORE_QPP_EXECUTABLE}
                           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                           VERBATIM
                        )
        SET(${_cpp_files} ${${_cpp_files}} ${_cppfile})
        IF(_WRAP_QPP_DOXLIST)
           SET(${_WRAP_QPP_DOXLIST} ${${_WRAP_QPP_DOXLIST}} ${_doxfile} ${_javadocfile})
        ENDIF(_WRAP_QPP_DOXLIST)
        IF(_WRAP_QPP_METALIST)
           SET(${_WRAP_QPP_METALIST} ${${_WRAP_QPP_METALIST}} ${_metafile})
        ENDIF(_WRAP_QPP_METALIST)
        IF(_WRAP_QPP_STUBLIST)
           SET(${_WRAP_QPP_STUBLIST} ${${_WRAP_QPP_STUBLIST}} ${_stubfile})
        ENDIF(_WRAP_QPP_STUBLIST)
        IF(_WRAP_QPP_APILIST)
           SET(${_WRAP_QPP_APILIST} ${${_WRAP_QPP_APILIST}} ${_apifile})
        ENDIF(_WRAP_QPP_APILIST)
        #MESSAGE(STATUS "DEBUG D: " _WRAP_QPP_DOXLIST " ${D}:" ${_WRAP_QPP_DOXLIST} " ${${D}}:" ${${_WRAP_QPP_DOXLIST}})
    ENDFOREACH (it)

ENDMACRO (QORE_WRAP_QPP_VALUE)

#
# Install qpp-generated .meta.json files into a per-module subdirectory
# under the metadata directory, with the install component of the binary
# module (QORE_BINARY_MODULE_INSTALL_COMPONENT).
#
# usage:
#   qore_install_qpp_metadata(mymodule ${QPP_META_SOURCES})
#
MACRO (QORE_INSTALL_QPP_METADATA _module_name)
    set(_meta_files ${ARGN})
    if (_meta_files AND DEFINED QORE_METADATA_DIR)
        install(FILES ${_meta_files}
                DESTINATION ${QORE_METADATA_DIR}/${_module_name}
                COMPONENT ${QORE_BINARY_MODULE_INSTALL_COMPONENT})
    endif()
ENDMACRO (QORE_INSTALL_QPP_METADATA)

#
# Extract metadata from Qore source (.qm/.qc) files at build time using
# qore-extract-qm-metadata. Generates .meta.json files and installs them
# into a per-module subdirectory under the metadata directory.
#
# Requires: qore + astparser + QoreApiMetadata modules to be available.
# Set QORE_QM_METADATA_ENV for custom environment (e.g. QORE_MODULE_DIR,
# LD_LIBRARY_PATH) and QORE_QM_METADATA_DEPENDS for build dependencies.
#
# usage:
#   qore_extract_qm_metadata(mymodule qlib/Foo.qm qlib/Bar.qm)
#
MACRO (QORE_EXTRACT_QM_METADATA _module_name)
    if(DEFINED QORE_QM_METADATA_EXECUTABLE AND DEFINED QORE_METADATA_DIR)
        if(DEFINED QORE_EXECUTABLE)
            set(_qore_qm_metadata_command
                ${QORE_EXECUTABLE} ${QORE_QM_METADATA_EXECUTABLE})
        else()
            set(_qore_qm_metadata_command ${QORE_QM_METADATA_EXECUTABLE})
        endif()
        set(_qm_meta_files "")
        foreach(_qm_file ${ARGN})
            get_filename_component(_qm_basename ${_qm_file} NAME)
            set(_qm_meta_out ${CMAKE_CURRENT_BINARY_DIR}/${_qm_basename}.meta.json)
            if(DEFINED QORE_QM_METADATA_ENV)
                add_custom_command(OUTPUT ${_qm_meta_out}
                    COMMAND ${CMAKE_COMMAND} -E env ${QORE_QM_METADATA_ENV}
                        ${_qore_qm_metadata_command}
                        ${CMAKE_CURRENT_SOURCE_DIR}/${_qm_file}
                        ${_qm_meta_out}
                    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_qm_file}
                    COMMENT "Extracting metadata from ${_qm_file}"
                    VERBATIM
                )
            else()
                add_custom_command(OUTPUT ${_qm_meta_out}
                    COMMAND ${_qore_qm_metadata_command}
                        ${CMAKE_CURRENT_SOURCE_DIR}/${_qm_file}
                        ${_qm_meta_out}
                    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_qm_file}
                    COMMENT "Extracting metadata from ${_qm_file}"
                    VERBATIM
                )
            endif()
            list(APPEND _qm_meta_files ${_qm_meta_out})
        endforeach()
        add_custom_target(${_module_name}-qm-metadata ALL
            DEPENDS ${_qm_meta_files})
        if(QORE_QM_METADATA_DEPENDS)
            add_dependencies(${_module_name}-qm-metadata
                ${QORE_QM_METADATA_DEPENDS})
        endif()
        install(FILES ${_qm_meta_files}
                DESTINATION ${QORE_METADATA_DIR}/${_module_name})
    endif()
ENDMACRO (QORE_EXTRACT_QM_METADATA)

#
# Create dox code from dox.tmpl files
#
#  _dox_files : output dox filenames created in CMAKE_CURRENT_BINARY_DIR
#
# Set QORE_DOX_TABLE_STRICT to make malformed documentation tables (see
# design/doc-tables.md) fail the build instead of only emitting a warning.
#
# usage:
# set(MY_DOX_TMPL foo.dox.tmpl bar.dox.tmpl)
# qore_wrap_dox(MY_DOX ${MY_DOX_TMPL})
#
MACRO (QORE_WRAP_DOX _dox_files)
    set(options)
    set(oneValueArgs)
    set(multiValueArgs OPTIONS)

    cmake_parse_arguments(_WRAP_QPP "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    SET(_table_arg)
    IF(QORE_DOX_TABLE_STRICT)
        SET(_table_arg --table-strict)
    ENDIF(QORE_DOX_TABLE_STRICT)

    FOREACH (it ${_WRAP_QPP_UNPARSED_ARGUMENTS})

        GET_FILENAME_COMPONENT(_outfile ${it} NAME_WE)
        GET_FILENAME_COMPONENT(_infile ${it} ABSOLUTE)
        SET(_doxfile ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.dox)

        ADD_CUSTOM_COMMAND(OUTPUT ${_doxfile}
                           COMMAND ${QORE_QPP_EXECUTABLE}
                           ARGS ${_table_arg} --table=${_infile} --output=${_doxfile}.tmp
                           COMMAND ${CMAKE_COMMAND} -E rename ${_doxfile}.tmp ${_doxfile}
                           MAIN_DEPENDENCY ${_infile}
                           DEPENDS ${QORE_QPP_EXECUTABLE}
                           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                           VERBATIM
                        )
        SET(${_dox_files} ${${_dox_files}} ${_doxfile})
    ENDFOREACH (it)

ENDMACRO (QORE_WRAP_DOX)

MACRO (QORE_BINARY_MODULE _module_name _version)
   QORE_BINARY_MODULE_INTERN(${_module_name} ${_version} "" ${ARGN})
ENDMACRO (QORE_BINARY_MODULE)

# qore_remove_stale_module_api_files(<target>)
# After each build of the binary module <target> (a <name>-api-<major>.<minor>.qmod file), removes the files of the
# same module built for another module API from its output directory: CMake does not remove the file with the old name
# when the module API of the Qore headers changes, and tools that look for a module's file by a pattern would find the
# stale one (see QoreRemoveStaleModuleApiFiles.cmake and design/module-api-version.md).  QORE_BINARY_MODULE* call it;
# a module that sets its -api-*.qmod suffix itself calls it after doing so.
function(qore_remove_stale_module_api_files _target)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.15)
        # the base name of the file, from LIBRARY_OUTPUT_NAME, OUTPUT_NAME or the target name
        set(_name "$<TARGET_FILE_BASE_NAME:${_target}>")
    else()
        # CMake 3.14 has no TARGET_FILE_BASE_NAME; a LIBRARY_OUTPUT_NAME here only means that nothing is found
        set(_name "$<IF:$<BOOL:$<TARGET_PROPERTY:${_target},OUTPUT_NAME>>,$<TARGET_PROPERTY:${_target},OUTPUT_NAME>,${_target}>")
    endif()
    add_custom_command(TARGET ${_target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DDIR=$<TARGET_FILE_DIR:${_target}>" "-DNAME=${_name}"
            "-DKEEP=$<TARGET_FILE_NAME:${_target}>" -P "${QORE_CMAKE_DIR}/QoreRemoveStaleModuleApiFiles.cmake"
        VERBATIM)
endfunction()

# Create qore binary module.
# Arguments:
#  _module_name - string name of the module
#  _version - a version. Used in -DPACKAGE_VERSION=...
# [additional libraries] - optional list of libs
#
# The initial shared library is renamed to for Qore modules naming convention.
# Linking with [additional libraries] is enabled.
# libqore is linked automatically.
#
# additional targets created:
#  'make docs' - if there is Doxygen found
#  'make uninstall' - if exists CMAKE_CURRENT_SOURCE_DIR/cmake/cmake_uninstall.cmake.in
MACRO (QORE_BINARY_MODULE_INTERN _module_name _version _install_suffix)
    QORE_BINARY_MODULE_INTERN2(${_module_name} ${_version} "${_install_suffix}" "" ${ARGN})
ENDMACRO (QORE_BINARY_MODULE_INTERN)

MACRO (QORE_BINARY_MODULE_QORE _module_name _version _install_suffix)
    QORE_BINARY_MODULE_INTERN2(${_module_name} ${_version} "${_install_suffix}" 1 ${ARGN})
    # the in-tree binary modules, which the qore-bootstrap component builds and installs: the top-level CMakeLists.txt
    # makes the qore-bootstrap target's module list and the module path of the metadata extraction from them
    set_property(GLOBAL APPEND PROPERTY QORE_INTREE_BINARY_MODULE_TARGETS ${_module_name})
    set_property(GLOBAL APPEND PROPERTY QORE_INTREE_BINARY_MODULE_DIRS ${CMAKE_CURRENT_BINARY_DIR})
    # a module of Qore must load only Qore's OpenSSL if it links OpenSSL itself (see QoreCheckSslConsumers.cmake);
    # checked at the end of the module's directory, where its imported library targets are visible, after all its
    # libraries are linked
    if (COMMAND qore_check_module_ssl_consumers)
        if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.19)
            cmake_language(DEFER CALL qore_check_module_ssl_consumers ${_module_name})
        else()
            qore_check_module_ssl_consumers(${_module_name})
        endif()
    endif()
ENDMACRO (QORE_BINARY_MODULE_QORE)

# macro for external binary modules; supports complex documentation generation with QORE_EXTERNAL_USER_MODULE as well
MACRO (QORE_EXTERNAL_BINARY_MODULE _module_name _version)
    QORE_BINARY_MODULE_INTERN2(${_module_name} ${_version} "" 2 ${ARGN})
    set(_external_module_name ${_module_name})
    if (TARGET ${_module_name})
        list(FIND QORE_AOT_BINARY_MODULE_TARGETS ${_module_name} _qore_aot_binary_module_found)
        if (_qore_aot_binary_module_found EQUAL -1)
            list(APPEND QORE_AOT_BINARY_MODULE_TARGETS ${_module_name})
        endif()
        unset(_qore_aot_binary_module_found)
        list(FIND QORE_QM_METADATA_DEPENDS ${_module_name} _qore_qm_metadata_dep_found)
        if (_qore_qm_metadata_dep_found EQUAL -1)
            list(APPEND QORE_QM_METADATA_DEPENDS ${_module_name})
        endif()
        unset(_qore_qm_metadata_dep_found)
    endif()
    if (NOT DEFINED QORE_QM_METADATA_ENV)
        set(_qore_external_module_path
            "${CMAKE_SOURCE_DIR}/qlib:${CMAKE_BINARY_DIR}/qlib-qmod:${CMAKE_BINARY_DIR}")
        # see QORE_GET_BINARY_MODULE_PATH(): in-tree binary modules take precedence over installed ones
        QORE_GET_BINARY_MODULE_PATH(_qore_external_binary_module_path)
        if (NOT "${_qore_external_binary_module_path}" STREQUAL "")
            set(_qore_external_module_path
                "${_qore_external_binary_module_path}:${_qore_external_module_path}")
        endif()
        unset(_qore_external_binary_module_path)
        if (DEFINED QORE_BUILDTREE_USER_MODULE_PATH
                AND NOT "${QORE_BUILDTREE_USER_MODULE_PATH}" STREQUAL "")
            set(_qore_external_module_path
                "${_qore_external_module_path}:${QORE_BUILDTREE_USER_MODULE_PATH}")
        endif()
        QORE_GET_AOT_LIBRARY_PATH(_qore_external_library_path)
        set(QORE_QM_METADATA_ENV
            "QORE_MODULE_DIR=${_qore_external_module_path}"
            "QORE_INCLUDE_DIR="
            "LD_LIBRARY_PATH=${_qore_external_library_path}")
        unset(_qore_external_module_path)
        unset(_qore_external_library_path)
    endif()
ENDMACRO (QORE_EXTERNAL_BINARY_MODULE)

# Export a generated module index without requiring the large HTML tree.
function(QORE_INSTALL_MODULE_DOXYGEN_TAG _module _tagfile)
    # External modules need not include GNUInstallDirs. Keep the default and
    # relative datadirs relative so --prefix and DESTDIR work during packaging.
    if (CMAKE_INSTALL_DATADIR)
        set(_qore_doc_datadir "${CMAKE_INSTALL_DATADIR}")
    elseif (CMAKE_INSTALL_FULL_DATADIR)
        set(_qore_doc_datadir "${CMAKE_INSTALL_FULL_DATADIR}")
    else()
        set(_qore_doc_datadir "share")
    endif()
    install(FILES "${_tagfile}" RENAME "${_module}.tag"
        DESTINATION "${_qore_doc_datadir}/qore/module-tags"
        OPTIONAL COMPONENT ${QORE_INSTALL_COMPONENT_BOOTSTRAP})
endfunction()

# Doxyfile lists are whitespace-delimited. Quote each path before joining the CMake list.
function(_qore_doxygen_paths output)
    set(_paths)
    foreach(_path IN LISTS ARGN)
        list(APPEND _paths "\"${_path}\"")
    endforeach()
    list(JOIN _paths " " _value)
    set(${output} "${_value}" PARENT_SCOPE)
endfunction()

# Doxygen 1.17 renders the graphs of an output directory in batches of DOT_BATCH_SIZE graphs per dot process, in
# random order. Graphviz before 14.1.5 (graphviz#2827) gives every graph after the first in one dot process the id
# "page0,1_graph0", which doxygen normalizes in every SVG file except graph_legend.svg, so batched rendering makes
# that file differ between builds (qore#9010). Doxygen 1.17 or later gets a batch size of 1 (one dot process per
# graph, as older doxygen versions always do); older versions do not know the setting and would warn about it.
# The version is DOXYGEN_VERSION (set by find_package(Doxygen)), else that of DOXYGEN_EXECUTABLE. Returns the batch
# size, or an empty string if the setting must be omitted (older or unknown Doxygen).
function(_qore_doxygen_dot_batch_size _output)
    set(_version "${DOXYGEN_VERSION}")
    if ("${_version}" STREQUAL "" AND NOT "${DOXYGEN_EXECUTABLE}" STREQUAL "")
        get_property(_cached_exec GLOBAL PROPERTY _QORE_DOXYGEN_VERSION_CACHE_EXEC)
        if ("${_cached_exec}" STREQUAL "${DOXYGEN_EXECUTABLE}")
            get_property(_version GLOBAL PROPERTY _QORE_DOXYGEN_VERSION_CACHE_VALUE)
        else()
            execute_process(COMMAND "${DOXYGEN_EXECUTABLE}" --version
                OUTPUT_VARIABLE _version ERROR_QUIET RESULT_VARIABLE _result)
            if (_result EQUAL 0 AND _version MATCHES "^[ \t\r\n]*([0-9]+(\\.[0-9]+)*)")
                set(_version "${CMAKE_MATCH_1}")
            else()
                set(_version "")
            endif()
            set_property(GLOBAL PROPERTY _QORE_DOXYGEN_VERSION_CACHE_EXEC "${DOXYGEN_EXECUTABLE}")
            set_property(GLOBAL PROPERTY _QORE_DOXYGEN_VERSION_CACHE_VALUE "${_version}")
        endif()
    endif()
    if (NOT "${_version}" STREQUAL "" AND _version VERSION_GREATER_EQUAL "1.17")
        set(${_output} 1 PARENT_SCOPE)
    else()
        set(${_output} "" PARENT_SCOPE)
    endif()
endfunction()

# Returns the Doxyfile line substituted for @QORE_DOXYGEN_DOT_BATCH@ (see _qore_doxygen_dot_batch_size()).
function(_qore_doxygen_dot_batch _output)
    _qore_doxygen_dot_batch_size(_size)
    if ("${_size}" STREQUAL "")
        set(${_output} "" PARENT_SCOPE)
    else()
        set(${_output} "DOT_BATCH_SIZE         = ${_size}" PARENT_SCOPE)
    endif()
endfunction()

# Configure external-module documentation with the installed language index and
# only existing image directories. Keep TAGFILES supplied by the module intact.
# For a module-local template, use qore_configure_module_doxygen(docs/Doxyfile.in Doxyfile)
# instead of configure_file(... @ONLY) to get the version-dependent Graphviz settings.
function(QORE_CONFIGURE_MODULE_DOXYGEN _template _output)
    # SDK assets are installed beside the template, independently of the
    # consuming module's CMAKE_INSTALL_PREFIX (and with arbitrary datadirs).
    get_filename_component(_template_absolute "${_template}" ABSOLUTE)
    get_filename_component(QORE_MODULE_DOXYGEN_ASSET_DIR "${_template_absolute}" DIRECTORY)
    set(QORE_MODULE_DOXYGEN_IMAGE_PATH "")
    foreach(_image_dir IN ITEMS "${CMAKE_SOURCE_DIR}/doxygen" "${CMAKE_SOURCE_DIR}/docs")
        if(IS_DIRECTORY "${_image_dir}")
            string(APPEND QORE_MODULE_DOXYGEN_IMAGE_PATH " \"${_image_dir}\"")
        endif()
    endforeach()
    set(_qore_image_dirs "")
    foreach(_image IN LISTS QORE_DOXYGEN_IMAGES)
        get_filename_component(_image_dir "${_image}" DIRECTORY)
        list(APPEND _qore_image_dirs "${_image_dir}")
    endforeach()
    list(REMOVE_DUPLICATES _qore_image_dirs)
    foreach(_image_dir IN LISTS _qore_image_dirs)
        string(APPEND QORE_MODULE_DOXYGEN_IMAGE_PATH " \"${_image_dir}\"")
    endforeach()
    set(QORE_CORE_DOC_TAGFILES "")
    if(EXISTS "${QORE_DOXYGEN_TAGFILE}")
        set(QORE_CORE_DOC_TAGFILES "\"${QORE_DOXYGEN_TAGFILE}=${QORE_DOXYGEN_TAG_URL}\"")
    endif()
    foreach(_module IN LISTS QORE_DOXYGEN_MODULES)
        if(NOT "${_module}" MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
            message(FATAL_ERROR "Invalid QORE_DOXYGEN_MODULES name: ${_module}")
        endif()
        set(_tag "${QORE_DOXYGEN_MODULE_TAG_DIR}/${_module}.tag")
        if(EXISTS "${_tag}")
            string(APPEND QORE_CORE_DOC_TAGFILES
                " \"${_tag}=${QORE_DOXYGEN_MODULE_URL}/${_module}/html\"")
        endif()
    endforeach()
    # Some external templates supply the outer quotes around the INPUT placeholder themselves.
    # Preserve the individual path boundaries without doubling those quotes.
    if(_dox_input MATCHES "^\"(.*)\"$")
        set(_input_without_outer_quotes "${CMAKE_MATCH_1}")
        file(STRINGS "${_template_absolute}" _quoted_input
            REGEX "^[ \t]*INPUT[ \t]*=[ \t]*\"@_dox_input@\"")
        if(_quoted_input)
            set(_dox_input "${_input_without_outer_quotes}")
        endif()
    endif()
    _qore_doxygen_dot_batch(QORE_DOXYGEN_DOT_BATCH)
    # the version shown on each page: modules set VERSION_MAJOR, VERSION_MINOR and VERSION_PATCH, or only the version of
    # project()
    if("${VERSION_MAJOR}" STREQUAL "")
        set(QORE_MODULE_DOXYGEN_VERSION "${PROJECT_VERSION}")
    else()
        set(QORE_MODULE_DOXYGEN_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")
    endif()
    # Resolve relative output paths as configure_file does, also for the file operations below.
    get_filename_component(_output "${_output}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    configure_file("${_template}" "${_output}" @ONLY)
    # External templates can predate @QORE_DOXYGEN_DOT_BATCH@ (#9034). Check the configured file so
    # both the SDK placeholder and an explicit module setting take precedence over the default.
    if(NOT "${QORE_DOXYGEN_DOT_BATCH}" STREQUAL "")
        file(STRINGS "${_output}" _dot_batch REGEX "^[ \t]*DOT_BATCH_SIZE[ \t]*=" LIMIT_COUNT 1)
        if(NOT _dot_batch)
            file(APPEND "${_output}" "\n${QORE_DOXYGEN_DOT_BATCH}\n")
        endif()
    endif()
    foreach(_image IN LISTS QORE_DOXYGEN_IMAGES)
        file(APPEND "${_output}" "\nHTML_EXTRA_FILES += \"${_image}\"\n")
    endforeach()
endfunction()

MACRO (QORE_BINARY_MODULE_INTERN2 _module_name _version _install_suffix _mod_suffix)
    if ("${_mod_suffix}" STREQUAL "")
        set(_docs_targ docs)
        set(_uninstall_targ uninstall)
        set(_working_dir ${CMAKE_BINARY_DIR})
        set(_dox_src ${CMAKE_SOURCE_DIR})
        set(_dox_output ${CMAKE_BINARY_DIR})
    elseif ("${_mod_suffix}" STREQUAL "1")
        set(_docs_targ docs-${_module_name})
        set(_uninstall_targ uninstall-${_module_name})
        set(_working_dir ${CMAKE_BINARY_DIR}/modules/${_module_name})
        set(_dox_src ${CMAKE_SOURCE_DIR}/modules/${_module_name}/src)
        set(_dox_output ${CMAKE_BINARY_DIR}/docs/modules/${_module_name})
        set(QORE_MOD_NAME ${_module_name})
	include_directories(${CMAKE_SOURCE_DIR}/include/)

        # DLLLOCAL hides a symbol (and DLLEXPORT exports it) only where HAVE_GCC_VISIBILITY is defined (see
        # include/qore/common.h): libqore defines it in its configuration header and external modules in theirs,
        # but a module built with Qore has no such header, so without this DLLLOCAL is empty and every
        # module-internal symbol is exported; the value is the one a header made with "#cmakedefine ... 1" gives
        if (HAVE_GCC_VISIBILITY)
            add_definitions(-DHAVE_GCC_VISIBILITY=1)
        endif()

        if ("${QORE_USERMODULE_DOXYGEN_TEMPLATE}" STREQUAL "")
            set(QORE_USERMODULE_DOXYGEN_TEMPLATE ${CMAKE_SOURCE_DIR}/doxygen/modules/Doxyfile.cmake.in)
        endif ()
    else()
        # this configurtion ensures that the primary binary module docs are build first as target "docs-module"
        # the "docs" target them will depend on "docs-module", and all user modules will also depend on "docs-module"
        # so that they can use symbols from the primary binary module
        set(_docs_targ docs-module)
        set(_extra_docs_targ docs)
        set(_uninstall_targ uninstall)
        set(_working_dir ${CMAKE_BINARY_DIR})
        set(_dox_src ${CMAKE_SOURCE_DIR})
        set(_dox_output "${CMAKE_BINARY_DIR}/docs/${_module_name}")
    endif()

    if (DEFINED MODULE_DOX_INPUT)
        _qore_doxygen_paths(_dox_input ${MODULE_DOX_INPUT})
    else ()
        _qore_doxygen_paths(_dox_input "${CMAKE_BINARY_DIR}")
    endif ()

    # standard repeating stuff for modules
    add_definitions("-DPACKAGE_VERSION=\"${_version}\"")
    if(DEFINED QORE_PRE_INCLUDES)
       include_directories( ${QORE_PRE_INCLUDES} )
    endif()
    include_directories( ${QORE_INCLUDE_DIRS} )
    include_directories( ${CMAKE_BINARY_DIR} )

    # compiler stuff
    if (CMAKE_COMPILER_IS_GNUCXX)
        SET(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall")
    endif (CMAKE_COMPILER_IS_GNUCXX)

    # add BUILDING_DLL=1 define to modules' CXXFLAGS
    SET(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DBUILDING_DLL=1")

    # Typed qpp bodies have no fallback return. Check the module target because single compilation
    # units include the generated C++ instead of compiling it separately (qore#9319, qore#9619).
    if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${_module_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Werror=return-type>)
    elseif (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(${_module_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/we4715>)
    endif()

    # setup the target
    set (_libs "")
    foreach (value ${ARGN})
        set(_libs "${_libs};${value}")
    endforeach (value)

    # add pthread library on Windows
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
        set(_libs "${_libs};pthread")
    endif()

    # add additional libraries
    if(DEFINED QORE_POST_LIBS)
        foreach (value ${QORE_POST_LIBS})
            set(_libs "${_libs};${value}")
        endforeach (value)
    endif()

    # set install target dir
    set(_mod_target_dir ${QORE_MODULES_DIR}${_install_suffix})

    set_target_properties(${_module_name} PROPERTIES PREFIX "" SUFFIX "-api-${QORE_API_VERSION}.qmod")
    qore_remove_stale_module_api_files(${_module_name})

    # issue #3802: do not link with the qore library
    target_link_libraries(${_module_name} ${_libs})

    # ensure that modules use dynamic lookups; works with g++ & clang++
    if(CMAKE_HOST_APPLE)
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -Wl,-undefined -Wl,dynamic_lookup")
    endif(CMAKE_HOST_APPLE)

    # a module's calls of its own functions bind to its own definitions (qore#9078): the instances of C++ templates
    # (std::regex, for example) are exported with default visibility, which the libstdc++ headers give the std
    # namespace whatever -fvisibility is, and a call of one from the module is otherwise bound at run time to the
    # first definition in the global scope, where the libraries that qore depends on come before the module: libLLVM,
    # built without exceptions, has instances of std::regex whose errors call abort(), so an invalid regular
    # expression in a JSON schema ended the process.  Linux only: on macOS dyld coalesces exported weak definitions
    # across images, but libc++ hides most functions of its templates and the libLLVM checked (MacPorts LLVM 22)
    # exports no std::regex symbols.  -DQORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS=0 links the modules without the option;
    # a module built with older macros keeps its exposure until it is rebuilt; see design/libqore-symbol-binding.md
    if (NOT DEFINED QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS)
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
                OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
            include(CheckCXXSourceCompiles)
            include(CMakePushCheckState)
            # the check state of the project that calls the macro is kept: a macro runs in the caller's scope
            cmake_push_check_state(RESET)
            set(CMAKE_REQUIRED_LINK_OPTIONS -shared -Wl,-Bsymbolic-functions)
            check_cxx_source_compiles("int qore_module_symbolic_check() { return 0; }"
                QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS)
            cmake_pop_check_state()
        else()
            set(QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS 0 CACHE INTERNAL "")
        endif()
    endif()
    if (QORE_MODULE_HAVE_BSYMBOLIC_FUNCTIONS)
        target_link_options(${_module_name} PRIVATE -Wl,-Bsymbolic-functions)
    endif()

    # NOTE: install(TARGETS) for a shared module already unlinks-then-writes a
    # NEW inode on install (libqore.so itself showed "(deleted)" in the
    # rebuilt-under-a-live-process crash and did not tear), so a running
    # dlopen() keeps its old inode mapping intact.  Only the AOT .qmod path,
    # which used plain install(FILES), needed the atomic stage-and-rename
    # treatment (see QORE_INSTALL_QMOD_ATOMIC).
    install(TARGETS ${_module_name}
        DESTINATION ${_mod_target_dir}
        COMPONENT ${QORE_BINARY_MODULE_INSTALL_COMPONENT})

    if (APPLE)
        # It should allow to use full path in the module reference itself. otool -L /path/to/module.qmod, 1st line.
        # the install name is a path of the installed library, which a relative install directory names below the
        # configured prefix (qore#7849)
        if (IS_ABSOLUTE "${QORE_MODULES_DIR}")
            set_target_properties(${_module_name} PROPERTIES INSTALL_NAME_DIR ${QORE_MODULES_DIR})
        else()
            set_target_properties(${_module_name} PROPERTIES INSTALL_NAME_DIR
                "${CMAKE_INSTALL_PREFIX}/${QORE_MODULES_DIR}")
        endif()
    endif (APPLE)
    set_target_properties(${_module_name} PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)

    # uninstall
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/cmake_uninstall.cmake.in")
        # make uninstall
        CONFIGURE_FILE(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/cmake_uninstall.cmake.in"
            "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake"
            IMMEDIATE @ONLY
        )
        ADD_CUSTOM_TARGET(${_uninstall_targ}
            "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake")

        if (NOT "${_uninstall_suffix}" STREQUAL "")
            add_dependencies(uninstall ${_uninstall_targ})
        endif ()

        message(STATUS "")
        message(STATUS "Module ${_module_name} uninstall target: make uninstall")
        message(STATUS "")
    elseif (NOT "${_mod_suffix}" STREQUAL "1")
        message(WARNING "Module ${_module_name} uninstall script: no file: ${CMAKE_CURRENT_SOURCE_DIR}/cmake/cmake_uninstall.cmake.in")
    endif()

    # docs: do not try to find doxygen again when building Qore
    if (NOT "${_mod_suffix}" STREQUAL "1")
        FIND_PACKAGE(Doxygen)
    endif()
    if (DOXYGEN_FOUND)
        if (EXISTS "${QORE_USERMODULE_DOXYGEN_TEMPLATE}")
            set(CURRENT_MODULE_NAME ${_module_name})
            qore_configure_module_doxygen("${QORE_USERMODULE_DOXYGEN_TEMPLATE}" "${_working_dir}/Doxyfile")

            if (WIN32 OR MSYS OR MINGW)
                set(_qore_qjar_module_dir "${_working_dir}")
                if (DEFINED QORE_MODULE_DIR_FOR_DOCS AND NOT "${QORE_MODULE_DIR_FOR_DOCS}" STREQUAL "")
                    set(_qore_qjar_module_dir "${_qore_qjar_module_dir}\\;${QORE_MODULE_DIR_FOR_DOCS}")
                elseif (DEFINED ENV{QORE_MODULE_DIR} AND NOT "$ENV{QORE_MODULE_DIR}" STREQUAL "")
                    set(_qore_qjar_module_dir "${_qore_qjar_module_dir}\\;$ENV{QORE_MODULE_DIR}")
                endif()
            else()
                set(_qore_qjar_module_dir "${_working_dir}")
                if (NOT "${_QORE_DOCS_BUILDTREE_MODULE_PATH}" STREQUAL "")
                    set(_qore_qjar_module_dir "${_qore_qjar_module_dir}:${_QORE_DOCS_BUILDTREE_MODULE_PATH}")
                endif()
                if (DEFINED QORE_MODULE_DIR_FOR_DOCS AND NOT "${QORE_MODULE_DIR_FOR_DOCS}" STREQUAL "")
                    set(_qore_qjar_module_dir "${_qore_qjar_module_dir}:${QORE_MODULE_DIR_FOR_DOCS}")
                elseif (DEFINED ENV{QORE_MODULE_DIR} AND NOT "$ENV{QORE_MODULE_DIR}" STREQUAL "")
                    set(_qore_qjar_module_dir "${_qore_qjar_module_dir}:$ENV{QORE_MODULE_DIR}")
                endif()
            endif()
            set(_qore_qjar_env QORE_MODULE_DIR=${_qore_qjar_module_dir} QORE_DOC_DEFINES=${QORE_DOC_DEFINES})

            # QORE_DOCS_NO_CODE_HIGHLIGHT keeps doxygen's highlighting for documentation with code in other languages
            set(_qdx_post_opts)
            if (QORE_DOCS_NO_CODE_HIGHLIGHT)
                set(_qdx_post_opts --no-highlight)
            endif()

            set(_qore_binary_java_step)
            if (QORE_GENERATE_JAVA_BINDINGS)
                set(_qore_binary_java_step
                    COMMAND ${CMAKE_COMMAND} -E env ${_qore_qjar_env} ${QORE_QJAR_COMMAND} -i ${CMAKE_BINARY_DIR}/java -m ${_module_name})
            endif()

            add_custom_target(${_docs_targ}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_dox_output}
                COMMAND ${DOXYGEN_EXECUTABLE} ${_working_dir}/Doxyfile
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${_qdx_post_opts} ${_dox_output}/html ${_dox_output}/html/search
                ${_qore_binary_java_step}
                WORKING_DIRECTORY ${_working_dir}
                COMMENT "Generating API documentation with Doxygen"
                VERBATIM
            )
            add_dependencies(${_docs_targ} ${_module_name})
            if (QORE_GENERATE_JAVA_BINDINGS)
                _qore_java_bindings_clean(${_docs_targ})
            endif()
            if ("${_mod_suffix}" STREQUAL "2")
                qore_install_module_doxygen_tag("${_module_name}" "${_working_dir}/${_module_name}.tag")
            endif()
            if ("${_mod_suffix}" STREQUAL "1")
                # Bundled binary modules read qore.tag too. Serialize them after its initial
                # generation, just like user modules, so parallel docs never read stale/partial tags.
                add_dependencies(${_docs_targ} docs-lang)
            endif()

            if (NOT "${_extra_docs_targ}" STREQUAL "")
                add_custom_target(${_extra_docs_targ})
                add_dependencies(${_extra_docs_targ} ${_docs_targ})
            endif ()

            if (NOT "${_mod_suffix}" STREQUAL "")
                add_dependencies(docs ${_docs_targ})
            endif ()

            message(STATUS "")
            message(STATUS "Module ${_module_name} documentation target: make docs")
            message(STATUS "")
        else()
            message(WARNING "User module doxygen template file does not exist: ${QORE_USERMODULE_DOXYGEN_TEMPLATE}")
        endif()
    else (DOXYGEN_FOUND)
        message(WARNING "Doxygen not found. Documentation won't be built.")
    endif (DOXYGEN_FOUND)
ENDMACRO (QORE_BINARY_MODULE_INTERN2)

# Sets _out_var to install-time code giving the installed path of _relative_path below _base_dir, without
# $ENV{DESTDIR}; _base_dir is absolute or relative to CMAKE_INSTALL_PREFIX.  This is the path file(INSTALL) lists in
# the install manifest.
MACRO (QORE_AOT_INSTALLED_PATH _out_var _base_dir _relative_path)
    if (IS_ABSOLUTE "${_base_dir}")
        set(${_out_var} "${_base_dir}/${_relative_path}")
    else()
        set(${_out_var} "\${CMAKE_INSTALL_PREFIX}/${_base_dir}/${_relative_path}")
    endif()
ENDMACRO (QORE_AOT_INSTALLED_PATH)

MACRO (QORE_AOT_APPEND_INSTALL_REMOVE_PATH _out_var _base_dir _relative_path)
    QORE_AOT_INSTALLED_PATH(_qore_aot_remove_path "${_base_dir}" "${_relative_path}")
    string(APPEND ${_out_var} "  \"\$ENV{DESTDIR}${_qore_aot_remove_path}\"\n")
ENDMACRO (QORE_AOT_APPEND_INSTALL_REMOVE_PATH)

# Sets _out_var to TRUE when user modules are AOT-compiled, i.e. when QORE_USER_MODULE() and
# QORE_EXTERNAL_USER_MODULE() emit QORE_USER_MODULE_AOT_RULES() for them, and to FALSE otherwise
FUNCTION (QORE_USER_MODULE_AOT_ENABLED _out_var)
    if (QORE_BUILD_AOT_MODULES AND (TARGET qcc OR DEFINED QORE_QCC_EXECUTABLE))
        set(${_out_var} TRUE PARENT_SCOPE)
    else()
        set(${_out_var} FALSE PARENT_SCOPE)
    endif()
ENDFUNCTION (QORE_USER_MODULE_AOT_ENABLED)

# Sets _out_var to the directory QORE_USER_MODULE_AOT_RULES() installs user module .qmods into, absolute or
# relative to CMAKE_INSTALL_PREFIX
FUNCTION (QORE_AOT_QMOD_INSTALL_DIR _out_var)
    if (DEFINED QORE_AOT_MODULES_DIR)
        set(${_out_var} "${QORE_AOT_MODULES_DIR}" PARENT_SCOPE)
    elseif (DEFINED QORE_MODULES_DIR)
        set(${_out_var} "${QORE_MODULES_DIR}" PARENT_SCOPE)
    else()
        set(${_out_var} "${QORE_USER_MODULES_DIR}" PARENT_SCOPE)
    endif()
ENDFUNCTION (QORE_AOT_QMOD_INSTALL_DIR)

# Removes installed .qmods that would be loaded instead of the module sources installed with them
#
# Installing a module's sources removes any .qmod of the module below _base_dir, since an installed .qmod is loaded
# in preference to the sources beside it and could be older than them (from an earlier AOT build, an older layout,
# or a build that no longer compiles the module).
#
# The .qmod the module's own AOT rule publishes is the exception when the same install also runs that rule: then
# QORE_INSTALL_QMOD_ATOMIC() replaces it if it changed and leaves it alone if it did not, and removing it here first
# would rewrite every installed .qmod on every install.  It is removed here only by an install of a single component
# other than the qmod install component (QORE_QMOD_INSTALL_COMPONENT), which installs the sources without their
# .qmod.
FUNCTION (QORE_AOT_REMOVE_STALE_SOURCE_QMOD_INSTALL_RULES _name _is_dir _base_dir)
    set(_qore_aot_remove_component_args "")
    if (ARGC GREATER 3 AND NOT "${ARGV3}" STREQUAL "")
        set(_qore_aot_remove_component_args COMPONENT ${ARGV3})
    endif()
    # the installed path of the .qmod the module's AOT rule publishes, if it has one
    set(_qore_aot_published_qmod "")
    QORE_USER_MODULE_AOT_ENABLED(_qore_aot_enabled)
    if (_qore_aot_enabled)
        QORE_AOT_QMOD_INSTALL_DIR(_qore_aot_qmod_dir)
        if (${_is_dir})
            set(_qore_aot_published_qmod "${_qore_aot_qmod_dir}/${_name}/${_name}.qmod")
        else()
            set(_qore_aot_published_qmod "${_qore_aot_qmod_dir}/${_name}.qmod")
        endif()
    endif()
    # a depfile and its fingerprints describe the built module; installed beside a copy, they are stale
    set(_qore_aot_candidates "${_name}.qmod" "${_name}.qmod.d" "${_name}.qmod.d.fingerprints")
    if (${_is_dir})
        list(APPEND _qore_aot_candidates "${_name}/${_name}.qmod" "${_name}/${_name}.qmod.d"
            "${_name}/${_name}.qmod.d.fingerprints")
    endif()
    set(_qore_aot_stale_source_qmods "")
    set(_qore_aot_published_source_qmods "")
    foreach (_qore_aot_candidate IN LISTS _qore_aot_candidates)
        if ("${_base_dir}/${_qore_aot_candidate}" STREQUAL "${_qore_aot_published_qmod}")
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
                _qore_aot_published_source_qmods "${_base_dir}" "${_qore_aot_candidate}")
        else()
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
                _qore_aot_stale_source_qmods "${_base_dir}" "${_qore_aot_candidate}")
        endif()
    endforeach()
    install(CODE "file(REMOVE\n${_qore_aot_stale_source_qmods})"
        ${_qore_aot_remove_component_args})
    if (NOT "${_qore_aot_published_source_qmods}" STREQUAL "")
        install(CODE "if (CMAKE_INSTALL_COMPONENT
        AND NOT CMAKE_INSTALL_COMPONENT STREQUAL \"${QORE_QMOD_INSTALL_COMPONENT}\")
    file(REMOVE\n${_qore_aot_published_source_qmods})
endif()"
            ${_qore_aot_remove_component_args})
    endif()
ENDFUNCTION (QORE_AOT_REMOVE_STALE_SOURCE_QMOD_INSTALL_RULES)

MACRO (QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL _name _is_dir)
    QORE_AOT_REMOVE_STALE_SOURCE_QMOD_INSTALL_RULES(
        ${_name} ${_is_dir} "${QORE_USER_MODULES_DIR}" ${QORE_QM_SOURCE_INSTALL_COMPONENT})
    if (DEFINED QORE_AOT_MODULES_DIR
            AND NOT "${QORE_AOT_MODULES_DIR}" STREQUAL "${QORE_USER_MODULES_DIR}")
        QORE_AOT_REMOVE_STALE_SOURCE_QMOD_INSTALL_RULES(
            ${_name} ${_is_dir} "${QORE_AOT_MODULES_DIR}" ${QORE_QM_SOURCE_INSTALL_COMPONENT})
    endif()
ENDMACRO (QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL)

# Adds the install rule that reports the message catalogs left beside a user module's installed sources
#
# A module's catalogs are installed only into the catalog tree (QORE_INSTALL_USER_MODULE_CATALOGS()): i18n/ is never
# installed beside the module's sources (QORE_USER_MODULE_RESOURCE_DIRS()), and catalogs are never looked up there
# (the i18n module searches QORE_CATALOG_DIR).  A catalog directory beside the installed sources is what a copy of the
# source tree (such as an rsync of qlib/ by an older copy-qore-modules, which now removes its own) left there: no
# install updates it, so it holds catalogs older than the installed ones (qore#8869).  The install of the module's
# sources reports one that exists, <name>/i18n (a split-dir module) or <name>.i18n (a flat module), below
# QORE_USER_MODULES_DIR and below QORE_AOT_MODULES_DIR if it is another directory, but never removes it: the module
# directory, or a directory above it, can be a link to a source tree, whose catalogs are the module's sources.
#
# Param #1: the module's name
FUNCTION (QORE_REPORT_MODULE_DIR_CATALOGS_INSTALL_RULE _name)
    set(_qore_module_dir_catalogs "")
    set(_qore_module_dir_catalog_bases "${QORE_USER_MODULES_DIR}")
    if (DEFINED QORE_AOT_MODULES_DIR
            AND NOT "${QORE_AOT_MODULES_DIR}" STREQUAL "${QORE_USER_MODULES_DIR}")
        list(APPEND _qore_module_dir_catalog_bases "${QORE_AOT_MODULES_DIR}")
    endif()
    foreach (_qore_module_dir_catalog_base IN LISTS _qore_module_dir_catalog_bases)
        # the installed Qore's configuration gives the module directory with a trailing slash
        string(REGEX REPLACE "(.)/+$" "\\1" _qore_module_dir_catalog_base "${_qore_module_dir_catalog_base}")
        foreach (_qore_module_dir_catalog IN ITEMS "${_name}/i18n" "${_name}.i18n")
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(_qore_module_dir_catalogs
                "${_qore_module_dir_catalog_base}" "${_qore_module_dir_catalog}")
        endforeach()
    endforeach()
    install(CODE "foreach (_qore_module_dir_catalog\n${_qore_module_dir_catalogs})
    if (EXISTS \"\${_qore_module_dir_catalog}\" OR IS_SYMLINK \"\${_qore_module_dir_catalog}\")
        message(STATUS \"Unused module catalogs beside the installed sources: \${_qore_module_dir_catalog} (Qore reads \"
            \"catalogs only from its catalog directory and no install updates these; remove them if they are a stale \"
            \"copy, not a source tree)\")
    endif()
endforeach()"
        COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
ENDFUNCTION (QORE_REPORT_MODULE_DIR_CATALOGS_INSTALL_RULE)

# Sets _installing_var and _up_to_date_var to install-time code reporting the
# path given by the install-time expression _path the way CMake's own install
# rules report what they install: "Installing:" for a path that is written and
# "Up-to-date:" for one that is left alone.  CMAKE_INSTALL_MESSAGE is followed
# as by install(): ALWAYS (the default) reports both, LAZY reports only what is
# written, and NEVER reports nothing.
FUNCTION (QORE_INSTALL_REPORT_CODE _installing_var _up_to_date_var _path)
    set(_qore_report_installing "message(STATUS \"Installing: ${_path}\")")
    set(_qore_report_up_to_date "message(STATUS \"Up-to-date: ${_path}\")")
    if ("${CMAKE_INSTALL_MESSAGE}" STREQUAL "NEVER")
        set(_qore_report_installing "")
        set(_qore_report_up_to_date "")
    elseif ("${CMAKE_INSTALL_MESSAGE}" STREQUAL "LAZY")
        set(_qore_report_up_to_date "")
    endif()
    set(${_installing_var} "${_qore_report_installing}" PARENT_SCOPE)
    set(${_up_to_date_var} "${_qore_report_up_to_date}" PARENT_SCOPE)
ENDFUNCTION (QORE_INSTALL_REPORT_CODE)

# Sets _out_var to install-time code making _link_name in the installed directory _link_dir a relative symbolic link to
# the installed directory _target_dir; _link_dir and _target_dir are install-time path expressions without
# $ENV{DESTDIR} (see QORE_AOT_INSTALLED_PATH), so the link survives DESTDIR staging and prefix relocation.
#
# A link that already points there is left alone, like an unchanged file is by install(), and reported as
# "Up-to-date:"; anything else in its place is replaced and reported as "Installing:" (see QORE_INSTALL_REPORT_CODE).
# Either way the link is listed in the install manifest, as install() lists the links it installs.
FUNCTION (QORE_INSTALL_DIR_LINK_CODE _out_var _link_dir _link_name _target_dir)
    QORE_INSTALL_REPORT_CODE(_qore_link_installing _qore_link_up_to_date "\${_qore_link}")
    set(${_out_var} "set(_qore_link_dir \"${_link_dir}\")
file(RELATIVE_PATH _qore_link_rel \"\${_qore_link_dir}\" \"${_target_dir}\")
set(_qore_link \"\$ENV{DESTDIR}\${_qore_link_dir}/${_link_name}\")
list(APPEND CMAKE_INSTALL_MANIFEST_FILES \"\${_qore_link_dir}/${_link_name}\")
set(_qore_link_current \"\")
if (IS_SYMLINK \"\${_qore_link}\")
    file(READ_SYMLINK \"\${_qore_link}\" _qore_link_current)
endif()
if (\"\${_qore_link_current}\" STREQUAL \"\${_qore_link_rel}\")
    ${_qore_link_up_to_date}
else()
    ${_qore_link_installing}
    file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${_qore_link_dir}\")
    file(REMOVE_RECURSE \"\${_qore_link}\")
    file(CREATE_LINK \"\${_qore_link_rel}\" \"\${_qore_link}\" SYMBOLIC)
endif()" PARENT_SCOPE)
ENDFUNCTION (QORE_INSTALL_DIR_LINK_CODE)

# Atomically publish a built AOT .qmod into its install location.
#
# CMake's plain install(FILES) copies file content into the destination path.
# On some filesystems (notably overlayfs on containerized dev/CI nodes) this
# rewrites the EXISTING destination inode in place.  A process that already has
# the old .qmod dlopen()'d holds a MAP_PRIVATE mapping of that inode; an
# in-place rewrite tears the mapping -- clean text pages re-fault to the new
# bytes while the relocated GOT/PLT pages keep the old copy.  AOT code then
# calls a libqore runtime helper through an un-relocated PLT slot, jumps to a
# garbage (link-time) address and SIGSEGVs.  Reusing a freed inode can also
# make glibc's dlopen() dedup (keyed on dev+inode) return a stale,
# already-relocated link_map for the new file, with the same result.
#
# Publishing via a freshly-created temp file in the destination directory
# followed by rename(2) guarantees:
#   * the new .qmod always gets a brand-new inode the running process never
#     mapped (defeats both the torn-mapping and the dlopen inode-reuse paths);
#   * the swap is atomic, so a concurrent dlopen() never observes a partial
#     file (also closes the overlayfs truncated-read window);
#   * the old inode is unlinked but kept alive by any live mapping, so already
#     running services keep working on the old code until they reload.
#
# This only matters for development installs over a live tree (production
# installs modules before starting the process), so the extra copy is cheap.
#
# An installed .qmod that is byte-identical to the built one is left alone: no
# copy and no rename, so its inode and modification time are unchanged and
# anything that decides from file times whether a module changed (such as a
# provider index built from the installed modules) sees no change.  CMake's own
# install(FILES) skips a file by its modification time instead, which the copy
# here does not preserve.  A symbolic link at the destination is replaced by the
# module, like a file whose content differs.
#
# Either way the .qmod is listed in the install manifest (install_manifest.txt)
# as file(INSTALL) lists what it installs, without DESTDIR, so `make uninstall`
# removes it, and it is reported as "Installing:" or "Up-to-date:" following
# CMAKE_INSTALL_MESSAGE.
#
# _src        absolute path of the built .qmod in the build tree
# _dest_dir   install directory (absolute, or relative to CMAKE_INSTALL_PREFIX)
# _dest_name  installed file name (e.g. <name>.qmod)
# _component  install component (may be empty)
FUNCTION (QORE_INSTALL_QMOD_ATOMIC _src _dest_dir _dest_name _component)
    QORE_AOT_INSTALLED_PATH(_qore_qmod_file "${_dest_dir}" "${_dest_name}")
    set(_qore_qmod_component_args "")
    if (NOT "${_component}" STREQUAL "")
        set(_qore_qmod_component_args COMPONENT ${_component})
    endif()
    QORE_INSTALL_REPORT_CODE(_qore_qmod_installing _qore_qmod_up_to_date "\${_qore_qmod_dst}")
    install(CODE "
set(_qore_qmod_dst \"\$ENV{DESTDIR}${_qore_qmod_file}\")
set(_qore_qmod_tmp \"\${_qore_qmod_dst}.inst.tmp\")
list(APPEND CMAKE_INSTALL_MANIFEST_FILES \"${_qore_qmod_file}\")
file(REMOVE \"\${_qore_qmod_tmp}\")
set(_qore_qmod_rc 1)
if (EXISTS \"\${_qore_qmod_dst}\" AND NOT IS_SYMLINK \"\${_qore_qmod_dst}\"
        AND NOT IS_DIRECTORY \"\${_qore_qmod_dst}\")
    execute_process(COMMAND \"\${CMAKE_COMMAND}\" -E compare_files \"${_src}\" \"\${_qore_qmod_dst}\"
        RESULT_VARIABLE _qore_qmod_rc OUTPUT_QUIET ERROR_QUIET)
endif()
if (_qore_qmod_rc EQUAL 0)
    ${_qore_qmod_up_to_date}
else()
    ${_qore_qmod_installing}
    get_filename_component(_qore_qmod_dir \"\${_qore_qmod_dst}\" DIRECTORY)
    file(MAKE_DIRECTORY \"\${_qore_qmod_dir}\")
    # Stage the new bytes into a fresh inode in the destination directory, then
    # atomically rename(2) it onto the final name.  cmake -E copy (rather than
    # file(COPY_FILE), which needs CMake 3.21) keeps this working at the declared
    # 3.14 floor.  Staging in the same directory keeps src and dst on one
    # filesystem so the rename is a single atomic inode swap.
    execute_process(COMMAND \"\${CMAKE_COMMAND}\" -E copy \"${_src}\" \"\${_qore_qmod_tmp}\"
        RESULT_VARIABLE _qore_qmod_rc)
    if (NOT _qore_qmod_rc EQUAL 0)
        message(FATAL_ERROR \"failed to stage AOT qmod '${_src}' -> '\${_qore_qmod_tmp}': \${_qore_qmod_rc}\")
    endif()
    file(RENAME \"\${_qore_qmod_tmp}\" \"\${_qore_qmod_dst}\")
endif()
" ${_qore_qmod_component_args})
ENDFUNCTION (QORE_INSTALL_QMOD_ATOMIC)

# Returns the resource subdirectories of a split-dir user module
#
# A module that reads data relative to get_script_dir() finds it in these subdirectories, so they are installed
# beside the module's sources and made available beside its AOT .qmod as well.  A resource subdirectory is any
# subdirectory of the module's directory that holds no Qore sources (*.qm, *.qc), except those with their own
# rules: jar/ (Java archives, see QORE_USER_MODULE_AOT_RULES) and i18n/ (message catalogs, installed into the
# catalog tree by QORE_INSTALL_USER_MODULE_CATALOGS); hidden directories are skipped.
#
# Param #1: the name of the variable receiving the list of subdirectory names
# Param #2: the module's source directory
FUNCTION (QORE_USER_MODULE_RESOURCE_DIRS _out _source_root)
    set(_rv "")
    file(GLOB _children LIST_DIRECTORIES true RELATIVE "${_source_root}" "${_source_root}/*")
    # Adding a resource directory re-runs configure, like the module's source glob.  The glob that watches for it
    # lists what the subdirectories hold, not the module directory itself: the build links the module's AOT qmod into
    # that directory (<name>/<name>.qmod, QORE_AOT_LINK_SOURCE_MODULES), so a CONFIGURE_DEPENDS glob of it found a
    # new file after every configure that preceded a build, and the next build configured again.  A resource
    # directory without files has nothing to make available.
    file(GLOB _qore_resource_dir_files LIST_DIRECTORIES true CONFIGURE_DEPENDS "${_source_root}/*/*")
    foreach(_child ${_children})
        if (NOT IS_DIRECTORY "${_source_root}/${_child}" OR _child STREQUAL "jar" OR _child STREQUAL "i18n"
                OR _child MATCHES "^\\.")
            continue()
        endif()
        file(GLOB_RECURSE _child_sources "${_source_root}/${_child}/*.qm" "${_source_root}/${_child}/*.qc")
        if (NOT _child_sources)
            list(APPEND _rv "${_child}")
        endif()
    endforeach()
    set(${_out} "${_rv}" PARENT_SCOPE)
ENDFUNCTION (QORE_USER_MODULE_RESOURCE_DIRS)

# Sets up the qmod build cache (design/qmod-build-cache.md) when QORE_QMOD_CACHE_DIR is set: the
# qore-qmod-cache-context target, which writes the build context before any qmod, and QORE_QMOD_CACHE_LAUNCHER, which
# QORE_USER_MODULE_AOT_RULES() puts before the qcc command of each module so that the module is looked up in the cache
# in QORE_QMOD_CACHE_DIR (and then in the caches of QORE_QMOD_CACHE_READ_DIRS, which are never written to) before qcc
# compiles it, and stored in QORE_QMOD_CACHE_DIR after a compile.  The arguments are the module
# loader's standard module directories.  Uses QCC_FORMAT_STAMP, QORE_AOT_PROBE_STAMP (if defined),
# QORE_QM_METADATA_ENV and qcc (the target, or QORE_QCC_EXECUTABLE); QORE_QMOD_CACHE_TOOL names the cache tool
# (default: tools/qore-qmod-cache.py of the source tree).  Without QORE_QMOD_CACHE_DIR it does nothing.
MACRO (QORE_QMOD_CACHE_SETUP)
    unset(QORE_QMOD_CACHE_LAUNCHER)
    if (QORE_QMOD_CACHE_DIR)
        find_package(Python3 3.6 COMPONENTS Interpreter REQUIRED)
        if (NOT QORE_QMOD_CACHE_TOOL)
            set(QORE_QMOD_CACHE_TOOL ${CMAKE_SOURCE_DIR}/tools/qore-qmod-cache.py)
        endif()
        QORE_GET_QCC_COMMAND(_qore_qmod_cache_qcc)
        set(QORE_QMOD_CACHE_CONTEXT ${CMAKE_BINARY_DIR}/qmod-cache-context.json)
        set(_qore_qmod_cache_inputs --input=${QCC_FORMAT_STAMP} --input=${CMAKE_BINARY_DIR}/aot-link.conf)
        if (DEFINED QORE_EXTERNAL_MODULE_DIRS_FILE)
            list(APPEND _qore_qmod_cache_inputs --input=${QORE_EXTERNAL_MODULE_DIRS_FILE})
        endif()
        if (DEFINED QORE_AOT_PROBE_STAMP)
            list(APPEND _qore_qmod_cache_inputs --input=${QORE_AOT_PROBE_STAMP})
        endif()
        # runs in every build, before any qmod: the context is computed from file contents, and rewritten only when
        # it changes
        add_custom_target(qore-qmod-cache-context
            COMMAND ${CMAKE_COMMAND} -E env ${QORE_QM_METADATA_ENV}
                ${Python3_EXECUTABLE} -I ${QORE_QMOD_CACHE_TOOL} context
                --source-dir=${CMAKE_SOURCE_DIR} --build-dir=${CMAKE_BINARY_DIR} --qcc=${_qore_qmod_cache_qcc}
                ${_qore_qmod_cache_inputs} --output=${QORE_QMOD_CACHE_CONTEXT}
            BYPRODUCTS ${QORE_QMOD_CACHE_CONTEXT}
            COMMENT "Computing the qmod build cache context"
            VERBATIM)
        foreach(_qore_qmod_cache_dep qcc qcc-format-version qore-aot-runtime-identity)
            if (TARGET ${_qore_qmod_cache_dep})
                add_dependencies(qore-qmod-cache-context ${_qore_qmod_cache_dep})
            endif()
        endforeach()
        set(QORE_QMOD_CACHE_LAUNCHER ${Python3_EXECUTABLE} -I ${QORE_QMOD_CACHE_TOOL} exec
            --cache-dir=${QORE_QMOD_CACHE_DIR} --context=${QORE_QMOD_CACHE_CONTEXT} --build-dir=${CMAKE_BINARY_DIR})
        # caches of a more trusted level, read after QORE_QMOD_CACHE_DIR and never written to
        foreach(_qore_qmod_cache_dir ${QORE_QMOD_CACHE_READ_DIRS})
            list(APPEND QORE_QMOD_CACHE_LAUNCHER --read-cache-dir=${_qore_qmod_cache_dir})
        endforeach()
        foreach(_qore_qmod_cache_dir ${ARGN})
            list(APPEND QORE_QMOD_CACHE_LAUNCHER --default-module-dir=${_qore_qmod_cache_dir})
        endforeach()
        message(STATUS "qmod build cache: ${QORE_QMOD_CACHE_DIR}")
        unset(_qore_qmod_cache_qcc)
        unset(_qore_qmod_cache_inputs)
    endif()
ENDMACRO (QORE_QMOD_CACHE_SETUP)

# The check of the AOT modules of a build against their sources and dependencies (qore#6598)
#
# make compares the modification times of the dependencies of a qmod with its own, and the module loader their
# contents (the fingerprints that qcc writes next to its depfile): a dependency replaced by a file with another
# content and an older modification time, as an install that keeps the time of the build does (cp -p, cmake
# --install), and an optional module of a failed %try-module directive that existed but could not be loaded and can
# be now, make the loader find the qmod out of date while the build does not rebuild it.  So every build runs
# `qcc --check-module-sources` once, before the qmods are compiled, with every qmod of the project
# (qore-qmod-source-check); it makes the loader's checks (qore_aot_check_module_sources()) in the environment of the
# compile and rewrites <qmod>.sources.stamp, on which the qmod depends, only for a qmod that it finds out of date.
# A qmod that cannot be checked fails the build, which names it and the dependency.  The check needs CMake 3.19
# (cmake_language(DEFER)) and a qcc that reports it in its version ("Build checks: module-sources").

# Sets _out to TRUE if the qcc command \a _qcc checks the sources of the qmods of the build
FUNCTION (_QORE_QMOD_SOURCE_CHECK_ENABLED _out _qcc)
    set(${_out} FALSE PARENT_SCOPE)
    # a build that knows that its qcc cannot check (a test's stand-in) turns it off
    if (DEFINED QORE_QMOD_SOURCE_CHECK AND NOT QORE_QMOD_SOURCE_CHECK)
        return()
    endif()
    if (CMAKE_VERSION VERSION_LESS 3.19)
        get_property(_warned GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_WARNED SET)
        if (NOT _warned)
            set_property(GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_WARNED TRUE)
            message(WARNING "the AOT modules (qmods) of this build are not checked against the contents of their "
                "dependencies, which needs CMake 3.19 or later (this is ${CMAKE_VERSION}): an incremental build may "
                "keep a qmod that the module loader finds out of date; set QORE_QMOD_SOURCE_CHECK=OFF to build "
                "without the check and without this warning")
        endif()
        return()
    endif()
    # the qcc of this build has it
    if (TARGET qcc AND "${_qcc}" STREQUAL "$<TARGET_FILE:qcc>")
        set(${_out} TRUE PARENT_SCOPE)
        return()
    endif()
    get_property(_known GLOBAL PROPERTY "QORE_QCC_SOURCE_CHECK:${_qcc}" SET)
    if (NOT _known)
        set(_enabled FALSE)
        # qcc gets none of the settings of the qmod build cache (QORE_QMOD_CACHE_*), as when the cache runs it
        execute_process(COMMAND ${CMAKE_COMMAND} -E environment OUTPUT_VARIABLE _environment)
        string(REGEX MATCHALL "(^|\n)QORE_QMOD_CACHE_[A-Za-z0-9_]*=" _names "${_environment}")
        set(_unset "")
        foreach (_name IN LISTS _names)
            string(REGEX REPLACE "^\n?([^=]*)=$" "\\1" _name "${_name}")
            list(APPEND _unset "--unset=${_name}")
        endforeach()
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E env ${_unset} ${QORE_QM_METADATA_ENV} "${_qcc}" --version
            RESULT_VARIABLE _rc
            OUTPUT_VARIABLE _version
            ERROR_QUIET
            TIMEOUT 120
        )
        if (_rc EQUAL 0 AND _version MATCHES "Build checks:[^\n]*module-sources")
            set(_enabled TRUE)
        else()
            # an older qcc: the build cannot check its qmods, which must be visible
            string(REGEX REPLACE "\n.*" "" _first_line "${_version}")
            message(WARNING "the qcc of this build ('${_qcc}', ${_first_line}) cannot check the AOT modules (qmods) "
                "against the contents of their dependencies (it does not report \"Build checks: module-sources\" "
                "with --version): an incremental build may keep a qmod that the module loader finds out of date; "
                "set QORE_QMOD_SOURCE_CHECK=OFF to build without the check and without this warning")
        endif()
        set_property(GLOBAL PROPERTY "QORE_QCC_SOURCE_CHECK:${_qcc}" ${_enabled})
    endif()
    get_property(_enabled GLOBAL PROPERTY "QORE_QCC_SOURCE_CHECK:${_qcc}")
    set(${_out} ${_enabled} PARENT_SCOPE)
ENDFUNCTION (_QORE_QMOD_SOURCE_CHECK_ENABLED)

# Checks the entries of the compile environment variable \a _var (QORE_QMOD_COMPILE_ENV or
# QORE_QMOD_COMPILE_ENV_<name>, qore#8654), each of which must be NAME=value or --unset=NAME, and appends the names
# they assign or unset to the list \a _names_out: an entry without '=' would be run by `cmake -E env` as the command
# (a value with ';' is split into two entries by CMake, and the second one normally has no '='; a value that ends with
# a backslash escapes the ';' after it, which joins it to the next entry); a newline cannot be passed to the check of
# the qmods' sources (QoreQmodSourceCheck.cmake)
FUNCTION (_QORE_QMOD_COMPILE_ENV_NAMES _var _names_out)
    set(_names ${${_names_out}})
    foreach (_entry IN LISTS ${_var})
        if ("${_entry}" STREQUAL "")
            continue()
        endif()
        # (the references in a condition are expanded before it is evaluated, so the groups are tested after it)
        set(_valid FALSE)
        # (a backslash at the end of the last entry, which escapes no ';', is tested first, as the test of the entry
        # sets the groups)
        if ("${_entry}" MATCHES "\\\\$")
        elseif ("${_entry}" MATCHES "^(--unset=)?([A-Za-z_][A-Za-z0-9_]*)(=[^\n;]*)?$")
            if ("${CMAKE_MATCH_1}" STREQUAL "")
                if (NOT "${CMAKE_MATCH_3}" STREQUAL "")
                    set(_valid TRUE)
                endif()
            elseif ("${CMAKE_MATCH_3}" STREQUAL "")
                set(_valid TRUE)
            endif()
        endif()
        if (NOT _valid)
            message(FATAL_ERROR "${_var}: invalid entry '${_entry}': each entry must be NAME=value or --unset=NAME, "
                "and a value cannot contain ';' (which separates the entries) or a newline, nor end with a backslash "
                "(which joins the entry to the next one)")
        endif()
        list(APPEND _names ${CMAKE_MATCH_2})
    endforeach()
    set(${_names_out} ${_names} PARENT_SCOPE)
ENDFUNCTION (_QORE_QMOD_COMPILE_ENV_NAMES)

# Adds the qmod \a _qmod of target \a _target, compiled in the environment \a _env (the list of its NAME=value
# entries), to the check; the check target is made at the end of the project's top-level directory, once every qmod is
# known; the qmods are checked in the environment of their compile, those with the same one together
FUNCTION (_QORE_REGISTER_QMOD_SOURCE_CHECK _target _qmod _qcc _env)
    get_property(_registered GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_QMODS SET)
    set_property(GLOBAL APPEND PROPERTY QORE_QMOD_SOURCE_CHECK_QMODS ${_qmod})
    set_property(GLOBAL PROPERTY "QORE_QMOD_SOURCE_CHECK_ENV:${_qmod}" "${_env}")
    set_property(GLOBAL APPEND PROPERTY QORE_QMOD_SOURCE_CHECK_TARGETS ${_target})
    if (NOT _registered)
        set_property(GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_QCC "${_qcc}")
        set_property(GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_ENV "${QORE_QM_METADATA_ENV}")
        set_property(GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_SCRIPT "${QORE_CMAKE_DIR}/QoreQmodSourceCheck.cmake")
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _qore_qmod_source_check_target)
    endif()
ENDFUNCTION (_QORE_REGISTER_QMOD_SOURCE_CHECK)

# Makes the target that checks every qmod of the project once in each build, before the qmods are compiled
FUNCTION (_qore_qmod_source_check_target)
    get_property(_qmods GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_QMODS)
    get_property(_targets GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_TARGETS)
    get_property(_qcc GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_QCC)
    get_property(_env GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_ENV)
    get_property(_script GLOBAL PROPERTY QORE_QMOD_SOURCE_CHECK_SCRIPT)
    list(REMOVE_DUPLICATES _qmods)
    # the qmods compiled in the environment of the first one registered (that of every qmod without
    # QORE_QMOD_COMPILE_ENV[_<name>]), and those in each other environment (qore#8654), in the order registered
    set(_default_qmods "")
    set(_groups "")
    set(_stamps "")
    foreach (_qmod IN LISTS _qmods)
        list(APPEND _stamps ${_qmod}.sources.stamp)
        get_property(_qmod_env GLOBAL PROPERTY "QORE_QMOD_SOURCE_CHECK_ENV:${_qmod}")
        if ("${_qmod_env}" STREQUAL "${_env}")
            list(APPEND _default_qmods ${_qmod})
        else()
            string(MD5 _group "${_qmod_env}")
            if (NOT _group IN_LIST _groups)
                list(APPEND _groups ${_group})
                set(_group_env_${_group} "${_qmod_env}")
                set(_group_qmods_${_group} "")
            endif()
            list(APPEND _group_qmods_${_group} ${_qmod})
        endif()
    endforeach()
    set(_check_commands "")
    if (_default_qmods)
        string(REPLACE ";" "|" _env "${_env}")
        set(_list ${CMAKE_BINARY_DIR}/qore-qmod-source-check.list)
        string(REPLACE ";" "\n" _content "${_default_qmods}")
        # rewritten only when it changes
        file(WRITE ${_list}.in "${_content}\n")
        configure_file(${_list}.in ${_list} COPYONLY)
        list(APPEND _check_commands COMMAND ${CMAKE_COMMAND} -DQCC=${_qcc} -DLIST=${_list} -DENV=${_env} -P ${_script})
    endif()
    set(_group_index 0)
    foreach (_group IN LISTS _groups)
        math(EXPR _group_index "${_group_index} + 1")
        set(_list ${CMAKE_BINARY_DIR}/qore-qmod-source-check-${_group_index}.list)
        string(REPLACE ";" "\n" _content "${_group_qmods_${_group}}")
        file(WRITE ${_list}.in "${_content}\n")
        configure_file(${_list}.in ${_list} COPYONLY)
        # one entry per line: a value may contain '|'; it cannot contain ';' or a newline
        # (_QORE_QMOD_COMPILE_ENV_NAMES())
        set(_env_file ${CMAKE_BINARY_DIR}/qore-qmod-source-check-${_group_index}.env)
        string(REPLACE ";" "\n" _content "${_group_env_${_group}}")
        file(WRITE ${_env_file}.in "${_content}")
        configure_file(${_env_file}.in ${_env_file} COPYONLY)
        list(APPEND _check_commands
            COMMAND ${CMAKE_COMMAND} -DQCC=${_qcc} -DLIST=${_list} -DENV_FILE=${_env_file} -P ${_script})
    endforeach()
    # the target runs in every build, and touches a stamp after the script, from which run_tests.sh tells whether the
    # build has a change of the script (qore#7902); keep ${_ran} out of BYPRODUCTS so Ninja implementations with
    # per-edge restat (such as Alpine's samurai) do not treat touching ${_ran} as updating ${_stamps} and rebuild
    # every qmod on an unchanged build (qore#9394)
    set(_ran ${CMAKE_BINARY_DIR}/CMakeFiles/qore-qmod-source-check.stamp)
    add_custom_target(qore-qmod-source-check
        ${_check_commands}
        COMMAND ${CMAKE_COMMAND} -E touch ${_ran}
        BYPRODUCTS ${_stamps}
        COMMENT "Checking the sources of the AOT modules"
        VERBATIM
    )
    if (TARGET qcc)
        add_dependencies(qore-qmod-source-check qcc)
    endif()
    foreach (_target IN LISTS _targets)
        if (TARGET ${_target})
            add_dependencies(${_target} qore-qmod-source-check)
        endif()
    endforeach()
ENDFUNCTION (_qore_qmod_source_check_target)

# Sets _out to _value with each ',' and '>' outside a generator expression written as $<COMMA> and $<ANGLE-R>, so that
# the value can be an argument of another generator expression (a literal comma would separate its arguments, and a
# literal '>' end it); the generator expressions of the value are kept as they are (#8654 review S12)
FUNCTION (_qore_qmod_escape_genex_argument _out _value)
    set(_rv "")
    set(_depth 0)
    string(LENGTH "${_value}" _len)
    set(_i 0)
    while (_i LESS _len)
        string(SUBSTRING "${_value}" ${_i} 2 _two)
        if ("${_two}" STREQUAL "$<")
            math(EXPR _depth "${_depth} + 1")
            string(APPEND _rv "$<")
            math(EXPR _i "${_i} + 2")
            continue()
        endif()
        string(SUBSTRING "${_value}" ${_i} 1 _c)
        if (_depth GREATER 0)
            if ("${_c}" STREQUAL ">")
                math(EXPR _depth "${_depth} - 1")
            endif()
        elseif ("${_c}" STREQUAL ",")
            set(_c "$<COMMA>")
        elseif ("${_c}" STREQUAL ">")
            set(_c "$<ANGLE-R>")
        endif()
        string(APPEND _rv "${_c}")
        math(EXPR _i "${_i} + 1")
    endwhile()
    set(${_out} "${_rv}" PARENT_SCOPE)
ENDFUNCTION (_qore_qmod_escape_genex_argument)

# Emit AOT-build rules for a user module producing a .qmod via qcc.
#
# Gated on QORE_BUILD_AOT_MODULES; uses the in-tree qcc target when building
# Qore itself, and QORE_QCC_EXECUTABLE from QoreConfig.cmake for external
# binary module builds.
#
# Args (positional):
#   _name        module base name (e.g. Util, DataProvider)
#   _is_dir      "1" for split-dir modules (qlib/<name>/), "0" for single-file
#   _source_root for _is_dir=1: absolute path to the module directory
#                for _is_dir=0: absolute path to the primary .qm file
# Variadic:     absolute paths of all .qm + .qc source files in the module
#
# The .qmod lands in ${QORE_AOT_MODULES_DIR} at install time.  Core qlib uses
# the versioned arch-specific module directory, while external module builds
# default to their arch-specific module directory from QoreConfig.cmake.
MACRO (QORE_USER_MODULE_AOT_RULES _name _is_dir _source_root)
    if (TARGET qcc)
        set(_qore_qcc_command $<TARGET_FILE:qcc>)
    elseif (DEFINED QORE_QCC_EXECUTABLE)
        set(_qore_qcc_command ${QORE_QCC_EXECUTABLE})
    else()
        message(FATAL_ERROR "QORE_BUILD_AOT_MODULES=ON requires qcc or QORE_QCC_EXECUTABLE")
    endif()

    # The qcc AOT compile below runs under ${QORE_QM_METADATA_ENV}, whose
    # QORE_MODULE_DIR must include this build's own modules so that a module
    # which %requires a sibling built earlier in the SAME tree (e.g. a
    # provider module requiring its loader module) can resolve it at AOT
    # parse time.  QORE_EXTERNAL_BINARY_MODULE sets this env, but a pure-Qore
    # user-module repo (no binary module) never calls it, leaving the env
    # unset -- qcc then sees only the installed module path, which does not
    # yet contain the just-built sibling, and fails with LOAD-MODULE-ERROR.
    # Default the env here (mirroring the binary-module path) so in-tree
    # siblings resolve through the build qlib-qmod dir ahead of dependents
    # (the qmod target dependency added in QORE_USER_MODULE guarantees the
    # ordering).
    if (NOT DEFINED QORE_QM_METADATA_ENV)
        # qlib-qmod is where each sibling's AOT qmod is emitted
        # (<dir>/<name>/<name>.qmod).  Include qlib-qmod explicitly so
        # resolution does not depend on generated source-tree symlinks.
        set(_qore_user_module_path
            "${CMAKE_SOURCE_DIR}/qlib:${CMAKE_BINARY_DIR}/qlib-qmod:${CMAKE_BINARY_DIR}")
        # in-tree binary modules must come first so that a user module which %requires one
        # resolves the just-built copy rather than the one installed on the system
        QORE_GET_BINARY_MODULE_PATH(_qore_user_binary_module_path)
        if (NOT "${_qore_user_binary_module_path}" STREQUAL "")
            set(_qore_user_module_path
                "${_qore_user_binary_module_path}:${_qore_user_module_path}")
        endif()
        unset(_qore_user_binary_module_path)
        if (DEFINED QORE_BUILDTREE_USER_MODULE_PATH
                AND NOT "${QORE_BUILDTREE_USER_MODULE_PATH}" STREQUAL "")
            set(_qore_user_module_path
                "${_qore_user_module_path}:${QORE_BUILDTREE_USER_MODULE_PATH}")
        endif()
        QORE_GET_AOT_LIBRARY_PATH(_qore_user_library_path)
        set(QORE_QM_METADATA_ENV
            "QORE_MODULE_DIR=${_qore_user_module_path}"
            "QORE_INCLUDE_DIR="
            "LD_LIBRARY_PATH=${_qore_user_library_path}")
        unset(_qore_user_module_path)
        unset(_qore_user_library_path)
    endif()

    if (NOT DEFINED QCC_FORMAT_STAMP)
        # A standalone module is built by the build-tree owner. Its install target can run as a different user:
        # building "all" there would regenerate the stamp and compiled modules with that user's permissions.
        # Leave an embedding project's install target and any explicit generator setting to the caller.
        if (PROJECT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND NOT DEFINED CMAKE_SKIP_INSTALL_ALL_DEPENDENCY)
            set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY ON CACHE BOOL "Install built module files without rebuilding all")
        endif ()
        # A module built outside the Qore source tree: every AOT .qmod depends on this stamp, which is rewritten
        # whenever qcc, the Qore library or the installed qcc format fingerprint changes.  qcc itself is not always
        # relinked or reinstalled when a new Qore library is installed, so depending on the qcc executable alone left
        # qmods compiled for the previous library, which the new library refuses.  The stamp records the AOT runtime
        # identity that qcc reports in the AOT environment, and the build fails clearly when qcc reports none.
        set(QCC_FORMAT_STAMP ${CMAKE_BINARY_DIR}/qcc-format.stamp)
        set(_qore_qcc_stamp_deps ${_qore_qcc_command})
        if (DEFINED QORE_LIBRARY AND IS_ABSOLUTE "${QORE_LIBRARY}" AND EXISTS "${QORE_LIBRARY}")
            list(APPEND _qore_qcc_stamp_deps ${QORE_LIBRARY})
        endif()
        if (DEFINED QORE_QCC_FORMAT_STAMP AND EXISTS "${QORE_QCC_FORMAT_STAMP}")
            list(APPEND _qore_qcc_stamp_deps ${QORE_QCC_FORMAT_STAMP})
        endif()
        string(REPLACE ";" "|" _qore_qcc_stamp_env "${QORE_QM_METADATA_ENV}")
        add_custom_command(
            OUTPUT ${QCC_FORMAT_STAMP}
            COMMAND ${CMAKE_COMMAND}
                "-DQCC=${_qore_qcc_command}"
                "-DENV=${_qore_qcc_stamp_env}"
                "-DLIBRARY=${QORE_LIBRARY}"
                "-DOUTPUT=${QCC_FORMAT_STAMP}"
                -P ${QORE_CMAKE_DIR}/QoreWriteQccRuntimeStamp.cmake
            DEPENDS ${_qore_qcc_stamp_deps} ${QORE_CMAKE_DIR}/QoreWriteQccRuntimeStamp.cmake
            COMMENT "Updating qcc format-version stamp"
            VERBATIM
        )
        unset(_qore_qcc_stamp_deps)
        unset(_qore_qcc_stamp_env)
        if (NOT TARGET qcc-format-version)
            add_custom_target(qcc-format-version DEPENDS ${QCC_FORMAT_STAMP})
        endif()
    endif()
    if (NOT DEFINED QORE_AOT_LINK_SOURCE_MODULES)
        # Default ON: the in-tree test suite anchors module lookup at the source
        # qlib/ directory, so without these qlib/<name>.qmod -> built-qmod symlinks
        # every .qm module loads as slow source-parse instead of the AOT artifact.
        # (This silently defaulted OFF after the macro rewrite, regressing in-tree
        # AOT module load times ~20x; develop has always defaulted this ON.)
        set(QORE_AOT_LINK_SOURCE_MODULES ON)
    endif()
    QORE_AOT_QMOD_INSTALL_DIR(_qmod_install_dir)

    # Split-dir modules emit `build/qlib-qmod/<name>/<name>.qmod` and copy
    # sibling resources (logo SVGs, asyncapi YAMLs, etc.) into the same
    # directory so that `get_script_dir()` during AOT init resolves to a
    # directory containing those resources.  Constants like
    # `const FooLogo = File::readTextFile(get_script_dir() + "/foo-logo.svg")`
    # fire during `qore_aot_module_ns_init` under a
    # ProgramThreadCountContextHelper that points at the module's own
    # Program — whose script_dir is the .qmod's directory.  A flat qmod
    # without sibling resources would hit FILE-OPEN2-ERROR and raise
    # AOT-PENDING-CONSTANT on every downstream `registerApp(...)` call.
    # Single-file modules (no subdir) have no resources, so they keep the
    # flat layout.
    set(_qmod_flat_dir ${CMAKE_BINARY_DIR}/qlib-qmod)
    if (${_is_dir})
        set(_qmod_out_dir ${_qmod_flat_dir}/${_name})
        set(_qmod_source_link ${CMAKE_SOURCE_DIR}/qlib/${_name}/${_name}.qmod)
    else()
        set(_qmod_out_dir ${_qmod_flat_dir})
        set(_qmod_source_link ${CMAKE_SOURCE_DIR}/qlib/${_name}.qmod)
    endif()
    set(_qmod_out ${_qmod_out_dir}/${_name}.qmod)
    file(MAKE_DIRECTORY ${_qmod_out_dir})

    # One-shot cleanup of stale flat artifacts from the pre-subdir layout
    # (cmake commit that moved split-dir qmods into subdirs).  Without this,
    # ModuleManager::loadModuleIntern finds `<dir>/<name>.qmod` first
    # (flat takes precedence in the search order) and loads the stale
    # pre-fix qmod instead of the current subdir one.  Runs at configure
    # time; `file(REMOVE)` is a no-op on nonexistent paths, so it's
    # idempotent across clean configures.
    if (${_is_dir})
        file(REMOVE
            "${_qmod_flat_dir}/${_name}.qmod"
            "${_qmod_flat_dir}/${_name}.qmod.d"
            "${CMAKE_SOURCE_DIR}/qlib/${_name}.qmod")
    endif()

    # Both split-dir and single-file use the direct `qcc -m` path.
    # Split-dir takes the module directory; single-file takes the .qm.
    #
    # Historical note: the macro originally used per-file `qcc -c` +
    # `qcc -m --from-objects` for split-dir modules, intending to exploit
    # make parallelism across the N component .qc files.  Measurement on
    # DataProvider (134 files) showed whole-dir compile is actually
    # FASTER wall-clock (69s vs 93s @ -j8) — per-file re-parses the full
    # context directory N times and the redundant N-parse overhead eats
    # the parallelism benefit.  Per-file's real win is incremental
    # rebuild granularity, not clean-build throughput.  Additionally the
    # per-file path hits a latent slice-4 bug in extractAOTSlotIdentities
    # (SIGSEGV on some modules, e.g. FileLocationHandlerHttp.qc) that
    # whole-dir avoids.  Revisit per-file mode after the slice-4 fix and
    # add an opt-in option for dev-loop incremental builds.
    set(_qmod_dep ${_qmod_out}.d)
    # The environment and the extra dependencies of this module's qcc compile (qore#8654): the shared
    # QORE_QM_METADATA_ENV, then QORE_QMOD_COMPILE_ENV for every module of the directory, then
    # QORE_QMOD_COMPILE_ENV_<name> for this module only (VAR=value assignments, so a later one wins); and the files in
    # QORE_QMOD_COMPILE_DEPENDS and QORE_QMOD_COMPILE_DEPENDS_<name>, which the compile reads without qcc recording them
    # in its depfile (ex: a jar named in QORE_JNI_CLASSPATH).  A changed value changes the command of the module's
    # compile only, so only its qmod is rebuilt.
    # The names that these assign are part of the module's key in the qmod build cache, as are the files of the
    # dependencies (absolute paths; a relative entry is a target, which orders the build only).
    set(_qmod_compile_env ${QORE_QM_METADATA_ENV} ${QORE_QMOD_COMPILE_ENV} ${QORE_QMOD_COMPILE_ENV_${_name}})
    # Report the primary external module in its compile rule. The separate variant rules intentionally omit modules.
    set(_qmod_report_command "")
    if (_qore_report_external_qmod)
        set(_qmod_report_script "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qore-report-optional.cmake")
        file(WRITE "${_qmod_report_script}" [=[
execute_process(COMMAND "${qcc}" --dump-info "${output}" RESULT_VARIABLE rc OUTPUT_VARIABLE info ERROR_QUIET)
if (NOT rc EQUAL 0)
    return()
endif()
# Each missing request occupies one indented line and may include a version constraint.
string(REPLACE "\r\n" "\n" info "${info}")
if (info MATCHES "(^|\n)    unavailable optional modules: [1-9][0-9]*\n      ([^\n]+(\n      [^\n]+)*)")
    string(REPLACE "\n      " ", " requests "${CMAKE_MATCH_2}")
    get_filename_component(name "${output}" NAME)
    message(STATUS "${name} was compiled without these optional modules: ${requests}. "
        "Where a missing module is available, Qore loads the source instead. "
        "Install the missing modules before building to avoid this fallback.")
endif()
]=])
        set(_qmod_report_command COMMAND ${CMAKE_COMMAND} -E env ${_qmod_compile_env}
            ${CMAKE_COMMAND} "-Dqcc=${_qore_qcc_command}"
            "-Doutput=${_qmod_out}" -P "${_qmod_report_script}")
    endif()
    set(_qmod_compile_depends ${QORE_QMOD_COMPILE_DEPENDS} ${QORE_QMOD_COMPILE_DEPENDS_${_name}})
    set(_qmod_compile_env_names "")
    _QORE_QMOD_COMPILE_ENV_NAMES(QORE_QMOD_COMPILE_ENV _qmod_compile_env_names)
    _QORE_QMOD_COMPILE_ENV_NAMES(QORE_QMOD_COMPILE_ENV_${_name} _qmod_compile_env_names)
    list(REMOVE_DUPLICATES _qmod_compile_env_names)
    # the module's dependencies are what its current depfile names, not every
    # file it ever depended on (see _QORE_DEPFILE_FRESH_READ_COMMAND())
    _QORE_DEPFILE_FRESH_READ_COMMAND(_qmod_depfile_fresh_read_command ${_name}-qmod-main)
    # the variants' compiles belong to the target of the variants (see QORE_QMOD_ADD_MODULE_DEPENDENCY())
    _QORE_DEPFILE_FRESH_READ_COMMAND(_qmod_variant_depfile_fresh_read_command ${_name}-qmod-variants)

    # A module with %try-module directives is compiled without the modules that are not available then, which the
    # module loader refuses once one of them is (AOT-MODULE-STALE): the .qmod depends on a stamp that is rewritten
    # only when one of the paths where those modules could be installed exists, and that is checked by every build
    # (cmake/QoreOptionalModuleStamp.cmake, qore#6145).  Only the modules whose sources have the directive get the
    # check; a directive added to a module is seen when CMake runs again.
    if (${_is_dir})
        file(GLOB _qmod_try_sources "${_source_root}/*.qm" "${_source_root}/*.qc")
    else()
        set(_qmod_try_sources "${_source_root}")
    endif()
    set(_qmod_optional_stamp "")
    # the stamp that the check of the qmods of the build rewrites when the loader would find the qmod out of date
    # (_QORE_REGISTER_QMOD_SOURCE_CHECK(), qore#6598)
    set(_qmod_sources_stamp "")
    _QORE_QMOD_SOURCE_CHECK_ENABLED(_qmod_source_check "${_qore_qcc_command}")
    if (_qmod_source_check)
        set(_qmod_sources_stamp ${_qmod_out}.sources.stamp)
        _QORE_REGISTER_QMOD_SOURCE_CHECK(${_name}-qmod ${_qmod_out} "${_qore_qcc_command}" "${_qmod_compile_env}")
    endif()
    foreach (_qmod_try_source IN LISTS _qmod_try_sources)
        if (EXISTS "${_qmod_try_source}" AND NOT IS_DIRECTORY "${_qmod_try_source}")
            file(STRINGS "${_qmod_try_source}" _qmod_try_lines LIMIT_COUNT 1
                REGEX "^[ \t]*%try-(reexport-)?module[ \t(]")
            if (_qmod_try_lines)
                set(_qmod_optional_stamp ${_qmod_out}.optional.stamp)
                break()
            endif()
        endif()
    endforeach()
    if (_qmod_optional_stamp)
        # the script runs in every build and rewrites the stamp only when its content changes, so that the qmod is not
        # compiled again for nothing; it keeps the generation of the candidate list in <stamp>.list (qore#8161) and
        # the target touches the .optional.ran stamp after it, from which run_tests.sh tells whether the build has a
        # change of the script (qore#7902).  Both <stamp>.list (which is rewritten whenever <qmod>.d.optional appears
        # or changes without changing <stamp>) and .optional.ran are kept out of BYPRODUCTS for per-edge restat
        # compatibility with samurai (qore#9394).  Using a single custom target with BYPRODUCTS (instead of a SYMBOLIC
        # helper command without restat) also ensures restat pruning propagates cleanly through <name>-qmod-main to
        # <name>-qmod-variants.
        add_custom_target(${_name}-qmod-optional-check
            COMMAND ${CMAKE_COMMAND} -DCANDIDATES=${_qmod_dep}.optional -DSTAMP=${_qmod_optional_stamp}
                -P ${QORE_CMAKE_DIR}/QoreOptionalModuleStamp.cmake
            COMMAND ${CMAKE_COMMAND} -E touch ${_qmod_out}.optional.ran
            DEPENDS ${_qmod_compile_depends}
            BYPRODUCTS ${_qmod_optional_stamp}
            VERBATIM
        )
    endif()

    # For split-dir modules, collect sibling resource files at cmake-time
    # so they can be declared as BYPRODUCTS of the copy step and tracked
    # by make for rebuild triggers when the source changes.  CONFIGURE_DEPENDS
    # so that ADDING a resource (not just editing one) re-runs configure: the
    # glob result is baked into the copy rules and the install list, both of
    # which would otherwise silently omit the new file until the next
    # unrelated reconfigure.
    set(_qmod_resource_copies "")
    set(_qmod_resource_srcs "")
    set(_qmod_jar_srcs "")
    set(_qmod_jar_stage_commands "")
    set(_qmod_resource_dirs "")
    if (${_is_dir})
        QORE_USER_MODULE_RESOURCE_DIRS(_qmod_resource_dirs "${_source_root}")
        file(GLOB _qmod_resource_srcs CONFIGURE_DEPENDS
            "${_source_root}/*.svg"
            "${_source_root}/*.yaml"
            "${_source_root}/*.json"
            "${_source_root}/*.proto")
        if (IS_DIRECTORY "${_source_root}/jar")
            file(GLOB _qmod_jar_srcs CONFIGURE_DEPENDS "${_source_root}/jar/*.jar")
            set(_qmod_jar_stage_commands
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}/jar
                COMMAND ${CMAKE_COMMAND} -E copy_directory ${_source_root}/jar ${_qmod_out_dir}/jar)
        endif()
    endif()

    # Dependency strategy: qmod output depends on the module's own
    # source files (ARGN), ${QCC_FORMAT_STAMP}, and
    # ${QORE_AOT_PROBE_STAMP} (see root CMakeLists.txt).  ${QCC_FORMAT_STAMP}
    # tracks files that change qmod wire format or qcc compile semantics --
    # not every libqore source edit.  ${QORE_AOT_PROBE_STAMP} tracks which
    # external binary modules (xml, uuid, msgpack, ...) were loadable at
    # cmake configure time; the .qm sources use %try-module / %ifdef
    # No<Name> to branch on availability, and that decision is baked
    # into the AOT-compiled .qmod, so re-AOT must fire when the probe
    # outcome changes.  Target-level `add_dependencies` below ensures
    # qcc and libqore are BUILT before qmod rules run (needed for cold
    # builds) without making qmod rules mtime-dependent on their
    # binaries.  Previously `DEPENDS $<TARGET_FILE:qcc>` triggered all
    # 238 qmod rebuilds on any libqore relink, even for runtime-only
    # fixes that don't affect qmod output.  QoreAOTRuntime.cpp is part of
    # the stamp because it deserializes and registers slot-map metadata from
    # qmods; stale qmods can fail at load time if that path changes.
    # @assert and @debug are compiled when qcc parses the module. Include them in Debug qmods.
    set(_qmod_opt_flags "$<$<CONFIG:Debug>:--parse-option=enable-debug>")
    # Final module output uses the same source-prefix maps as native compilation.
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _qore_qcc_build_type)
    separate_arguments(_qore_qcc_cxx_flags NATIVE_COMMAND
        "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_qore_qcc_build_type}}")
    foreach(_qore_qcc_flag IN LISTS _qore_qcc_cxx_flags)
        if (_qore_qcc_flag MATCHES "^-ffile-prefix-map=(.+)$")
            list(APPEND _qmod_opt_flags "--file-prefix-map=${CMAKE_MATCH_1}")
        endif()
    endforeach()
    if (DEFINED QORE_AOT_MODULE_OPT_LEVEL)
        if (NOT "${QORE_AOT_MODULE_OPT_LEVEL}" MATCHES "^[0-3]$")
            message(FATAL_ERROR "QORE_AOT_MODULE_OPT_LEVEL must be 0, 1, 2, or 3")
        endif()
        list(APPEND _qmod_opt_flags "-O${QORE_AOT_MODULE_OPT_LEVEL}")
    endif()
    # debugging is only ever given explicitly (QORE_QMOD_DEBUGGING, off by default; qore#7676)
    if (QORE_QMOD_DEBUGGING)
        list(APPEND _qmod_opt_flags "-g")
    endif()
    # extra qcc flags (e.g. -w unassigned-variable for Qore's own qlib; not set by external module repos or Qorus)
    if (QORE_QMOD_EXTRA_FLAGS)
        list(APPEND _qmod_opt_flags ${QORE_QMOD_EXTRA_FLAGS})
    endif()
    # A new search order can select a different module with the same API and an older timestamp.
    set(_qmod_probe_dep ${QORE_EXTERNAL_MODULE_DIRS_FILE})
    # a change of the debugging choice compiles the qmods again also in a Makefile build, whose rules do not depend on
    # their command lines
    set(_qmod_debugging_stamp "${CMAKE_BINARY_DIR}/qmod-debugging.txt")
    if (QORE_QMOD_DEBUGGING)
        QORE_WRITE_IF_CHANGED("${_qmod_debugging_stamp}" "debugging=ON\n")
    else()
        QORE_WRITE_IF_CHANGED("${_qmod_debugging_stamp}" "debugging=OFF\n")
    endif()
    list(APPEND _qmod_probe_dep "${_qmod_debugging_stamp}")
    if (DEFINED QORE_AOT_PROBE_STAMP)
        list(APPEND _qmod_probe_dep ${QORE_AOT_PROBE_STAMP})
    endif()
    # In the Qore build, each qmod also depends on the AOT runtime identity header, which qcc-format-version rewrites
    # only when the identity changes (qore_aot_runtime_identity_targets() in cmake/QoreMacrosIntern.cmake): a qmod
    # older than the header was compiled for a previous identity and is refused by the libqore built with the header,
    # whatever the fingerprint's modification time says; this also rebuilds the qmods of a build tree in which the
    # fingerprint was rewritten after its qmods had been compiled for the previous identity (qore#6221)
    if (DEFINED QORE_AOT_RUNTIME_IDENTITY_HEADER)
        list(APPEND _qmod_probe_dep ${QORE_AOT_RUNTIME_IDENTITY_HEADER})
    endif()
    # and on the builtin API identity header, which qore-builtin-api-identity rewrites only when the API metadata of
    # libqore's qpp files changes (a domain, flag or signature of a builtin class, function or constant): a qmod
    # older than the header was compiled against other builtin metadata, which it may have built into its code, and
    # the libqore built with the header loads its source instead (qore#7183)
    if (DEFINED QORE_BUILTIN_API_IDENTITY_HEADER)
        list(APPEND _qmod_probe_dep ${QORE_BUILTIN_API_IDENTITY_HEADER})
    endif()
    # With the qmod build cache (QORE_QMOD_CACHE_DIR, see design/qmod-build-cache.md), qcc runs through the cache
    # tool, which supplies the module from the cache when every input is unchanged; without it the command is qcc's
    set(_qmod_cache_launcher "")
    if (QORE_QMOD_CACHE_LAUNCHER)
        set(_qmod_cache_launcher ${QORE_QMOD_CACHE_LAUNCHER} --name=${_name} --source-root=${_source_root})
        foreach(_qmod_cache_source ${ARGN})
            list(APPEND _qmod_cache_launcher --source=${_qmod_cache_source})
        endforeach()
        # the files of QORE_QMOD_COMPILE_DEPENDS[_<name>] and the variables of QORE_QMOD_COMPILE_ENV[_<name>], which
        # the compile reads without qcc recording them (qore#8654); the files are keyed by their content, symbolic
        # links followed, as make and ninja follow them.  A relative entry is a target, or else the file that CMake
        # takes for it: the one in the current source directory if it exists there, otherwise the one in the current
        # binary directory (the output of a command, for example); a name that can be a target is known to be one only
        # when the build system is generated, as the target can be defined after the module.  An entry with a
        # generator expression is keyed by each file of the list that it gives (none for an empty value); a relative
        # one by both files that CMake can take for it, the one in the current source directory and the one in the
        # current binary directory, as CMake decides when it generates the build system and the tool runs later.
        if (_qmod_compile_depends)
            list(APPEND _qmod_cache_launcher --source-content-dir=${CMAKE_CURRENT_SOURCE_DIR}
                --source-content-binary-dir=${CMAKE_CURRENT_BINARY_DIR})
        endif()
        foreach(_qmod_cache_source IN LISTS _qmod_compile_depends)
            if ("${_qmod_cache_source}" MATCHES "\\$<")
                # (a ',' or '>' of the value outside its generator expressions is literal text, which would end the
                # arguments of the generator expressions here)
                _qore_qmod_escape_genex_argument(_qmod_cache_arg "${_qmod_cache_source}")
                # one argument per element: COMMAND_EXPAND_LISTS splits the value at the separators of the join
                set(_qmod_cache_join "$<JOIN:${_qmod_cache_arg},$<SEMICOLON>--source-content=>")
                list(APPEND _qmod_cache_launcher
                    "$<$<NOT:$<STREQUAL:${_qmod_cache_arg},>>:--source-content=${_qmod_cache_join}>")
                continue()
            endif()
            if (IS_ABSOLUTE "${_qmod_cache_source}")
                list(APPEND _qmod_cache_launcher --source-content=${_qmod_cache_source})
                continue()
            endif()
            if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_qmod_cache_source}")
                set(_qmod_cache_file "${CMAKE_CURRENT_SOURCE_DIR}/${_qmod_cache_source}")
            else()
                set(_qmod_cache_file "${CMAKE_CURRENT_BINARY_DIR}/${_qmod_cache_source}")
            endif()
            if ("${_qmod_cache_source}" MATCHES "^[A-Za-z0-9_.+-]+$")
                # (the characters that end a generator expression or separate its arguments are escaped)
                string(REPLACE ">" "$<ANGLE-R>" _qmod_cache_file "${_qmod_cache_file}")
                string(REPLACE "," "$<COMMA>" _qmod_cache_file "${_qmod_cache_file}")
                string(REPLACE ";" "$<SEMICOLON>" _qmod_cache_file "${_qmod_cache_file}")
                list(APPEND _qmod_cache_launcher
                    "$<$<NOT:$<TARGET_EXISTS:${_qmod_cache_source}>>:--source-content=${_qmod_cache_file}>")
            else()
                list(APPEND _qmod_cache_launcher --source-content=${_qmod_cache_file})
            endif()
        endforeach()
        foreach(_qmod_cache_name IN LISTS _qmod_compile_env_names)
            list(APPEND _qmod_cache_launcher --key-env=${_qmod_cache_name})
        endforeach()
        list(APPEND _qmod_cache_launcher --)
    endif()
    if (${_is_dir})
        # Optional symlink at qlib/<name>/<name>.qmod (inside the source
        # subdir, alongside the resources).  Tests using
        # %prepend-module-path "${SCRIPT_DIR}/../../../../qlib" drive
        # module lookup into the <name>/ folder where the loader prefers
        # the `.qmod` form per the within-folder preference rule added
        # to ModuleManager::loadModuleIntern.
        add_custom_command(
            OUTPUT ${_qmod_out}
            ${_qmod_depfile_fresh_read_command}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}
            ${_qmod_jar_stage_commands}
            COMMAND ${CMAKE_COMMAND} -E env ${_qmod_compile_env}
                ${_qmod_cache_launcher} ${_qore_qcc_command} ${_qmod_opt_flags} -m ${_source_root}
                --depfile=${_qmod_dep} --depfile-module-deps=source -o ${_qmod_out}
            ${_qmod_report_command}
            DEPENDS ${ARGN} ${_qmod_jar_srcs} ${QCC_FORMAT_STAMP} ${_qmod_probe_dep} ${_qmod_optional_stamp}
                ${_qmod_sources_stamp} ${_qmod_compile_depends}
            DEPFILE ${_qmod_dep}
            WORKING_DIRECTORY ${_qmod_out_dir}
            COMMENT "AOT compile ${_name}.qmod"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        # Per-resource copy commands so rebuilds fire when a resource
        # changes in the source tree.  Outputs go into the same dir as
        # the qmod so `get_script_dir()` finds them at init time.
        foreach(_res ${_qmod_resource_srcs})
            get_filename_component(_res_name ${_res} NAME)
            set(_res_out ${_qmod_out_dir}/${_res_name})
            add_custom_command(
                OUTPUT ${_res_out}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_res} ${_res_out}
                DEPENDS ${_res}
                COMMENT "Copy ${_name} resource ${_res_name}"
                VERBATIM
            )
            list(APPEND _qmod_resource_copies ${_res_out})
        endforeach()
        # Resource subdirectories (see QORE_USER_MODULE_RESOURCE_DIRS) are linked beside the qmod, so
        # get_script_dir()-relative data such as schemas is found without copying it; they are copied where
        # symbolic links are not available, with the directory's files as dependencies so changes are copied
        # again.  A stamp is the output, since a directory or a link to one is no reliable make target.
        foreach(_res_dir ${_qmod_resource_dirs})
            set(_res_dir_stamp ${_qmod_out_dir}/.${_res_dir}.resource-dir.stamp)
            if (WIN32)
                file(GLOB_RECURSE _res_dir_files CONFIGURE_DEPENDS "${_source_root}/${_res_dir}/*")
                set(_res_dir_stage_command
                    COMMAND ${CMAKE_COMMAND} -E copy_directory ${_source_root}/${_res_dir}
                        ${_qmod_out_dir}/${_res_dir})
            else()
                set(_res_dir_files "")
                set(_res_dir_stage_command
                    COMMAND ${CMAKE_COMMAND} -E create_symlink ${_source_root}/${_res_dir}
                        ${_qmod_out_dir}/${_res_dir})
            endif()
            add_custom_command(
                OUTPUT ${_res_dir_stamp}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}
                COMMAND ${CMAKE_COMMAND} -E rm -rf ${_qmod_out_dir}/${_res_dir}
                ${_res_dir_stage_command}
                COMMAND ${CMAKE_COMMAND} -E touch ${_res_dir_stamp}
                DEPENDS ${_res_dir_files}
                COMMENT "Stage ${_name} resource directory ${_res_dir}"
                VERBATIM
            )
            list(APPEND _qmod_resource_copies ${_res_dir_stamp})
        endforeach()
    else()
        # Optionally drop a symlink at qlib/<name>.qmod pointing at the
        # freshly built qmod.  The in-tree test suite uses
        # %prepend-module-path "${SCRIPT_DIR}/../../../../qlib" to anchor
        # module lookup at the source qlib/ directory; placing the qmod
        # there alongside the .qm lets loadModuleIntern's within-dir
        # preference order pick the AOT artifact.
        add_custom_command(
            OUTPUT ${_qmod_out}
            ${_qmod_depfile_fresh_read_command}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}
            COMMAND ${CMAKE_COMMAND} -E env ${_qmod_compile_env}
                ${_qmod_cache_launcher} ${_qore_qcc_command} ${_qmod_opt_flags} -m ${_source_root}
                --depfile=${_qmod_dep} --depfile-module-deps=source -o ${_qmod_out}
            ${_qmod_report_command}
            DEPENDS ${ARGN} ${QCC_FORMAT_STAMP} ${_qmod_probe_dep} ${_qmod_optional_stamp} ${_qmod_sources_stamp}
                ${_qmod_compile_depends}
            DEPFILE ${_qmod_dep}
            WORKING_DIRECTORY ${_qmod_out_dir}
            COMMENT "AOT compile ${_name}.qmod"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
    endif()

    set(_qmod_source_link_dep "")
    if (QORE_AOT_LINK_SOURCE_MODULES)
        add_custom_command(
            OUTPUT ${_qmod_source_link}
            COMMAND ${CMAKE_COMMAND} -E create_symlink
                ${_qmod_out} ${_qmod_source_link}
            DEPENDS ${_qmod_out}
            COMMENT "Link ${_name}.qmod into source qlib"
            VERBATIM
        )
        set(_qmod_source_link_dep ${_qmod_source_link})
    endif()

    # Install qmods into an arch-specific module directory.  Split-dir module
    # qmods keep their resources beside the qmod so get_script_dir() resolves
    # the same way it does in the build tree.
    #
    # The path the .qmod is published to is never among the stale paths removed
    # first: when the qmods are installed beside the sources, the share-installed
    # .qmod is the published one, and removing it would rewrite it on every
    # install although QORE_INSTALL_QMOD_ATOMIC leaves an unchanged .qmod alone.
    set(_qmod_stale_install_paths "")
    if (${_is_dir} OR NOT "${_qmod_install_dir}" STREQUAL "${QORE_USER_MODULES_DIR}")
        QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
            _qmod_stale_install_paths "${QORE_USER_MODULES_DIR}" "${_name}.qmod")
    endif()
    # A depfile (<qmod>.d) and the fingerprints beside it describe the module in the build tree; a copy of them
    # beside an installed module is never current, so none is left in an install directory (the module loader
    # also uses a depfile only when it names the module it is loaded beside; see qore_build_aot_module_is_stale())
    foreach (_qmod_depfile_suffix .d .d.fingerprints)
        QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
            _qmod_stale_install_paths "${QORE_USER_MODULES_DIR}" "${_name}.qmod${_qmod_depfile_suffix}")
        if (${_is_dir})
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(_qmod_stale_install_paths "${QORE_USER_MODULES_DIR}"
                "${_name}/${_name}.qmod${_qmod_depfile_suffix}")
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(_qmod_stale_install_paths "${_qmod_install_dir}"
                "${_name}/${_name}.qmod${_qmod_depfile_suffix}")
        endif()
        if (NOT "${_qmod_install_dir}" STREQUAL "${QORE_USER_MODULES_DIR}")
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
                _qmod_stale_install_paths "${_qmod_install_dir}" "${_name}.qmod${_qmod_depfile_suffix}")
        endif()
    endforeach()
    if (${_is_dir})
        # Remove stale artifacts from older layouts.  Flat qmods shadow split
        # qmods within one module path entry, and old share-installed qmods can
        # be loaded when AOT is later disabled or an installed qmod is missing.
        if (NOT "${_qmod_install_dir}" STREQUAL "${QORE_USER_MODULES_DIR}")
            QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
                _qmod_stale_install_paths "${QORE_USER_MODULES_DIR}" "${_name}/${_name}.qmod")
        endif()
        QORE_AOT_APPEND_INSTALL_REMOVE_PATH(
            _qmod_stale_install_paths "${_qmod_install_dir}" "${_name}.qmod")
        install(CODE "file(REMOVE\n${_qmod_stale_install_paths})"
            COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
        # Atomic stage-and-rename publish (new inode) so rebuilding under a live
        # process doesn't tear the running dlopen() mapping -- see
        # QORE_INSTALL_QMOD_ATOMIC.
        QORE_INSTALL_QMOD_ATOMIC("${_qmod_out}" "${_qmod_install_dir}/${_name}"
            "${_name}.qmod" "${QORE_QMOD_INSTALL_COMPONENT}")
        if (_qmod_resource_srcs)
            install(FILES ${_qmod_resource_srcs}
                DESTINATION ${_qmod_install_dir}/${_name}
                COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
        endif()
        # Make the module's jar/ dir available beside the AOT .qmod so its
        # baked `add-relative-classpath ./jar/...` (and cross-module refs like
        # `../ExcelDataProvider/jar/...`) resolve at module load.  The jars are
        # already installed beside the .qm source under QORE_USER_MODULES_DIR,
        # and they are large (POI/Camel/... ~160 MB across modules), so where
        # symlinks are supported we link the AOT-side jar/ to the source-side
        # one instead of duplicating it.  The link is RELATIVE so it survives
        # DESTDIR staging and prefix relocation (e.g. the docker build's
        # `mv /opt /buildroot`).  This is done at INSTALL time, not via a
        # configure-time file list, because a jni module's own
        # qore-dataprovider-*.jar is generated during the build (and is
        # gitignored), so it is absent when cmake first configures.  Falls back
        # to a real copy on Windows.  Cross-module deps resolve because the
        # referenced module installs its own jar/ link by the same rule.  A link
        # that is already correct is left alone (see QORE_INSTALL_DIR_LINK_CODE).
        if (NOT WIN32 AND NOT "${_qmod_install_dir}" STREQUAL "${QORE_USER_MODULES_DIR}")
            QORE_AOT_INSTALLED_PATH(_qmod_jar_target "${QORE_USER_MODULES_DIR}" "${_name}/jar")
            QORE_AOT_INSTALLED_PATH(_qmod_link_dir "${_qmod_install_dir}" "${_name}")
            QORE_INSTALL_DIR_LINK_CODE(_qmod_jar_link_code "${_qmod_link_dir}" jar "${_qmod_jar_target}")
            install(CODE
"if (EXISTS \"\$ENV{DESTDIR}${_qmod_jar_target}\")
${_qmod_jar_link_code}
endif()"
                COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
        else()
            install(DIRECTORY ${_source_root}/jar/
                DESTINATION ${_qmod_install_dir}/${_name}/jar
                COMPONENT ${QORE_QMOD_INSTALL_COMPONENT}
                FILES_MATCHING PATTERN "*.jar")
        endif()
        # Resource subdirectories are made available beside the AOT .qmod like jar/: a relative link to the copy
        # installed beside the .qm sources, so large data is not duplicated.  If that copy is not installed (a
        # packaging that installs only the qmod component), the directory is copied from the source tree instead.
        # When the qmods are installed beside the sources, the source install already put them there.  A link that
        # is already correct is left alone (see QORE_INSTALL_DIR_LINK_CODE); a copy is made again on every install,
        # so files removed from the source directory do not survive in it.
        if (NOT "${_qmod_install_dir}" STREQUAL "${QORE_USER_MODULES_DIR}")
            foreach(_res_dir ${_qmod_resource_dirs})
                if (WIN32)
                    install(DIRECTORY ${_source_root}/${_res_dir}
                        DESTINATION ${_qmod_install_dir}/${_name}
                        COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
                else()
                    QORE_AOT_INSTALLED_PATH(_qmod_res_target "${QORE_USER_MODULES_DIR}" "${_name}/${_res_dir}")
                    QORE_AOT_INSTALLED_PATH(_qmod_link_dir "${_qmod_install_dir}" "${_name}")
                    QORE_INSTALL_DIR_LINK_CODE(_qmod_res_link_code "${_qmod_link_dir}" "${_res_dir}"
                        "${_qmod_res_target}")
                    install(CODE
"if (EXISTS \"\$ENV{DESTDIR}${_qmod_res_target}\")
${_qmod_res_link_code}
else()
    set(_aot_mod_dir \"\$ENV{DESTDIR}${_qmod_link_dir}\")
    file(MAKE_DIRECTORY \"\${_aot_mod_dir}\")
    file(REMOVE_RECURSE \"\${_aot_mod_dir}/${_res_dir}\")
    file(COPY \"${_source_root}/${_res_dir}\" DESTINATION \"\${_aot_mod_dir}\")
    message(STATUS \"AOT resource dir copy: \${_aot_mod_dir}/${_res_dir}\")
endif()"
                        COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
                endif()
            endforeach()
        endif()
    else()
        install(CODE "file(REMOVE\n${_qmod_stale_install_paths})"
            COMPONENT ${QORE_QMOD_INSTALL_COMPONENT})
        # Atomic stage-and-rename publish (new inode); see QORE_INSTALL_QMOD_ATOMIC.
        QORE_INSTALL_QMOD_ATOMIC("${_qmod_out}" "${_qmod_install_dir}"
            "${_name}.qmod" "${QORE_QMOD_INSTALL_COMPONENT}")
    endif()

    # The optional-module variants of the module (qore#7005, design/aot-optional-module-variants.md): a module whose
    # sources request one of QORE_QMOD_OPTIONAL_VARIANT_MODULES with %try-module is compiled once more for each set of
    # them that it requests, without them (qcc --without-module), to <name>.without-<module>[-<module>].qmod beside
    # its .qmod; when the module cannot be loaded because those modules are missing, the module loader loads the
    # variant instead of parsing the module's source.  On by default; QORE_QMOD_OPTIONAL_VARIANTS=OFF turns it off.
    if (NOT DEFINED QORE_QMOD_OPTIONAL_VARIANTS OR QORE_QMOD_OPTIONAL_VARIANTS)
        if (NOT DEFINED QORE_QMOD_OPTIONAL_VARIANT_MODULES)
            set(QORE_QMOD_OPTIONAL_VARIANT_MODULES xml msgpack)
        endif()
        set(_qmod_variant_mods "")
        foreach (_qmod_variant_mod IN LISTS QORE_QMOD_OPTIONAL_VARIANT_MODULES)
            foreach (_qmod_try_source IN LISTS _qmod_try_sources)
                if (EXISTS "${_qmod_try_source}" AND NOT IS_DIRECTORY "${_qmod_try_source}")
                    file(STRINGS "${_qmod_try_source}" _qmod_variant_lines LIMIT_COUNT 1
                        REGEX "^[ \t]*%try-(reexport-)?module[ \t]+${_qmod_variant_mod}([ \t<>=!].*)?$")
                    if (_qmod_variant_lines)
                        list(APPEND _qmod_variant_mods ${_qmod_variant_mod})
                        break()
                    endif()
                endif()
            endforeach()
        endforeach()
        list(SORT _qmod_variant_mods)
        list(LENGTH _qmod_variant_mods _qmod_variant_count)
        set(_qmod_variant_outs "")
        if (_qmod_variant_count GREATER 0)
            # each non-empty set of the modules, as a bit mask over the sorted list
            math(EXPR _qmod_variant_sets "(1 << ${_qmod_variant_count}) - 1")
            foreach (_qmod_variant_set RANGE 1 ${_qmod_variant_sets})
                set(_qmod_variant_suffix "")
                set(_qmod_variant_flags "")
                math(EXPR _qmod_variant_last "${_qmod_variant_count} - 1")
                foreach (_qmod_variant_i RANGE 0 ${_qmod_variant_last})
                    math(EXPR _qmod_variant_bit "(${_qmod_variant_set} >> ${_qmod_variant_i}) & 1")
                    if (_qmod_variant_bit)
                        list(GET _qmod_variant_mods ${_qmod_variant_i} _qmod_variant_mod)
                        string(APPEND _qmod_variant_suffix "-${_qmod_variant_mod}")
                        list(APPEND _qmod_variant_flags --without-module=${_qmod_variant_mod})
                    endif()
                endforeach()
                set(_qmod_variant_file ${_name}.without${_qmod_variant_suffix}.qmod)
                set(_qmod_variant_out ${_qmod_out_dir}/${_qmod_variant_file})
                # after the module's .qmod, which stages the files that the module needs beside it
                add_custom_command(
                    OUTPUT ${_qmod_variant_out}
                    ${_qmod_variant_depfile_fresh_read_command}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${_qmod_out_dir}
                    COMMAND ${CMAKE_COMMAND} -E env ${_qmod_compile_env}
                        ${_qore_qcc_command} ${_qmod_opt_flags} -m ${_source_root} ${_qmod_variant_flags}
                        --depfile=${_qmod_variant_out}.d --depfile-module-deps=source -o ${_qmod_variant_out}
                    DEPENDS ${ARGN} ${QCC_FORMAT_STAMP} ${_qmod_probe_dep} ${_qmod_out} ${_qmod_compile_depends}
                    DEPFILE ${_qmod_variant_out}.d
                    WORKING_DIRECTORY ${_qmod_out_dir}
                    COMMENT "AOT compile ${_qmod_variant_file}"
                    COMMAND_EXPAND_LISTS
                    VERBATIM
                )
                list(APPEND _qmod_variant_outs ${_qmod_variant_out})
                if (QORE_AOT_LINK_SOURCE_MODULES)
                    get_filename_component(_qmod_variant_link_dir ${_qmod_source_link} DIRECTORY)
                    set(_qmod_variant_link ${_qmod_variant_link_dir}/${_qmod_variant_file})
                    add_custom_command(
                        OUTPUT ${_qmod_variant_link}
                        COMMAND ${CMAKE_COMMAND} -E create_symlink ${_qmod_variant_out} ${_qmod_variant_link}
                        DEPENDS ${_qmod_variant_out}
                        COMMENT "Link ${_qmod_variant_file} into source qlib"
                        VERBATIM
                    )
                    list(APPEND _qmod_variant_outs ${_qmod_variant_link})
                endif()
                if (${_is_dir})
                    QORE_INSTALL_QMOD_ATOMIC("${_qmod_variant_out}" "${_qmod_install_dir}/${_name}"
                        "${_qmod_variant_file}" "${QORE_QMOD_INSTALL_COMPONENT}")
                else()
                    QORE_INSTALL_QMOD_ATOMIC("${_qmod_variant_out}" "${_qmod_install_dir}"
                        "${_qmod_variant_file}" "${QORE_QMOD_INSTALL_COMPONENT}")
                endif()
            endforeach()
            # the variants have a target of their own, which the module's target (below) depends on
            add_custom_target(${_name}-qmod-variants ALL DEPENDS ${_qmod_variant_outs})
            # the variants are installed with the module's .qmod (above)
            set_property(GLOBAL APPEND PROPERTY QORE_QMOD_INSTALL_COMPONENT_TARGETS ${_name}-qmod-variants)
        endif()
    endif()

    # <name>-qmod-main builds the module alone (its .qmod, the link in the source qlib and its resources), and
    # <name>-qmod builds the module and its optional-module variants: they are compiled from the module's sources, so
    # a module rebuilt without them would leave variants compiled from its old sources (qore#9306).  The modules that
    # require this module order their own .qmod on <name>-qmod-main only, so that it does not wait for the variants
    # of the modules that it requires; their variants order on <name>-qmod (QORE_QMOD_ADD_MODULE_DEPENDENCY).
    add_custom_target(${_name}-qmod-main ALL DEPENDS
        ${_qmod_out}
        ${_qmod_source_link_dep}
        ${_qmod_resource_copies})
    add_custom_target(${_name}-qmod ALL)
    add_dependencies(${_name}-qmod ${_name}-qmod-main)
    # every target that builds a file that the qmod install component installs is registered in
    # QORE_QMOD_INSTALL_COMPONENT_TARGETS, on which a target that builds the component depends (qore-qlib-aot, qore#8499)
    set_property(GLOBAL APPEND PROPERTY QORE_QMOD_INSTALL_COMPONENT_TARGETS ${_name}-qmod-main ${_name}-qmod)
    # Collect qmod targets so a post-build "ensure symlinks" step can run after
    # all of them and self-heal any source qmod symlink the format-change cleanup
    # removed but a partial/up-to-date build did not recreate.
    if (QORE_AOT_LINK_SOURCE_MODULES)
        set_property(GLOBAL APPEND PROPERTY QORE_SOURCE_QMOD_LINK_TARGETS ${_name}-qmod)
    endif()
    # Ensure qcc executable + libqore.so are built before this qmod
    # rule runs — target-level deps, not mtime deps, so a newer qcc
    # binary doesn't force a qmod rebuild on its own.
    if (TARGET qcc)
        add_dependencies(${_name}-qmod-main qcc)
    endif()
    if (TARGET qcc-format-version)
        add_dependencies(${_name}-qmod-main qcc-format-version)
    endif()
    if (TARGET ${_name}-qmod-optional-check)
        add_dependencies(${_name}-qmod-main ${_name}-qmod-optional-check)
    endif()
    if (TARGET qcc-format-source-qmod-clean)
        add_dependencies(${_name}-qmod-main qcc-format-source-qmod-clean)
        if (TARGET ${_name}-qmod-optional-check)
            add_dependencies(${_name}-qmod-optional-check qcc-format-source-qmod-clean)
        endif()
    endif()
    if (_qmod_cache_launcher AND TARGET qore-qmod-cache-context)
        add_dependencies(${_name}-qmod-main qore-qmod-cache-context)
    endif()
    if (DEFINED QORE_AOT_BINARY_MODULE_TARGETS)
        foreach(_qore_aot_binary_module ${QORE_AOT_BINARY_MODULE_TARGETS})
            if (TARGET ${_qore_aot_binary_module})
                add_dependencies(${_name}-qmod-main ${_qore_aot_binary_module})
                if (TARGET ${_name}-qmod-optional-check)
                    add_dependencies(${_name}-qmod-optional-check ${_qore_aot_binary_module})
                endif()
            endif()
        endforeach()
    endif()

    if (TARGET ${_name}-qmod-variants)
        add_dependencies(${_name}-qmod-variants ${_name}-qmod-main)
        add_dependencies(${_name}-qmod ${_name}-qmod-variants)
    endif()
ENDMACRO (QORE_USER_MODULE_AOT_RULES)

# Orders the AOT targets of the user module _mod after those of a module _dep that it requires (both made by
# QORE_USER_MODULE_AOT_RULES()): the compile of _mod's .qmod (<_mod>-qmod-main) waits for _dep's .qmod only
# (<_dep>-qmod-main), not for _dep's optional-module variants, so that it starts as soon as _dep's .qmod is built;
# _mod's variants (<_mod>-qmod-variants), which load the variants of the modules that they require, and <_mod>-qmod
# wait for everything that <_dep>-qmod builds, the variants of _dep and of the modules that _dep requires included
# (qore#9306, qore#9005).
# Sets _out to the target that compiles the module's own .qmod: <mod>-qmod-main where the module has one (the
# modules of QORE_USER_MODULE_AOT_RULES()), otherwise <mod>-qmod (a module whose -qmod target an embedder or a test
# declares itself), or to an empty string when the module has neither
function(_QORE_QMOD_MAIN_TARGET _out _mod)
    if (TARGET ${_mod}-qmod-main)
        set(${_out} ${_mod}-qmod-main PARENT_SCOPE)
    elseif (TARGET ${_mod}-qmod)
        set(${_out} ${_mod}-qmod PARENT_SCOPE)
    else()
        set(${_out} "" PARENT_SCOPE)
    endif()
endfunction()

function(QORE_QMOD_ADD_MODULE_DEPENDENCY _mod _dep)
    if (NOT TARGET ${_mod}-qmod OR NOT TARGET ${_dep}-qmod)
        return()
    endif()
    # the module's own compile waits only for the dependency's own module; either can be a -qmod target that has
    # no -qmod-main of its own
    _QORE_QMOD_MAIN_TARGET(_mod_main ${_mod})
    _QORE_QMOD_MAIN_TARGET(_dep_main ${_dep})
    if (NOT "${_mod_main}" STREQUAL "${_mod}-qmod" OR NOT "${_dep_main}" STREQUAL "${_dep}-qmod")
        add_dependencies(${_mod_main} ${_dep_main})
    endif()
    if (TARGET ${_mod}-qmod-optional-check AND _dep_main)
        add_dependencies(${_mod}-qmod-optional-check ${_dep_main})
    endif()
    add_dependencies(${_mod}-qmod ${_dep}-qmod)
    if (TARGET ${_mod}-qmod-variants)
        add_dependencies(${_mod}-qmod-variants ${_dep}-qmod)
    endif()
endfunction()

# Install qore native/user module (.qm file) into the proper location.
#
# NOTE: this macro is for the library only
#
# Param #1: path to the module; either a single .qm file (e.g. "qlib/RestHandler.qm")
#           or a module directory with no suffix (e.g. "qlib/OneDriveDataProvider")
# Param #2+ (optional): extra resource files for the documentation build, separated by
#           semicolons; these are non-source assets the module ships (logo SVGs, AsyncAPI
#           YAMLs, ...) and are passed to qdx as --extra-files.  Each is resolved relative
#           to the module's own source directory (qdx is invoked with
#           --extra-prefix <module_src_dir>/), so a "../.."-relative path can reach assets
#           outside qlib/.
#
#           These arguments are NOT module dependencies.  Build-order and doc-target edges
#           are derived automatically from each module's own %requires directives by
#           QORE_FINALIZE_USER_MODULE_DEPENDENCIES() -- %requires in the .qm is the single
#           source of truth -- so a module may %requires a sibling declared later in
#           CMakeLists.txt with no ordering concern.
#
# Examples:
#     qore_user_module("qlib/RestHandler.qm")
#     qore_user_module("qlib/OneDriveDataProvider" "onedrive-logo.svg")
#     qore_user_module("qlib/FileDataProvider" "file-logo-white.svg;file-logo-black.svg")
#     qore_user_module("qlib/SqlUtil" "../../doxygen/SqlUtil-Full.svg")
#
# Installs source-owned native catalogs for a user module.  Directory modules
# use qlib/<Module>/i18n; flat qlib/<Module>.qm modules use the sibling
# qlib/<Module>.i18n directory so adding catalogs cannot change the module's
# source layout classification.  An optional second argument supplies an
# explicit catalog source directory for projects whose modules do not live
# below qlib/.  An optional third argument overrides the install component,
# and an optional fourth argument overrides the catalog install root.  The
# latter can be relative to the consuming project's CMAKE_INSTALL_PREFIX;
# downstream projects must not be forced to write to Qore's own installation
# prefix.
# Each source locale is installed as
# <domain>/<locale>/<Module>.json.  The owner-qualified fragment layout lets
# multiple modules contribute disjoint messages to one catalog domain without
# overwriting each other; I18n::discover_catalog_files() composes fragments in
# deterministic filename order.

# Records one installed catalog fragment for QORE_FINALIZE_CATALOG_INSTALL().
#
# Catalog installation is additive by itself, so the reconciliation pass needs to
# know exactly which fragments this project's current generation produces.  The
# record is kept per catalog root -- several projects install into one root by
# design, and each may only ever remove its own fragments.
#
# The owner module's name is recorded too. A fragment is named after the module
# that owns it, and a module name identifies exactly one module across every
# repository -- otherwise %requires could not resolve it -- so the project
# installing catalogs for a module owns every fragment of that name under the
# root, including ones installed before any manifest existed.
#
# _root      catalog install root as written by the caller (absolute, or relative
#            to the consuming project's CMAKE_INSTALL_PREFIX)
# _component install component the fragment belongs to
# _relative  installed path relative to the catalog root
FUNCTION (QORE_RECORD_INSTALLED_CATALOG_FRAGMENT _root _component _relative)
    string(MD5 _qore_catalog_root_key "${_root}")
    get_property(_qore_catalog_known_roots GLOBAL PROPERTY QORE_CATALOG_INSTALL_ROOTS)
    list(FIND _qore_catalog_known_roots "${_root}" _qore_catalog_root_index)
    if (_qore_catalog_root_index EQUAL -1)
        set_property(GLOBAL APPEND PROPERTY QORE_CATALOG_INSTALL_ROOTS "${_root}")
    endif()
    set_property(GLOBAL APPEND PROPERTY
        QORE_CATALOG_INSTALLED_FRAGMENTS_${_qore_catalog_root_key} "${_relative}")
    get_filename_component(_qore_catalog_owner "${_relative}" NAME)
    get_property(_qore_catalog_owners GLOBAL PROPERTY
        QORE_CATALOG_INSTALL_OWNERS_${_qore_catalog_root_key})
    list(FIND _qore_catalog_owners "${_qore_catalog_owner}" _qore_catalog_owner_index)
    if (_qore_catalog_owner_index EQUAL -1)
        set_property(GLOBAL APPEND PROPERTY
            QORE_CATALOG_INSTALL_OWNERS_${_qore_catalog_root_key} "${_qore_catalog_owner}")
    endif()
    get_property(_qore_catalog_components GLOBAL PROPERTY
        QORE_CATALOG_INSTALL_COMPONENTS_${_qore_catalog_root_key})
    list(FIND _qore_catalog_components "${_component}" _qore_catalog_component_index)
    if (_qore_catalog_component_index EQUAL -1)
        set_property(GLOBAL APPEND PROPERTY
            QORE_CATALOG_INSTALL_COMPONENTS_${_qore_catalog_root_key} "${_component}")
    endif()
ENDFUNCTION (QORE_RECORD_INSTALLED_CATALOG_FRAGMENT)

FUNCTION (QORE_INSTALL_USER_MODULE_CATALOGS _module_name)
    unset(_qore_module_catalog_dir)
    if (ARGC GREATER 4)
        message(FATAL_ERROR
            "QORE_INSTALL_USER_MODULE_CATALOGS accepts at most a module name, catalog source directory, install component, and catalog install root")
    endif()
    if (ARGC GREATER 1)
        get_filename_component(_qore_module_catalog_dir "${ARGV1}"
            ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if (NOT IS_DIRECTORY "${_qore_module_catalog_dir}")
            message(FATAL_ERROR
                "catalog source directory does not exist for ${_module_name}: ${_qore_module_catalog_dir}")
        endif()
    elseif (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${_module_name}/i18n)
        set(_qore_module_catalog_dir
            ${CMAKE_SOURCE_DIR}/qlib/${_module_name}/i18n)
    elseif (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${_module_name}.i18n)
        set(_qore_module_catalog_dir
            ${CMAKE_SOURCE_DIR}/qlib/${_module_name}.i18n)
    endif()
    set(_qore_catalog_install_component
        "${QORE_QM_SOURCE_INSTALL_COMPONENT}")
    if (ARGC GREATER 2)
        set(_qore_catalog_install_component "${ARGV2}")
    endif()
    # the source tree's catalogs are installed relative to the install prefix (qore#7849); an external module's in the
    # absolute catalog directory of QoreConfig.cmake
    if (DEFINED QORE_CATALOG_INSTALL_DIR AND NOT "${QORE_CATALOG_INSTALL_DIR}" STREQUAL "")
        set(_qore_catalog_install_dir "${QORE_CATALOG_INSTALL_DIR}")
    else()
        set(_qore_catalog_install_dir "${QORE_CATALOG_DIR}")
    endif()
    if (ARGC GREATER 3)
        set(_qore_catalog_install_dir "${ARGV3}")
    endif()
    if (_qore_module_catalog_dir)
        if (NOT _qore_catalog_install_dir)
            message(FATAL_ERROR
                "a catalog install root is required to install i18n catalogs for ${_module_name}")
        endif()
        file(GLOB _qore_catalog_domain_paths CONFIGURE_DEPENDS
            LIST_DIRECTORIES true
            "${_qore_module_catalog_dir}/*")
        foreach (_qore_catalog_domain_path IN LISTS _qore_catalog_domain_paths)
            if (NOT IS_DIRECTORY "${_qore_catalog_domain_path}")
                continue()
            endif()
            get_filename_component(_qore_catalog_domain
                "${_qore_catalog_domain_path}" NAME)
            file(GLOB _qore_catalog_locale_files CONFIGURE_DEPENDS
                "${_qore_catalog_domain_path}/*.json")
            foreach (_qore_catalog_locale_file IN LISTS
                    _qore_catalog_locale_files)
                get_filename_component(_qore_catalog_locale
                    "${_qore_catalog_locale_file}" NAME_WE)
                install(FILES "${_qore_catalog_locale_file}"
                    DESTINATION
                        "${_qore_catalog_install_dir}/${_qore_catalog_domain}/${_qore_catalog_locale}"
                    RENAME "${_module_name}.json"
                    COMPONENT ${_qore_catalog_install_component})
                QORE_RECORD_INSTALLED_CATALOG_FRAGMENT(
                    "${_qore_catalog_install_dir}"
                    "${_qore_catalog_install_component}"
                    "${_qore_catalog_domain}/${_qore_catalog_locale}/${_module_name}.json")
            endforeach()
        endforeach()

        # Preserve support for the native flat domain.locale.json source
        # layout while installing it in the same fragment representation.
        file(GLOB _qore_flat_catalog_files CONFIGURE_DEPENDS
            "${_qore_module_catalog_dir}/*.json")
        foreach (_qore_flat_catalog_file IN LISTS _qore_flat_catalog_files)
            get_filename_component(_qore_flat_catalog_name
                "${_qore_flat_catalog_file}" NAME)
            # the record of the Qore that generated the catalogs is not a catalog, and is not installed
            if (_qore_flat_catalog_name STREQUAL ".qore-generator.json")
                continue()
            endif()
            if (NOT _qore_flat_catalog_name MATCHES
                    "^(.+)\\.([^.]+)\\.json$")
                message(FATAL_ERROR
                    "invalid flat native catalog filename ${_qore_flat_catalog_name}")
            endif()
            set(_qore_catalog_domain "${CMAKE_MATCH_1}")
            set(_qore_catalog_locale "${CMAKE_MATCH_2}")
            install(FILES "${_qore_flat_catalog_file}"
                DESTINATION
                    "${_qore_catalog_install_dir}/${_qore_catalog_domain}/${_qore_catalog_locale}"
                RENAME "${_module_name}.json"
                COMPONENT ${_qore_catalog_install_component})
            QORE_RECORD_INSTALLED_CATALOG_FRAGMENT(
                "${_qore_catalog_install_dir}"
                "${_qore_catalog_install_component}"
                "${_qore_catalog_domain}/${_qore_catalog_locale}/${_module_name}.json")
        endforeach()
    endif()
ENDFUNCTION (QORE_INSTALL_USER_MODULE_CATALOGS)

# Emits the install-time reconciliation pass for every catalog root this project
# installs into.
#
# Without it, catalog installation is additive forever: a fragment produced by an
# earlier generation of the sources survives every later install, is still
# discovered, and makes catalog composition fail as soon as the current
# generation defines the same message id differently.  The reconciliation pass
# removes the fragments this project installed before and no longer installs, and
# nothing else -- see design/catalog-install-reconciliation.md.
#
# Call this once, after every call that installs catalogs (qore_user_module(),
# QORE_EXTERNAL_USER_MODULE(), QORE_INSTALL_USER_MODULE_CATALOGS()), so all
# fragments are recorded first.  install() rules run in declaration order, which
# is what puts the manifest write after the fragments it describes.
#
# An optional argument, or the QORE_CATALOG_MANIFEST_PROJECT variable, overrides
# the manifest project key, which defaults to CMAKE_PROJECT_NAME.  Two projects
# sharing one catalog root must not share a key: the key is what keeps each
# project's reconciliation confined to its own fragments.
FUNCTION (QORE_FINALIZE_CATALOG_INSTALL)
    if (ARGC GREATER 1)
        message(FATAL_ERROR
            "QORE_FINALIZE_CATALOG_INSTALL accepts at most a manifest project key")
    endif()
    set(_qore_catalog_project "${CMAKE_PROJECT_NAME}")
    if (DEFINED QORE_CATALOG_MANIFEST_PROJECT
            AND NOT "${QORE_CATALOG_MANIFEST_PROJECT}" STREQUAL "")
        set(_qore_catalog_project "${QORE_CATALOG_MANIFEST_PROJECT}")
    endif()
    if (ARGC GREATER 0 AND NOT "${ARGV0}" STREQUAL "")
        set(_qore_catalog_project "${ARGV0}")
    endif()
    # the key names a file in the installed tree, so keep it to a safe basename
    string(REGEX REPLACE "[^A-Za-z0-9_.+-]" "_" _qore_catalog_project_key
        "${_qore_catalog_project}")
    if ("${_qore_catalog_project_key}" STREQUAL ""
            OR "${_qore_catalog_project_key}" MATCHES "^\\.+$")
        message(FATAL_ERROR
            "QORE_FINALIZE_CATALOG_INSTALL requires a usable manifest project key; got '${_qore_catalog_project}'")
    endif()

    get_property(_qore_catalog_roots GLOBAL PROPERTY QORE_CATALOG_INSTALL_ROOTS)
    foreach (_qore_catalog_root IN LISTS _qore_catalog_roots)
        string(MD5 _qore_catalog_root_key "${_qore_catalog_root}")
        get_property(_qore_catalog_fragments GLOBAL PROPERTY
            QORE_CATALOG_INSTALLED_FRAGMENTS_${_qore_catalog_root_key})
        list(REMOVE_DUPLICATES _qore_catalog_fragments)
        list(SORT _qore_catalog_fragments)
        get_property(_qore_catalog_owners GLOBAL PROPERTY
            QORE_CATALOG_INSTALL_OWNERS_${_qore_catalog_root_key})
        list(REMOVE_DUPLICATES _qore_catalog_owners)
        list(SORT _qore_catalog_owners)

        # The manifest of this generation is written at configure time and copied
        # into the catalog root by the reconciliation pass.  Its content is a pure
        # function of the recorded fragment set, so an unchanged source tree
        # installs a byte-identical manifest.
        set(_qore_catalog_new_manifest
            "${CMAKE_BINARY_DIR}/qore-catalog-manifests/${_qore_catalog_project_key}-${_qore_catalog_root_key}.manifest")
        set(_qore_catalog_manifest_body
            "# Qore i18n catalog install manifest -- generated, do not edit\n")
        string(APPEND _qore_catalog_manifest_body
            "# project: ${_qore_catalog_project}\n")
        string(APPEND _qore_catalog_manifest_body
            "# catalog root: ${_qore_catalog_root}\n")
        string(APPEND _qore_catalog_manifest_body
            "# paths are relative to the catalog root; entries dropped by a later\n")
        string(APPEND _qore_catalog_manifest_body
            "# generation of this project are removed when that generation installs\n")
        foreach (_qore_catalog_fragment IN LISTS _qore_catalog_fragments)
            string(APPEND _qore_catalog_manifest_body "${_qore_catalog_fragment}\n")
        endforeach()
        file(WRITE "${_qore_catalog_new_manifest}" "${_qore_catalog_manifest_body}")

        # DESTDIR and relative-root handling as elsewhere in this file; the manifest is listed in install_manifest.txt
        # without DESTDIR, as file(INSTALL) lists what it installs (qore#9464)
        if (IS_ABSOLUTE "${_qore_catalog_root}")
            set(_qore_catalog_root_expr "\$ENV{DESTDIR}${_qore_catalog_root}")
            set(_qore_catalog_listed_root "${_qore_catalog_root}")
        else()
            set(_qore_catalog_root_expr
                "\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${_qore_catalog_root}")
            set(_qore_catalog_listed_root "\${CMAKE_INSTALL_PREFIX}/${_qore_catalog_root}")
        endif()

        # The obsolete flat layout can only exist below a Qore-managed catalog
        # root: no current generation of this macro installs <domain>/<locale>.json
        # anywhere, and the only thing that ever installed it there was Qore's own
        # pre-fragment-layout macro.
        set(_qore_catalog_sweep_flat FALSE)
        if (DEFINED QORE_CATALOG_DIR AND NOT "${QORE_CATALOG_DIR}" STREQUAL ""
                AND "${_qore_catalog_root}" STREQUAL "${QORE_CATALOG_DIR}")
            set(_qore_catalog_sweep_flat TRUE)
        endif()
        if (DEFINED QORE_CATALOG_INSTALL_DIR AND NOT "${QORE_CATALOG_INSTALL_DIR}" STREQUAL ""
                AND "${_qore_catalog_root}" STREQUAL "${QORE_CATALOG_INSTALL_DIR}")
            set(_qore_catalog_sweep_flat TRUE)
        endif()

        # One pass per component: a component-scoped install must reconcile the
        # fragments it installs, and repeating the pass is idempotent (the second
        # run diffs the manifest the first one just wrote against the same set).
        get_property(_qore_catalog_components GLOBAL PROPERTY
            QORE_CATALOG_INSTALL_COMPONENTS_${_qore_catalog_root_key})
        foreach (_qore_catalog_component IN LISTS _qore_catalog_components)
            set(_qore_catalog_component_args "")
            if (NOT "${_qore_catalog_component}" STREQUAL "")
                set(_qore_catalog_component_args COMPONENT ${_qore_catalog_component})
            endif()
            install(CODE "
set(QORE_CATALOG_ROOT \"${_qore_catalog_root_expr}\")
set(QORE_CATALOG_MANIFEST
    \"\${QORE_CATALOG_ROOT}/.qore-catalog-manifests/${_qore_catalog_project_key}.manifest\")
set(QORE_CATALOG_MANIFEST_LISTED
    \"${_qore_catalog_listed_root}/.qore-catalog-manifests/${_qore_catalog_project_key}.manifest\")
set(QORE_CATALOG_NEW_MANIFEST \"${_qore_catalog_new_manifest}\")
set(QORE_CATALOG_OWNERS \"${_qore_catalog_owners}\")
set(QORE_CATALOG_SWEEP_FLAT ${_qore_catalog_sweep_flat})
include(\"${QORE_CMAKE_DIR}/QoreReconcileCatalogInstall.cmake\")
" ${_qore_catalog_component_args})
        endforeach()
    endforeach()
ENDFUNCTION (QORE_FINALIZE_CATALOG_INSTALL)

# The module will be installed automatically in the 'make install' target.  For directory
# modules every *.qm, *.qc, *.yaml, *.json, *.svg, and *.proto file under the module directory is
# installed via a glob. Source-owned JSON catalogs use the conventions handled by
# QORE_INSTALL_USER_MODULE_CATALOGS(). Installation is independent of the extra-file arguments
# above, which affect the documentation build only.
MACRO (QORE_USER_MODULE _module_file)
    get_filename_component(f ${_module_file} NAME_WE)
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        # CONFIGURE_DEPENDS: see QORE_MODULE_SOURCE_GLOB_NOTE below
        file(GLOB _mod_targets CONFIGURE_DEPENDS
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.qm" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.qc"
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.yaml" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.svg"
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.proto" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.json")
        set(qm_install_subdir "${f}") # install files into a subdir
        #message(STATUS "_mod_targets ${_mod_targets}")
    else()
        set(_mod_targets ${_module_file})
        set(qm_install_subdir "") # common qm file
    endif()

    # any args after the module path are extra resource files (logo SVGs,
    # asyncapi YAMLs, etc.) installed alongside the module
    set (_extra_files ${ARGN})

    # Register the module for the final dependency-wiring pass.  Inter-module
    # build-order dependencies are derived from each module's own %requires
    # directives in QORE_FINALIZE_USER_MODULE_DEPENDENCIES (the single source of
    # truth), run after every module target exists -- so a module may %requires
    # a sibling declared later in this file without any ordering concern.
    set_property(GLOBAL APPEND PROPERTY QORE_USER_MODULE_TARGETS ${f})

    # Add module name to the global list for documentation cross-referencing
    set(QORE_USER_MODULE_NAMES ${QORE_USER_MODULE_NAMES} ${f} CACHE INTERNAL "List of user module names for doc cross-referencing")

    if (DOXYGEN_FOUND)
        # get module name
        #message(STATUS "Preparing generation of documentation for module: ${f}")

        # qdx emits separated class files beside the main module output. Keep
        # each module isolated so identical .qc basenames cannot overwrite
        # another module's inputs before its final Doxygen pass.
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/doxygen/qlib/${f}")

        # prepare needed vars
        set(MOD_DOXYFILE "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${f}")

        # A dependency's tag file does not reexport its imported symbols. Include the
        # reachable module tags, including in-tree binary modules, so references to
        # types such as Logger's native interfaces resolve in downstream modules too.
        _qore_collect_module_doc_tags(${f} _module_doc_tags)
        unset(MOD_DEPS)
        foreach(_tag ${_module_doc_tags})
            # qdx substitutes tag values into a Doxyfile; retain quotes for paths containing spaces.
            list(APPEND MOD_DEPS "-t\"${_tag}\"")
        endforeach()

        SET(EXTRA_FILES)
        foreach(i ${_extra_files})
            SET(EXTRA_FILES ${EXTRA_FILES} ${i})
        endforeach(i)

        # the Doxyfile template's {dot_batch_size} line (see _qore_doxygen_dot_batch_size())
        _qore_doxygen_dot_batch_size(_qore_dot_batch_size)
        set(_qore_qdx_dot_batch_arg)
        if (NOT "${_qore_dot_batch_size}" STREQUAL "")
            set(_qore_qdx_dot_batch_arg --dot-batch-size=${_qore_dot_batch_size})
        endif()

        # prepare QDX arguments
        if (EXTRA_FILES)
            if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
                set(_module_src_dir ${CMAKE_SOURCE_DIR}/qlib/${f})
            else()
                get_filename_component(_module_src_dir ${CMAKE_SOURCE_DIR}/${_module_file} DIRECTORY)
            endif()
            set(_qdx_extra_file_args)
            foreach(i ${EXTRA_FILES})
                list(APPEND _qdx_extra_file_args --extra-files ${i})
            endforeach()
            set(QDX_DOXYFILE_ARGS -T${CMAKE_SOURCE_DIR} -M=${CMAKE_SOURCE_DIR}/${_module_file}:${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${f}.qm.dox.h ${MOD_DEPS} ${CMAKE_SOURCE_DIR}/doxygen/qlib/Doxyfile.cmake.tmpl ${MOD_DOXYFILE} --extra-prefix ${_module_src_dir}/ ${_qdx_extra_file_args} ${_qore_qdx_dot_batch_arg})
            unset(_qdx_extra_file_args)
        else (EXTRA_FILES)
            set(QDX_DOXYFILE_ARGS -T${CMAKE_SOURCE_DIR} -M=${CMAKE_SOURCE_DIR}/${_module_file}:${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${f}.qm.dox.h ${MOD_DEPS} ${CMAKE_SOURCE_DIR}/doxygen/qlib/Doxyfile.cmake.tmpl ${MOD_DOXYFILE} ${_qore_qdx_dot_batch_arg})
        endif (EXTRA_FILES)
        # malformed documentation tables (see design/doc-tables.md) are only warnings by default so
        # that out-of-tree modules keep building; QORE_DOX_TABLE_STRICT promotes them to errors
        set(_qdx_table_arg)
        if (QORE_DOX_TABLE_STRICT)
            set(_qdx_table_arg --strict-tables)
        endif ()
        set(QDX_QMDOXH_ARGS ${_qdx_table_arg} ${CMAKE_SOURCE_DIR}/${_module_file} ${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${f}.qm.dox.h)

        set(_qore_user_java_step)
        if (QORE_GENERATE_JAVA_BINDINGS)
            set(_qore_user_java_step
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QJAR_COMMAND} -i ${CMAKE_BINARY_DIR}/java -m ${f})
        endif()

        # qdx regenerates the base configuration at build time. Keep phase
        # overrides in a wrapper so regeneration cannot erase them, and clean
        # configuration does not need a pre-existing generated Doxyfile.
        set(_qore_user_doxyfile "${MOD_DOXYFILE}")
        if (QORE_DOC_EXTRA_MODULES_${f})
            set(_qore_user_doxyfile "${MOD_DOXYFILE}.initial")
            file(WRITE "${_qore_user_doxyfile}"
                "@INCLUDE = \"${MOD_DOXYFILE}\"\nWARN_IF_DOC_ERROR = NO\n")
        endif()

        _qore_qdx_type_link_args(_type_link_steps _type_link_post_args "${MOD_DOXYFILE}")
        set(_html "${CMAKE_BINARY_DIR}/docs/modules/${f}/html")
        set(_prune_search)
        if (QORE_DOC_PRUNE_SEARCH)
            set(_prune_search COMMAND ${QORE_DOC_PRUNE_SEARCH} "${_html}")
        endif()
        foreach(_target docs-${f} docs-fast-${f})
            add_custom_target(${_target}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/docs/modules/${f}
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} ${QDX_DOXYFILE_ARGS}
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} ${QDX_QMDOXH_ARGS}
                ${_type_link_steps}
                COMMAND ${DOXYGEN_EXECUTABLE} ${_qore_user_doxyfile}
                ${_prune_search}
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${_type_link_post_args} "${_html}/*.html" "${_html}/*.js"
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post "${_html}/search/*.html" "${_html}/search/*.js"
                ${_qore_user_java_step}
                COMMENT "Generating API documentation with Doxygen for module: ${f}"
                VERBATIM
            )
            add_dependencies(${_target} qore)
        endforeach()
        if (QORE_GENERATE_JAVA_BINDINGS)
            _qore_java_bindings_clean(docs-${f})
            _qore_java_bindings_clean(docs-fast-${f})
        endif()

        # Fast documentation skips docs-lang, which normally builds these
        # native tool dependencies before qdx and qjar can load them.
        foreach(_qore_doc_tool ${QORE_DOC_TOOL_MODULES})
            if (TARGET ${_qore_doc_tool})
                add_dependencies(docs-fast-${f} ${_qore_doc_tool})
            endif()
        endforeach()

        # make 'docs' target dependent on this module documentation
        add_dependencies(docs docs-${f})

        # make this dependent on Qore lang and lib documentation targets
        add_dependencies(docs-${f} docs-lang)
        add_dependencies(docs-${f} docs-lib)

        # docs cross-module dependencies are wired comprehensively in
        # QORE_FINALIZE_USER_MODULE_DEPENDENCIES from each module's %requires
        # directives, after every docs-<module> target exists.
    endif (DOXYGEN_FOUND)

    # install qm file
    install(FILES ${_mod_targets}
        DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}
        COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
    # resource subdirectories read relative to get_script_dir() are installed beside the sources; the AOT rules
    # link them beside the qmod as well
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        QORE_USER_MODULE_RESOURCE_DIRS(_mod_resource_dirs ${CMAKE_SOURCE_DIR}/qlib/${f})
        foreach(_mod_resource_dir ${_mod_resource_dirs})
            install(DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f}/${_mod_resource_dir}
                DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}
                COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
        endforeach()
    endif()
    QORE_INSTALL_USER_MODULE_CATALOGS(${f})
    QORE_REPORT_MODULE_DIR_CATALOGS_INSTALL_RULE(${f})
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL(${f} 1)
    else()
        QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL(${f} 0)
    endif()

    # extract and install QM metadata (automatic for user modules)
    if(DEFINED QORE_QM_METADATA_EXECUTABLE AND DEFINED QORE_METADATA_DIR
            AND DEFINED QORE_QM_METADATA_SUBDIR)
        if(DEFINED QORE_EXECUTABLE)
            set(_qore_qm_metadata_command
                ${QORE_EXECUTABLE} ${QORE_QM_METADATA_EXECUTABLE})
        else()
            set(_qore_qm_metadata_command ${QORE_QM_METADATA_EXECUTABLE})
        endif()
        set(_um_qm_meta_files "")
        # use module-specific subdirectory to avoid collisions when
        # different modules contain .qc files with the same basename
        set(_um_meta_dir ${CMAKE_CURRENT_BINARY_DIR}/qm-metadata/${f})
        file(MAKE_DIRECTORY ${_um_meta_dir})
        foreach(_src_file ${_mod_targets})
            get_filename_component(_src_ext ${_src_file} EXT)
            if("${_src_ext}" STREQUAL ".qm" OR "${_src_ext}" STREQUAL ".qc")
                # resolve relative paths to absolute
                if(NOT IS_ABSOLUTE "${_src_file}")
                    set(_src_file "${CMAKE_SOURCE_DIR}/${_src_file}")
                endif()
                get_filename_component(_src_name ${_src_file} NAME)
                set(_meta_out ${_um_meta_dir}/${_src_name}.meta.json)
                if(DEFINED QORE_QM_METADATA_ENV)
                    add_custom_command(OUTPUT ${_meta_out}
                        COMMAND ${CMAKE_COMMAND} -E env
                            ${QORE_QM_METADATA_ENV}
                            ${_qore_qm_metadata_command}
                            ${_src_file} ${_meta_out}
                        DEPENDS ${_src_file}
                        COMMENT "Extracting metadata from ${_src_name}"
                        VERBATIM
                    )
                else()
                    add_custom_command(OUTPUT ${_meta_out}
                        COMMAND ${_qore_qm_metadata_command}
                            ${_src_file} ${_meta_out}
                        DEPENDS ${_src_file}
                        COMMENT "Extracting metadata from ${_src_name}"
                        VERBATIM
                    )
                endif()
                list(APPEND _um_qm_meta_files ${_meta_out})
            endif()
        endforeach()
        if(_um_qm_meta_files)
            add_custom_target(qm-metadata-${f} ALL
                DEPENDS ${_um_qm_meta_files})
            set_property(GLOBAL APPEND PROPERTY
                QORE_QM_METADATA_TARGETS qm-metadata-${f})
            if(QORE_QM_METADATA_DEPENDS)
                add_dependencies(qm-metadata-${f}
                    ${QORE_QM_METADATA_DEPENDS})
            endif()
            # in a directory of the module's own, as in the build: files of the same name in different modules
            # (ServerSentEventConnection.qc of ServerSentEventClient and ServerSentEventHandler) replaced each other
            # in one directory; QoreApiMetadata::QppDocIndex searches the subdirectories (it indexes the metadata that
            # qpp writes only, not that of module sources)
            install(FILES ${_um_qm_meta_files}
                DESTINATION ${QORE_METADATA_DIR}/${QORE_QM_METADATA_SUBDIR}/${f}
                COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
        endif()
    endif()

    # AOT: build a .qmod alongside the .qm source when enabled
    QORE_USER_MODULE_AOT_ENABLED(_qore_user_module_aot)
    if (_qore_user_module_aot)
        if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
            QORE_USER_MODULE_AOT_RULES(${f} 1
                ${CMAKE_SOURCE_DIR}/qlib/${f} ${_mod_targets})
        else()
            QORE_USER_MODULE_AOT_RULES(${f} 0
                ${CMAKE_SOURCE_DIR}/${_module_file} ${_mod_targets})
        endif()
        # Inter-qmod build-order edges are wired comprehensively in
        # QORE_FINALIZE_USER_MODULE_DEPENDENCIES, after every module target
        # exists, from each module's %requires directives.
    endif()
ENDMACRO (QORE_USER_MODULE)

# Parse the module names a user module depends on from the %requires directives
# in its source.  Sets <_out_var> in the caller scope to a de-duplicated list of
# module leaf-names, excluding the "qore" language pseudo-module and self.
#
# Scans the main .qm plus, for split-dir modules, every .qm/.qc in the directory
# (split-dir .qc files carry their own %requires, e.g. DataProvider's .qc files
# `%requires reflection`).  Matches `%requires Foo` and `%requires(reexport) Foo`
# but deliberately NOT `%try-module Foo` (optional dependencies that load
# gracefully when absent, so they must not create hard build-order edges).
#
# Each scanned source is registered on CMAKE_CONFIGURE_DEPENDS so that editing a
# module's %requires re-runs CMake configure (nothing else triggers reconfigure
# on a .qm edit), and the glob itself is CONFIGURE_DEPENDS so that ADDING a .qc
# -- which carries its own %requires -- also re-runs configure and contributes
# its build-order edges.
function(_QORE_PARSE_MODULE_REQUIRES _mod _out_var)
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${_mod})
        file(GLOB _src_files CONFIGURE_DEPENDS
            "${CMAKE_SOURCE_DIR}/qlib/${_mod}/*.qm"
            "${CMAKE_SOURCE_DIR}/qlib/${_mod}/*.qc")
    elseif (EXISTS ${CMAKE_SOURCE_DIR}/qlib/${_mod}.qm)
        set(_src_files "${CMAKE_SOURCE_DIR}/qlib/${_mod}.qm")
    else()
        set(${_out_var} "" PARENT_SCOPE)
        return()
    endif()

    set(_reqs "")
    foreach(_f ${_src_files})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_f})
        file(STRINGS ${_f} _lines)
        set(_in_doc_example FALSE)
        foreach(_line ${_lines})
            # %requires inside doxygen @code/@verbatim example blocks are sample
            # user scripts, not real module dependencies -- skip them.  (Check the
            # @end* markers first; they do not contain the opening token.)
            if (_line MATCHES "@endcode" OR _line MATCHES "@endverbatim")
                set(_in_doc_example FALSE)
            elseif (_line MATCHES "@code" OR _line MATCHES "@verbatim")
                set(_in_doc_example TRUE)
            elseif (NOT _in_doc_example AND
                    _line MATCHES "^%requires(\\(reexport\\))?[ \t]+([^ \t><=\r]+)")
                # capture the module token after an optional (reexport) option, up
                # to the first whitespace or version-operator character
                get_filename_component(_name "${CMAKE_MATCH_2}" NAME_WE)
                if (NOT _name STREQUAL "qore" AND NOT _name STREQUAL "${_mod}")
                    list(APPEND _reqs "${_name}")
                endif()
            endif()
        endforeach()
    endforeach()
    if (_reqs)
        list(REMOVE_DUPLICATES _reqs)
    endif()
    set(${_out_var} "${_reqs}" PARENT_SCOPE)
endfunction()

function(_QORE_DOC_MODULE_REQUIRES _mod _out_var)
    # Source dependencies are immutable within one configure pass. Shared modules
    # must not be reread for every downstream documentation target.
    get_property(_cached GLOBAL PROPERTY QORE_DOC_REQUIRES_${_mod} SET)
    if (NOT _cached)
        _qore_parse_module_requires(${_mod} _requires)
        set_property(GLOBAL PROPERTY QORE_DOC_REQUIRES_${_mod} "${_requires}")
    endif()
    get_property(_requires GLOBAL PROPERTY QORE_DOC_REQUIRES_${_mod})
    set(${_out_var} "${_requires}" PARENT_SCOPE)
endfunction()

# The modules that a module requires directly or through other modules (its %requires, then theirs), each once, from
# the sources of the user modules in qlib; a module whose sources are not there (a binary module) ends its path.
function(_QORE_MODULE_REQUIRES_CLOSURE _mod _out_var)
    _qore_doc_module_requires(${_mod} _pending)
    set(_seen "${_mod}")
    set(_closure "")
    while(_pending)
        list(GET _pending 0 _dep)
        list(REMOVE_AT _pending 0)
        if (_dep IN_LIST _seen)
            continue()
        endif()
        list(APPEND _seen "${_dep}")
        list(APPEND _closure "${_dep}")
        _qore_doc_module_requires(${_dep} _children)
        list(APPEND _pending ${_children})
    endwhile()
    set(${_out_var} "${_closure}" PARENT_SCOPE)
endfunction()

function(_QORE_COLLECT_MODULE_DOC_TAGS _mod _out_var)
    _qore_doc_module_requires(${_mod} _pending)
    # Optional documentation-only roots are used by the final rendering pass.
    list(APPEND _pending ${ARGN})
    set(_seen "${_mod}")
    set(_tags "")
    while(_pending)
        list(GET _pending 0 _dep)
        list(REMOVE_AT _pending 0)
        if (_dep IN_LIST _seen)
            continue()
        endif()
        list(APPEND _seen "${_dep}")
        if (IS_DIRECTORY "${CMAKE_SOURCE_DIR}/qlib/${_dep}"
                OR EXISTS "${CMAKE_SOURCE_DIR}/qlib/${_dep}.qm")
            # Source eligibility also handles user modules whose targets are registered later.
            list(APPEND _tags "${_dep}.tag=../../${_dep}/html")
            _qore_doc_module_requires(${_dep} _children)
            list(APPEND _pending ${_children})
        elseif (IS_DIRECTORY "${CMAKE_SOURCE_DIR}/modules/${_dep}" AND TARGET docs-${_dep})
            get_target_property(_binary_dir docs-${_dep} BINARY_DIR)
            # Input tag paths may be absolute; generated HTML links must remain relocatable.
            list(APPEND _tags "${_binary_dir}/${_dep}.tag=../../${_dep}/html")
        endif()
    endwhile()
    set(${_out_var} "${_tags}" PARENT_SCOPE)
endfunction()

function(QORE_FINALIZE_USER_MODULE_DEPENDENCIES)
    get_property(_qore_user_modules GLOBAL PROPERTY QORE_USER_MODULE_TARGETS)
    foreach(_mod ${_qore_user_modules})
        if (TARGET docs-${_mod} AND QORE_DOC_EXTRA_MODULES_${_mod})
            # Reverse references must not create cycles in the initial tag or
            # AOT graphs. Render them only after the peer indexes exist.
            set(_doc_dependencies docs-${_mod})
            foreach(_doc_dep IN LISTS QORE_DOC_EXTRA_MODULES_${_mod})
                if (TARGET docs-${_doc_dep})
                    list(APPEND _doc_dependencies docs-${_doc_dep})
                endif()
            endforeach()
            _qore_collect_module_doc_tags(${_mod} _doc_tags ${QORE_DOC_EXTRA_MODULES_${_mod}})
            _qore_collect_module_doc_tags(${_mod} _runtime_doc_tags)
            if (_runtime_doc_tags)
                list(REMOVE_ITEM _doc_tags ${_runtime_doc_tags})
            endif()
            set(_quoted_doc_tags "")
            foreach(_tag IN LISTS _doc_tags)
                string(APPEND _quoted_doc_tags " \"${_tag}\"")
            endforeach()
            set(_base "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${_mod}")
            set(_html "${CMAKE_BINARY_DIR}/docs/modules/${_mod}/html")
            file(WRITE "${_base}.final"
                "@INCLUDE = \"${_base}\"\nTAGFILES += ${_quoted_doc_tags}\n"
                "WARN_IF_DOC_ERROR = YES\nGENERATE_TAGFILE =\n")
            set(_prune_search)
            if (QORE_DOC_PRUNE_SEARCH)
                set(_prune_search COMMAND ${QORE_DOC_PRUNE_SEARCH} "${_html}")
            endif()
            add_custom_target(docs-${_mod}-final
                COMMAND ${DOXYGEN_EXECUTABLE} "${_base}.final"
                ${_prune_search}
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND}
                    --post "${_html}" "${_html}/search"
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                COMMENT "Generating docs-${_mod} with documentation-only cross-references"
                VERBATIM)
            add_dependencies(docs-${_mod}-final ${_doc_dependencies})
            add_dependencies(docs docs-${_mod}-final)
        endif()
        # Ensure every optional probe waits for all in-tree binary module targets, including any added after
        # qore_user_module() was called (qore#9394).
        if (TARGET ${_mod}-qmod-optional-check AND DEFINED QORE_AOT_BINARY_MODULE_TARGETS)
            _QORE_QMOD_MAIN_TARGET(_mod_main ${_mod})
            foreach(_qore_aot_binary_module ${QORE_AOT_BINARY_MODULE_TARGETS})
                if (TARGET ${_qore_aot_binary_module})
                    add_dependencies(${_mod}-qmod-optional-check ${_qore_aot_binary_module})
                    if (_mod_main)
                        add_dependencies(${_mod_main} ${_qore_aot_binary_module})
                    endif()
                endif()
            endforeach()
            unset(_mod_main)
        endif()
        # Build-order dependencies are derived solely from the module's own
        # %requires directives -- the single source of truth.  A module's AOT
        # compile loads exactly what it %requires (directly or transitively), so
        # these edges are necessary and sufficient to avoid compiling against a
        # stale dependency .qmod; per-module transitivity covers indirect deps.
        _qore_parse_module_requires(${_mod} _all_deps)
        if (NOT _all_deps)
            continue()
        endif()

        set(_seen "")
        foreach(_dep ${_all_deps})
            get_filename_component(_dep_name ${_dep} NAME_WE)
            list(FIND _seen "${_dep_name}" _si)
            if (NOT _si EQUAL -1)
                continue()
            endif()
            list(APPEND _seen "${_dep_name}")

            if (TARGET docs-${_mod} AND TARGET docs-${_dep_name})
                add_dependencies(docs-${_mod} docs-${_dep_name})
            endif()

            if (TARGET ${_mod}-qmod)
                if (TARGET ${_dep_name})
                    # Only wire a build-order edge to a sibling qore module target, not to an
                    # unrelated third-party target that happens to share the dependency's name
                    # (e.g. nghttp2's "json" FetchContent target collides with the external qore
                    # "json" module).  Qore module targets live in the source tree; FetchContent
                    # targets live under a "/_deps/" build directory -- use SOURCE_DIR to tell
                    # them apart.
                    get_target_property(_dep_src_dir ${_dep_name} SOURCE_DIR)
                    if (NOT _dep_src_dir MATCHES "/_deps/")
                        _QORE_QMOD_MAIN_TARGET(_mod_main ${_mod})
                        add_dependencies(${_mod_main} ${_dep_name})
                        if (TARGET ${_mod}-qmod-optional-check)
                            add_dependencies(${_mod}-qmod-optional-check ${_dep_name})
                        endif()
                        unset(_mod_main)
                    endif()
                    unset(_dep_src_dir)
                endif()
                QORE_QMOD_ADD_MODULE_DEPENDENCY(${_mod} ${_dep_name})
            endif()
        endforeach()
        # a variant of the module (compiled without an optional module) loads the same variant of each module that
        # it requires, directly or through modules that have no variants (ex: AwsS3DataProvider.without-xml.qmod
        # loads RestClient.without-xml.qmod through AwsRestClient), so the variants follow the variants of every
        # module in the closure of its requirements: otherwise an incremental build can compile a variant against a
        # stale variant of a dependency, which fails if a module on the path requires a newer version of it
        if (TARGET ${_mod}-qmod-variants)
            _qore_module_requires_closure(${_mod} _closure)
            foreach(_dep_name IN LISTS _closure)
                if (TARGET ${_dep_name}-qmod-variants)
                    add_dependencies(${_mod}-qmod-variants ${_dep_name}-qmod-variants)
                endif()
            endforeach()
        endif()
    endforeach()
endfunction()

# Install qore native/user module (.qm file) into proper location.
#
# When packaging a native module, call after QORE_EXTERNAL_BINARY_MODULE.
# Pure Qore module projects do not need a native module documentation index.
#
# Param #1: path to the module; e.g. "qlib/RestHandler.qm"
# Param #2: list of module dependencies separated by semicolon; e.g. "HttpServerUtil;Mime;Util"
#
# Example:
#     qore_module_user_module("qlib/RestHandler.qm" "HttpServerUtil;Mime;Util")
#
# The module will be installed automatically in 'make install' target.
#
# With QORE_BUILD_AOT_MODULES, the module is also compiled to a qmod with qcc, which runs with QORE_QM_METADATA_ENV.
# Set before this call (qore#8654):
# - QORE_QMOD_COMPILE_ENV: NAME=value assignments (or --unset=NAME) added to the environment of the qcc compile of
#   every module, and of the check of its sources
# - QORE_QMOD_COMPILE_ENV_<name>: the same for the module <name> only, applied after QORE_QMOD_COMPILE_ENV
# - QORE_QMOD_COMPILE_DEPENDS, QORE_QMOD_COMPILE_DEPENDS_<name>: files (absolute paths) that the compile reads without
#   qcc recording them, so that the qmod is rebuilt when they change, and targets (any other entry), which the build
#   only runs before the compile: name the files that a target writes too; an entry can be a generator expression,
#   which can give a list of files or nothing, a relative path in it resolved as CMake resolves a relative entry
# A value can contain spaces and '=', but not ';' (which separates the entries) nor a newline, and cannot end with a
# backslash (which joins the entry to the next one); an entry that is neither NAME=value nor --unset=NAME is a
# configuration error.  A changed value changes only the compile commands of the modules that it applies to, so only
# their qmods are rebuilt; a module that requires one of them is rebuilt only if that module's qmod changed.  With
# the qmod build cache (QORE_QMOD_CACHE_DIR), the files and the variables assigned are part of the module's key, and
# so of the keys of the modules that require it; a module whose files change while it is compiled is not stored.
# QORE_HAVE_QMOD_COMPILE_ENV is TRUE with a QoreMacros that has these variables.
#
# The API metadata of the module's sources (<file>.meta.json) is installed into
# ${QORE_METADATA_DIR}/<binary module>/, one directory for all the user modules of the binary module, as the module
# packages expect it (Debian: usr/share/qore/metadata/<module>/; RPM: %{_datadir}/qore/metadata/<module>/*.meta.json).
# Files of the same name in two user modules replace each other there, and the configuration warns of them.  Set
# QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT to "per-module" before the calls to install the metadata of each user
# module into ${QORE_METADATA_DIR}/<binary module>/<user module>/ instead (QoreApiMetadata::QppDocIndex, which qls
# uses, searches the subdirectories; it indexes the metadata that qpp writes only, not that of module sources); the
# module's package file lists must then name the subdirectories.  QORE_HAVE_EXTERNAL_USER_MODULE_METADATA_LAYOUT is
# TRUE with a QoreMacros that has the variable.
#
# Example (a module that imports Java classes of a jar that the target my-provider-jar generates):
#     set(QORE_QMOD_COMPILE_ENV_MyDataProvider "QORE_JNI_CLASSPATH=${CMAKE_BINARY_DIR}/my-provider.jar")
#     set(QORE_QMOD_COMPILE_DEPENDS_MyDataProvider my-provider-jar ${CMAKE_BINARY_DIR}/my-provider.jar)
#     qore_external_user_module("qlib/MyDataProvider" "")
MACRO (QORE_EXTERNAL_USER_MODULE _module_file _mod_deps)
    get_filename_component(f ${_module_file} NAME_WE)
    unset(_mod_targets)
    unset(_mod_jar_targets)
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        # QORE_MODULE_SOURCE_GLOB_NOTE: this glob is the module's file list for
        # install(FILES), for the doc/metadata rules, and (via the variadic
        # ARGN of QORE_USER_MODULE_AOT_RULES) for the AOT .qmod rule's DEPENDS.
        # Without CONFIGURE_DEPENDS, adding a .qc to a split-dir module does not
        # re-run configure, so the new file is absent from all three: it is never
        # installed (leaving an installed source tree that cannot parse) and the
        # .qmod is not rebuilt even though `qcc -m <dir>` compiles the whole
        # directory, so the AOT artifact goes stale against a file it consumes.
        file(GLOB _mod_targets CONFIGURE_DEPENDS
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.qm" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.qc"
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.yaml" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.svg"
            "${CMAKE_SOURCE_DIR}/qlib/${f}/*.proto" "${CMAKE_SOURCE_DIR}/qlib/${f}/*.json")
        file(GLOB _mod_jar_targets CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/qlib/${f}/jar/*.jar")
        set(qm_install_subdir "${f}") # install files into a subdir
        #message(STATUS "_mod_targets ${_mod_targets}")
    else()
        set(_mod_targets ${_module_file})
        set(qm_install_subdir "") # common qm file
    endif()

    if (DOXYGEN_FOUND)
        # get module name
        #message(STATUS "Preparing generation of documentation for module: ${f}")

        # prepare directories for the documentation
        file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/doxygen/qlib/${f})

        # prepare needed vars
        set(MOD_DOXYFILE "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${f}")
        set(CURRENT_MODULE_NAME ${f})
        set(TAGFILES "")
        if (DEFINED _external_module_name AND NOT "${_external_module_name}" STREQUAL "")
            list(APPEND TAGFILES "\"${CMAKE_BINARY_DIR}/${_external_module_name}.tag=../../${_external_module_name}/html\"")
        endif()
        foreach(i ${_mod_deps})
            # we must use relative directories for tags; using absolute paths for tags will break the documentation
            # when used on any system except the one where it's generated
            list(APPEND TAGFILES "\"${CMAKE_BINARY_DIR}/${i}.tag=../../${i}/html\"")
        endforeach(i)
        string (REPLACE ";" " " TAGFILES "${TAGFILES}")

        set(_dox_output ${CMAKE_BINARY_DIR}/docs/${f})
        set(_dox_input "")
        foreach(fn0 ${_mod_targets})
            get_filename_component(fn1 ${fn0} NAME)
            get_filename_component(fn_ext ${fn0} EXT)
            # Resources are installed with the module, but qdx only generates
            # documentation headers for Qore source files.
            if("${fn_ext}" STREQUAL ".qm" OR "${fn_ext}" STREQUAL ".qc")
                list(APPEND _dox_input "${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${fn1}.dox.h")
            endif()
        endforeach(fn0)
        _qore_doxygen_paths(_dox_input ${_dox_input})

        # prepare QDX arguments - process .qm file
        qore_configure_module_doxygen("${QORE_USERMODULE_DOXYGEN_TEMPLATE}" "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${f}")
        set(QDX_QMDOXH_ARGS ${CMAKE_SOURCE_DIR}/${_module_file} ${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${f}.qm.dox.h)

        # Build list of qdx commands for all .qc files
        set(_qdx_qc_commands "")
        foreach(fn0 ${_mod_targets})
            get_filename_component(fn1 ${fn0} NAME)
            get_filename_component(fn_ext ${fn0} EXT)
            if("${fn_ext}" STREQUAL ".qc")
                list(APPEND _qdx_qc_commands COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} ${fn0} ${CMAKE_BINARY_DIR}/doxygen/qlib/${f}/${fn1}.dox.h)
            endif()
        endforeach(fn0)

        # add CMake target for the documentation
        set(QORE_QMOD_FNAME ${f}) # used for configure_file line below

        file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/docs/${f}/${qm_install_subdir}/)
        _qore_qdx_type_link_args(_type_link_steps _type_link_post_args "${MOD_DOXYFILE}")
        add_custom_target(docs-${f}
            # Process the .qm file
            COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} ${QDX_QMDOXH_ARGS}
            # Process all .qc files
            ${_qdx_qc_commands}
            # Link the types of the language and of the modules given without their namespace
            ${_type_link_steps}
            # Run doxygen
            COMMAND ${DOXYGEN_EXECUTABLE} ${MOD_DOXYFILE}
            COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${_type_link_post_args} ${CMAKE_BINARY_DIR}/docs/${f}/html/*.html ${CMAKE_BINARY_DIR}/docs/${f}/html/*.js
            COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/docs/${f}/html/search/*.html ${CMAKE_BINARY_DIR}/docs/${f}/html/search/*.js

            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            COMMENT "Generating API documentation with Doxygen for: ${f}" VERBATIM
        )
        if (TARGET qore)
            add_dependencies(docs-${f} qore)
        endif ()

        # make 'docs' target dependent on this module documentation
        add_dependencies(docs docs-${f})

        # make this dependent on the other module targets
        add_dependencies(docs-${f} docs-module)
        foreach(i ${_mod_deps})
            add_dependencies(docs-${f} docs-${i})
        endforeach(i)
    endif (DOXYGEN_FOUND)

    # install user module files
    install(FILES ${_mod_targets}
        DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}
        COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
    # resource subdirectories read relative to get_script_dir() are installed beside the sources; the AOT rules
    # link them beside the qmod as well
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        QORE_USER_MODULE_RESOURCE_DIRS(_mod_resource_dirs ${CMAKE_SOURCE_DIR}/qlib/${f})
        foreach(_mod_resource_dir ${_mod_resource_dirs})
            install(DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f}/${_mod_resource_dir}
                DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}
                COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
        endforeach()
    endif()
    QORE_INSTALL_USER_MODULE_CATALOGS(${f})
    QORE_REPORT_MODULE_DIR_CATALOGS_INSTALL_RULE(${f})
    if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
        QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL(${f} 1)
    else()
        QORE_AOT_REMOVE_INSTALLED_QMODS_FOR_SOURCE_INSTALL(${f} 0)
    endif()
    if (_mod_jar_targets)
        install(FILES ${_mod_jar_targets}
            DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}/jar
            COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
        message(STATUS "called install for ${_mod_jar_targets} -> ${QORE_USER_MODULES_DIR}/${qm_install_subdir}/jar")
    endif()

    # extract and install QM metadata (automatic for external user modules)
    if(DEFINED QORE_QM_METADATA_EXECUTABLE AND DEFINED QORE_METADATA_DIR
            AND DEFINED _external_module_name)
        if(DEFINED QORE_EXECUTABLE)
            set(_qore_qm_metadata_command
                ${QORE_EXECUTABLE} ${QORE_QM_METADATA_EXECUTABLE})
        else()
            set(_qore_qm_metadata_command ${QORE_QM_METADATA_EXECUTABLE})
        endif()
        set(_ext_qm_meta_files "")
        # use module-specific subdirectory to avoid collisions when
        # different modules contain .qc files with the same basename
        set(_ext_meta_dir ${CMAKE_CURRENT_BINARY_DIR}/qm-metadata/${f})
        file(MAKE_DIRECTORY ${_ext_meta_dir})
        foreach(_src_file ${_mod_targets})
            get_filename_component(_src_ext ${_src_file} EXT)
            if("${_src_ext}" STREQUAL ".qm" OR "${_src_ext}" STREQUAL ".qc")
                # resolve relative paths to absolute
                if(NOT IS_ABSOLUTE "${_src_file}")
                    set(_src_file "${CMAKE_SOURCE_DIR}/${_src_file}")
                endif()
                get_filename_component(_src_name ${_src_file} NAME)
                set(_meta_out ${_ext_meta_dir}/${_src_name}.meta.json)
                if(DEFINED QORE_QM_METADATA_ENV)
                    add_custom_command(OUTPUT ${_meta_out}
                        COMMAND ${CMAKE_COMMAND} -E env
                            ${QORE_QM_METADATA_ENV}
                            ${_qore_qm_metadata_command}
                            ${_src_file} ${_meta_out}
                        DEPENDS ${_src_file}
                        COMMENT "Extracting metadata from ${_src_name}"
                        VERBATIM
                    )
                else()
                    add_custom_command(OUTPUT ${_meta_out}
                        COMMAND ${_qore_qm_metadata_command}
                            ${_src_file} ${_meta_out}
                        DEPENDS ${_src_file}
                        COMMENT "Extracting metadata from ${_src_name}"
                        VERBATIM
                    )
                endif()
                list(APPEND _ext_qm_meta_files ${_meta_out})
            endif()
        endforeach()
        if(_ext_qm_meta_files)
            if(NOT TARGET ${_external_module_name}-qm-metadata)
                add_custom_target(${_external_module_name}-qm-metadata ALL)
            endif()
            add_custom_target(qm-metadata-${f} ALL
                DEPENDS ${_ext_qm_meta_files})
            set_property(GLOBAL APPEND PROPERTY
                QORE_QM_METADATA_TARGETS qm-metadata-${f})
            add_dependencies(${_external_module_name}-qm-metadata
                qm-metadata-${f})
            if(QORE_QM_METADATA_DEPENDS)
                add_dependencies(qm-metadata-${f}
                    ${QORE_QM_METADATA_DEPENDS})
            endif()
            # flat in the binary module's directory, which the module packages expect, unless the module asks for a
            # directory per user module; see the documentation above
            if(NOT DEFINED QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT
                    OR QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT STREQUAL "flat")
                set(_ext_meta_dest ${QORE_METADATA_DIR}/${_external_module_name})
                # files of the same name in two user modules replace each other in one directory
                get_property(_ext_meta_seen GLOBAL PROPERTY QORE_EXTERNAL_METADATA_FILES_${_external_module_name})
                foreach(_ext_meta_file ${_ext_qm_meta_files})
                    get_filename_component(_ext_meta_base ${_ext_meta_file} NAME)
                    # names that differ in case only are one file on a file system that ignores the case
                    string(TOLOWER "${_ext_meta_base}" _ext_meta_key)
                    foreach(_ext_meta_prev ${_ext_meta_seen})
                        string(REPLACE "|" ";" _ext_meta_prev_parts "${_ext_meta_prev}")
                        list(GET _ext_meta_prev_parts 0 _ext_meta_prev_base)
                        list(GET _ext_meta_prev_parts 1 _ext_meta_prev_module)
                        if(_ext_meta_prev_base STREQUAL _ext_meta_key)
                            message(WARNING "qore_external_user_module(): the API metadata ${_ext_meta_base} of user "
                                "module ${f} replaces that of user module ${_ext_meta_prev_module} in "
                                "${_ext_meta_dest}; set QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT to per-module to "
                                "install each user module's metadata in a directory of its own")
                        endif()
                    endforeach()
                    set_property(GLOBAL APPEND PROPERTY QORE_EXTERNAL_METADATA_FILES_${_external_module_name}
                        "${_ext_meta_key}|${f}")
                endforeach()
            elseif(QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT STREQUAL "per-module")
                set(_ext_meta_dest ${QORE_METADATA_DIR}/${_external_module_name}/${f})
            else()
                message(FATAL_ERROR "qore_external_user_module(): QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT is "
                    "\"${QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT}\"; it can be flat (the default) or per-module")
            endif()
            install(FILES ${_ext_qm_meta_files}
                DESTINATION ${_ext_meta_dest}
                COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
        endif()
    endif()

    # AOT: build a .qmod alongside the .qm source when enabled
    QORE_USER_MODULE_AOT_ENABLED(_qore_user_module_aot)
    if (_qore_user_module_aot)
        set(_qore_report_external_qmod TRUE)
        if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/qlib/${f})
            QORE_USER_MODULE_AOT_RULES(${f} 1
                ${CMAKE_SOURCE_DIR}/qlib/${f} ${_mod_targets})
        else()
            QORE_USER_MODULE_AOT_RULES(${f} 0
                ${CMAKE_SOURCE_DIR}/${_module_file} ${_mod_targets})
        endif()
        unset(_qore_report_external_qmod)
        foreach(_dep ${_mod_deps})
            get_filename_component(_dep_name ${_dep} NAME_WE)
            if (TARGET ${_dep_name})
                _QORE_QMOD_MAIN_TARGET(_mod_main ${f})
                add_dependencies(${_mod_main} ${_dep_name})
                unset(_mod_main)
            endif()
            QORE_QMOD_ADD_MODULE_DEPENDENCY(${f} ${_dep_name})
        endforeach()
        get_property(_qore_external_user_modules GLOBAL PROPERTY QORE_EXTERNAL_USER_MODULE_TARGETS)
        foreach(_existing_mod ${_qore_external_user_modules})
            get_property(_existing_deps GLOBAL PROPERTY QORE_EXTERNAL_USER_MODULE_DEPS_${_existing_mod})
            foreach(_dep ${_existing_deps})
                get_filename_component(_dep_name ${_dep} NAME_WE)
                if ("${_dep_name}" STREQUAL "${f}")
                    QORE_QMOD_ADD_MODULE_DEPENDENCY(${_existing_mod} ${f})
                endif()
            endforeach()
        endforeach()
        set_property(GLOBAL APPEND PROPERTY QORE_EXTERNAL_USER_MODULE_TARGETS ${f})
        set_property(GLOBAL PROPERTY QORE_EXTERNAL_USER_MODULE_DEPS_${f} "${_mod_deps}")
    endif()
ENDMACRO (QORE_EXTERNAL_USER_MODULE)

# Configure a two-phase documentation build for an external binary module that
# contains one or more user sub-modules, so that the binary module's mainpage
# and other doc pages can cross-reference symbols in the user module docs via
# @ref.
#
# Must be called AFTER qore_external_binary_module() and all
# qore_external_user_module() calls for the sub-modules.
#
# The binary module docs are laid out as ${CMAKE_BINARY_DIR}/docs/${binary}/html/
# and user module docs as ${CMAKE_BINARY_DIR}/docs/${usermod}/html/, so the
# correct binary-to-user relative path is "../../${usermod}/html" (two levels
# of ".." to escape the binary module's html subdirectory to the shared docs/
# parent).
#
# Param #1: binary module name (e.g. "krb5")
# Param #2: list of user module names separated by semicolons
#           (e.g. "Krb5Util" or "NcursesUi;NcursesReplUi")
#
# Example:
#     qore_external_binary_module(krb5 ${PROJECT_VERSION})
#     qore_external_user_module("qlib/Krb5Util" "")
#     qore_binary_module_two_phase_docs(krb5 "Krb5Util")
# Keep tag files owned by the initial pass. Parallel final passes read the same
# complete indexes and must never truncate or rewrite them while another reads.
# Optional arguments after _dependencies: the file that the final pass writes its
# Doxygen warnings to (WARN_LOGFILE), then the command that checks them, which
# runs Doxygen itself (given after "--"), prints the log whatever its exit code
# (Doxygen then writes its errors only to the log) and fails the target (see
# QORE_BUNDLED_MODULE_TWO_PHASE_DOCS()).
function(_QORE_ADD_MODULE_DOC_FINAL_PASS _target _doxyfile _html _tags _dependencies)
    set(_warn_log "")
    set(_check_command "")
    if (ARGC GREATER 5)
        list(GET ARGN 0 _warn_log)
        list(SUBLIST ARGN 1 -1 _check_command)
    endif()
    file(READ "${_doxyfile}" _existing_config)
    separate_arguments(_candidate_tags UNIX_COMMAND "${_tags}")
    set(_additional_tags "")
    foreach(_tag IN LISTS _candidate_tags)
        string(REGEX REPLACE "=.*$" "=" _tag_path "${_tag}")
        string(FIND "${_existing_config}" "${_tag_path}" _existing_tag)
        if (_existing_tag EQUAL -1)
            string(APPEND _additional_tags " \"${_tag}\"")
        endif()
    endforeach()
    configure_file("${_doxyfile}" "${_doxyfile}.final" COPYONLY)
    file(APPEND "${_doxyfile}.final"
        "\n# Final pass: resolve cross-references without rewriting shared indexes\n"
        "TAGFILES += ${_additional_tags}\nWARN_IF_DOC_ERROR = YES\nGENERATE_TAGFILE =\n")
    if (_warn_log)
        # the check runs the pass and prints its warnings and errors
        file(APPEND "${_doxyfile}.final" "WARN_LOGFILE = \"${_warn_log}\"\n")
    else()
        set(_check_command "")
    endif()
    file(APPEND "${_doxyfile}"
        "\n# Initial pass: generate the index before resolving reverse references\n"
        "WARN_IF_DOC_ERROR = NO\n")
    if (_check_command)
        set(_doxygen_command ${_check_command} -- ${DOXYGEN_EXECUTABLE} "${_doxyfile}.final")
    else()
        set(_doxygen_command ${DOXYGEN_EXECUTABLE} "${_doxyfile}.final")
    endif()
    add_custom_target(${_target}-final
        COMMAND ${_doxygen_command}
        COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND}
            --post "${_html}" "${_html}/search"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        COMMENT "Generating ${_target} with complete module cross-references"
        VERBATIM)
    add_dependencies(${_target}-final ${_dependencies})
    add_dependencies(docs ${_target}-final)
endfunction()

MACRO (QORE_BINARY_MODULE_TWO_PHASE_DOCS _binary_module _user_modules)
    if (DOXYGEN_FOUND)
        set(_qb2pd_dependencies docs-module)
        foreach(_qb2pd_um ${_user_modules})
            list(APPEND _qb2pd_dependencies docs-${_qb2pd_um})
        endforeach()
        foreach(_qb2pd_module ${_binary_module} ${_user_modules})
            set(_qb2pd_tags "")
            foreach(_qb2pd_peer ${_binary_module} ${_user_modules})
                if (NOT "${_qb2pd_peer}" STREQUAL "${_qb2pd_module}")
                    string(APPEND _qb2pd_tags
                        " \"${CMAKE_BINARY_DIR}/${_qb2pd_peer}.tag=../../${_qb2pd_peer}/html\"")
                endif()
            endforeach()
            if ("${_qb2pd_module}" STREQUAL "${_binary_module}")
                set(_qb2pd_target docs-module)
                set(_qb2pd_file "${CMAKE_BINARY_DIR}/Doxyfile")
            else()
                set(_qb2pd_target docs-${_qb2pd_module})
                set(_qb2pd_file "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${_qb2pd_module}")
            endif()
            _qore_add_module_doc_final_pass(${_qb2pd_target} "${_qb2pd_file}"
                "${CMAKE_BINARY_DIR}/docs/${_qb2pd_module}/html"
                "${_qb2pd_tags}" "${_qb2pd_dependencies}")
        endforeach()
    endif()
ENDMACRO (QORE_BINARY_MODULE_TWO_PHASE_DOCS)

# the directory of this file, for the scripts of the Qore source tree that its functions use
set(_QORE_MACROS_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Called after all bundled native and user documentation targets are registered.
# User modules already import the initial native indexes. A native module's final
# pass imports only the tag files of the modules its documentation references,
# listed in QORE_DOC_REFERENCE_MODULES_<module> (native or user module names: for
# example user modules that link back to the native module's landing page and
# the peers its pages @ref); a module without the variable imports no peer tags.
# Importing every index would copy the symbols of all of them into the module's
# own search data (about 38 MB per module) and its namespace lists. A missing entry
# makes the reference a Doxygen warning in the final pass (WARN_IF_DOC_ERROR = YES),
# which the check described below turns into an error.
# This is the native-module counterpart of QORE_DOC_EXTRA_MODULES_<module> (user
# modules: the %requires closure plus these documentation-only extras): the
# listed modules are the documentation-only references, but a native module has no
# %requires closure, so the list is its complete peer set.
# A listed name must be a module passed in _binary_modules or _user_modules, else
# configure fails (a typo would otherwise silently drop the tag). The one
# exception is a name in _binary_modules that is not built in this configuration
# (an optional module such as mongodb), which is skipped.
# With Python 3, the final pass fails when its documentation refers to a symbol
# or page that the tag file of a module outside the list defines
# (doxygen/check-module-doc-references.py, issue #6367): a missing entry would
# otherwise only be a warning.
function(QORE_BUNDLED_MODULE_TWO_PHASE_DOCS _binary_modules _user_modules)
    if (NOT DOXYGEN_FOUND)
        return()
    endif()
    set(_dependencies docs-lang docs-lib)
    set(_binaries "")
    foreach(_module IN LISTS _binary_modules)
        if (TARGET docs-${_module})
            list(APPEND _binaries "${_module}")
            list(APPEND _dependencies docs-${_module})
        endif()
    endforeach()
    foreach(_module IN LISTS _user_modules)
        list(APPEND _dependencies docs-${_module})
    endforeach()
    # the tag files of every module, which the check of the warnings of a final pass maps a reference with
    set(_check_tags "")
    if (NOT DEFINED QORE_DOC_REFERENCE_CHECK_SCRIPT)
        set(QORE_DOC_REFERENCE_CHECK_SCRIPT "${_QORE_MACROS_DIR}/../doxygen/check-module-doc-references.py")
    endif()
    if (NOT Python3_EXECUTABLE)
        find_package(Python3 COMPONENTS Interpreter QUIET)
    endif()
    if (Python3_EXECUTABLE AND EXISTS "${QORE_DOC_REFERENCE_CHECK_SCRIPT}")
        foreach(_peer IN LISTS _binaries)
            list(APPEND _check_tags --tag "${_peer}=${CMAKE_BINARY_DIR}/modules/${_peer}/${_peer}.tag")
        endforeach()
        foreach(_peer IN LISTS _user_modules)
            list(APPEND _check_tags --tag "${_peer}=${CMAKE_BINARY_DIR}/${_peer}.tag")
        endforeach()
    endif()
    foreach(_module IN LISTS _binaries)
        set(_tags "")
        foreach(_peer IN LISTS QORE_DOC_REFERENCE_MODULES_${_module})
            if ("${_peer}" STREQUAL "${_module}")
                message(FATAL_ERROR
                    "QORE_DOC_REFERENCE_MODULES_${_module} lists the module itself")
            endif()
            list(FIND _binaries "${_peer}" _binary_index)
            list(FIND _user_modules "${_peer}" _user_index)
            list(FIND _binary_modules "${_peer}" _declared_index)
            if (NOT _binary_index EQUAL -1)
                string(APPEND _tags
                    " \"${CMAKE_BINARY_DIR}/modules/${_peer}/${_peer}.tag=../../${_peer}/html\"")
            elseif (NOT _user_index EQUAL -1)
                string(APPEND _tags " \"${CMAKE_BINARY_DIR}/${_peer}.tag=../../${_peer}/html\"")
            elseif (_declared_index EQUAL -1)
                message(FATAL_ERROR
                    "QORE_DOC_REFERENCE_MODULES_${_module} lists \"${_peer}\", which is neither a "
                    "bundled binary module nor a user module")
            endif()
        endforeach()
        set(_check "")
        if (_check_tags)
            set(_allowed "")
            foreach(_peer IN LISTS QORE_DOC_REFERENCE_MODULES_${_module})
                list(APPEND _allowed --allowed "${_peer}")
            endforeach()
            set(_warn_log "${CMAKE_BINARY_DIR}/modules/${_module}/doc-final-warnings.log")
            set(_check "${_warn_log}" "${Python3_EXECUTABLE}" -I
                "${QORE_DOC_REFERENCE_CHECK_SCRIPT}" --module "${_module}" --log "${_warn_log}"
                --list-variable "QORE_DOC_REFERENCE_MODULES_${_module}" ${_allowed} ${_check_tags})
        endif()
        _qore_add_module_doc_final_pass(docs-${_module}
            "${CMAKE_BINARY_DIR}/modules/${_module}/Doxyfile"
            "${CMAKE_BINARY_DIR}/docs/modules/${_module}/html" "${_tags}" "${_dependencies}" ${_check})
    endforeach()
endfunction()


# Install qore native/user modules (qm files) into the proper location.
# Example:
#   set(QM_FILES foo.qm bar.qm)
#   qore_user_modules(${QM_FILES})
# Files will be installed automatically in 'make install' target
MACRO (QORE_USER_MODULES _inputs)
    # first - handle qlib documentation
    if (NOT DOXYGEN_FOUND)
        find_package(Doxygen)
    endif()
    foreach(f ${_inputs})
        unset(_mod_targets)
        if (IS_DIRECTORY ${CMAKE_SOURCE_DIR}/${f})
            if (${f} MATCHES "^qlib/")
                string(LENGTH "${f}" f_len)
                MATH(EXPR f_len "${f_len}-5")
                string(SUBSTRING ${f} 5 ${f_len} new_f)

                # CONFIGURE_DEPENDS: see QORE_MODULE_SOURCE_GLOB_NOTE above
                file(GLOB _mod_targets CONFIGURE_DEPENDS
                    "${CMAKE_SOURCE_DIR}/${f}/*.qm" "${CMAKE_SOURCE_DIR}/${f}/*.qc"
                    "${CMAKE_SOURCE_DIR}/${f}/*.yaml" "${CMAKE_SOURCE_DIR}/${f}/*.svg"
                    "${CMAKE_SOURCE_DIR}/${f}/*.proto" "${CMAKE_SOURCE_DIR}/${f}/*.json")
                set(qm_install_subdir "${new_f}") # install files into a subdir
                #message(STATUS "_mod_targets ${_mod_targets}")
            else()
                file(GLOB _mod_targets CONFIGURE_DEPENDS
                    "${CMAKE_SOURCE_DIR}/${f}/*.qm" "${CMAKE_SOURCE_DIR}/${f}/*.qc")
                set(qm_install_subdir "${f}") # install files into a subdir
                #message(STATUS "_mod_targets ${_mod_targets}")
            endif()
        else()
            set(_mod_targets ${f})
            set(qm_install_subdir "") # common qm file
        endif()

        if (xDOXYGEN_FOUND)
            get_filename_component(file ${f} NAME_WE)
            #message(STATUS "Doxyfile for ${file}")
            set(CURRENT_MODULE_NAME ${_file}) # used for configure_file line below
            set(_dox_input ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR} ${MODULE_DOX_INPUT})
            qore_configure_module_doxygen("${QORE_USERMODULE_DOXYGEN_TEMPLATE}" "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${file}")
            file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/docs/${file}/${qm_install_subdir}/)
            add_custom_target(docs-${file}
                ${DOXYGEN_EXECUTABLE} ${CMAKE_BINARY_DIR}/doxygen/Doxyfile.${file}
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/html/*.html ${CMAKE_BINARY_DIR}/html/*.js
                COMMAND ${CMAKE_COMMAND} -E env ${QORE_DOCS_ENV} ${QORE_QDX_COMMAND} --post ${CMAKE_BINARY_DIR}/html/search/*.html ${CMAKE_BINARY_DIR}/html/search/*.js
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMENT "Generating API documentation with Doxygen for: ${file}" VERBATIM
            )
            if (TARGET qore)
                add_dependencies(docs-${file} qore)
            endif ()
            add_dependencies(docs docs-${file})
        endif (xDOXYGEN_FOUND)
        # install qm files
        install(FILES ${_mod_targets}
            DESTINATION ${QORE_USER_MODULES_DIR}/${qm_install_subdir}
            COMPONENT ${QORE_QM_SOURCE_INSTALL_COMPONENT})
    endforeach(f)
ENDMACRO (QORE_USER_MODULES)


# Make distributable (source code) tarball. Target 'make dist'
MACRO (QORE_DIST _version)
    # packaging related stuff
    string(TOLOWER ${CMAKE_PROJECT_NAME} CPACK_PACKAGE_NAME)
    SET(CPACK_PACKAGE_VERSION "${_version}")
    SET(CPACK_SOURCE_GENERATOR "TBZ2")
    SET(CPACK_SOURCE_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}")
    SET(CPACK_IGNORE_FILES "/CVS/;/#;~$;__pycache__;[^_a-zA-Z]core\\\\.(:?!\\\\W+(h|hpp|c|cpp)\\\\b);qorusproject\\\\.json;\\\\.tar.gz$;/CMakeFiles/;CMakeCache.txt;refresh-copyright-and-license.pl;/\\\\..*;/build.*/")
    SET(CPACK_SOURCE_IGNORE_FILES ${CPACK_IGNORE_FILES})
    INCLUDE(CPack)
    # simulate autotools' "make dist"
    add_custom_target(dist COMMAND ${CMAKE_MAKE_PROGRAM} package_source)

    message(STATUS "")
    message(STATUS "Tarball creation target: make dist")
    message(STATUS "")

ENDMACRO (QORE_DIST)

# prints a summary of configuration
MACRO (QORE_CONFIG_INFO)
    MESSAGE(STATUS "")
    MESSAGE(STATUS "-----------------------------")
    MESSAGE(STATUS "System: ${CMAKE_SYSTEM}")
    MESSAGE(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
    MESSAGE(STATUS "Prefix: ${CMAKE_INSTALL_PREFIX}")
    IF (APPLE)
        MESSAGE(STATUS "Archs: ${CMAKE_OSX_ARCHITECTURES}")
    ENDIF (APPLE)
    MESSAGE(STATUS "C Compiler: ${CMAKE_C_COMPILER} - ${CMAKE_C_COMPILER_ID} - ${CMAKE_C_COMPILER_VERSION}")
    MESSAGE(STATUS "C Flags: ${CMAKE_C_FLAGS}")
    MESSAGE(STATUS "C Flags debug: ${CMAKE_C_FLAGS_DEBUG}")
    MESSAGE(STATUS "C Flags release: ${CMAKE_C_FLAGS_RELEASE}")
    MESSAGE(STATUS "C Flags reldeb: ${CMAKE_C_FLAGS_RELWITHDEBINFO}")
    MESSAGE(STATUS "CXX Compiler: ${CMAKE_CXX_COMPILER} - ${CMAKE_CXX_COMPILER_ID} - ${CMAKE_CXX_COMPILER_VERSION}")
    MESSAGE(STATUS "CXX Flags: ${CMAKE_CXX_FLAGS}")
    MESSAGE(STATUS "CXX Flags debug: ${CMAKE_CXX_FLAGS_DEBUG}")
    MESSAGE(STATUS "CXX Flags release: ${CMAKE_CXX_FLAGS_RELEASE}")
    MESSAGE(STATUS "CXX Flags reldeb: ${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
    MESSAGE(STATUS "-----------------------------")
    MESSAGE(STATUS "")
ENDMACRO (QORE_CONFIG_INFO)

#
# Find Pthreads.
# Uses FindThreads with pthreads preference to look for pthreads.
# Cmake generation will break if pthreads are not found.
# For variables and targets defined by this, see docs for FindThreads.
#
macro(QORE_FIND_PTHREADS)
set(CMAKE_THREAD_PREFER_PTHREAD ON)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
if(CMAKE_USE_PTHREADS_INIT)
    message(STATUS "Found POSIX Threads: TRUE")
else(CMAKE_USE_PTHREADS_INIT)
    message(STATUS "Found POSIX Threads: FALSE")
    message(FATAL_ERROR "POSIX threads do not seem to be supported on this platform, aborting")
endif()
endmacro(QORE_FIND_PTHREADS)

# find pthread_setname
macro(QORE_FIND_PTHREAD_SETNAME_NP)
  message(STATUS "Looking for pthread_setname_np()")

  check_cxx_source_compiles("
#include <pthread.h>
int main(int argc, char* argv []) {
    pthread_setname_np(\"foo\");
    return 0;
}
" QORE_HAVE_PTHREAD_SETNAME_NP_1)

  if (NOT QORE_HAVE_PTHREAD_SETNAME_NP_1)
    check_cxx_source_compiles("
#include <pthread.h>
int main(int argc, char* argv []) {
    pthread_setname_np(pthread_self(), \"foo\");
    return 0;
}
" QORE_HAVE_PTHREAD_SETNAME_NP_2)

    if (NOT QORE_HAVE_PTHREAD_SETNAME_NP_2)
      check_cxx_source_compiles("
#include <pthread.h>
int main(int argc, char* argv []) {
    pthread_setname_np(pthread_self(), \"foo\", (void*)0);
    return 0;
}
" QORE_HAVE_PTHREAD_SETNAME_NP_3)

      if (NOT QORE_HAVE_PTHREAD_SETNAME_NP_3)
        check_cxx_source_compiles("
#include <pthread.h>
int main(int argc, char* argv []) {
    pthread_set_name_np(pthread_self(), \"foo\");
    return 0;
}
" QORE_HAVE_PTHREAD_SET_NAME_NP)

      endif()

    endif()

  endif()

endmacro(QORE_FIND_PTHREAD_SETNAME_NP)

# find pthread_getattr_np
macro(QORE_FIND_PTHREAD_GETATTR_NP)
  check_cxx_source_compiles("
#include <pthread.h>
int main(int argc, char* argv []) {
    pthread_attr_t attr;
    pthread_getattr_np(pthread_self(), &attr);
    return 0;
}
" QORE_HAVE_PTHREAD_GETATTR_NP)
endmacro()

# the end of the policy scope of this file (see CMP0116 at its beginning)
cmake_policy(POP)
