# Copyright (c) 2026 Qore Technologies, s.r.o.
#
# qore_stamped_command_target(<target> [ALL] STAMP <stamp> BYPRODUCTS <file>... COMMAND <command> [<argument>...]
#                             [DEPENDS <file>...] [COMMENT <comment>])
#
# Makes <target>, which runs a command that writes its files (BYPRODUCTS) only when their content changes, so that what
# depends on them is not built again for nothing, when one of DEPENDS changes.  The output of the command is STAMP, which
# it touches whenever it runs, after the command (qore#7902):
# - the Makefile generators would otherwise run the command again in every build after a change of an input that leaves
#   the files as they were (they would stay older than the input), as they know no restat;
# - run_tests.sh tells from the stamp whether the build has a change of a script that the command runs: it compares a
#   script of a command that touches a file with that file (see read_cmake_inputs() there).
# The files are the byproducts of the command, which a target that reads them reaches through <target>
# (add_dependencies()).  The Makefile generators have no rule for a byproduct, so a removed file would not be written
# again while the stamp is newer than the inputs: with them, <target>-byproducts runs in every build before the command
# and removes the stamp when a file is missing (QoreRemoveStaleStamp.cmake), which makes the command run.

set(_QORE_STAMPED_COMMAND_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(qore_stamped_command_target _target)
    cmake_parse_arguments(_QSC "ALL" "STAMP;COMMENT" "BYPRODUCTS;COMMAND;DEPENDS" ${ARGN})
    foreach(_qsc_arg STAMP BYPRODUCTS COMMAND)
        if (NOT _QSC_${_qsc_arg})
            message(FATAL_ERROR "qore_stamped_command_target(${_target}) requires ${_qsc_arg}")
        endif()
    endforeach()
    if (_QSC_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "qore_stamped_command_target(${_target}): unknown arguments: ${_QSC_UNPARSED_ARGUMENTS}")
    endif()
    set(_qsc_comment)
    if (_QSC_COMMENT)
        set(_qsc_comment COMMENT "${_QSC_COMMENT}")
    endif()
    add_custom_command(OUTPUT "${_QSC_STAMP}"
        COMMAND ${_QSC_COMMAND}
        COMMAND "${CMAKE_COMMAND}" -E touch "${_QSC_STAMP}"
        BYPRODUCTS ${_QSC_BYPRODUCTS}
        DEPENDS ${_QSC_DEPENDS}
        ${_qsc_comment}
        VERBATIM)
    set(_qsc_all)
    if (_QSC_ALL)
        set(_qsc_all ALL)
    endif()
    add_custom_target(${_target} ${_qsc_all} DEPENDS "${_QSC_STAMP}")
    if (NOT CMAKE_GENERATOR MATCHES "Ninja")
        string(REPLACE ";" "|" _qsc_files "${_QSC_BYPRODUCTS}")
        # it runs in every build, and touches a stamp after the script, from which run_tests.sh tells whether the build
        # has a change of the script
        add_custom_target(${_target}-byproducts
            COMMAND "${CMAKE_COMMAND}" "-DSTAMP=${_QSC_STAMP}" "-DFILES=${_qsc_files}"
                -P "${_QORE_STAMPED_COMMAND_DIR}/QoreRemoveStaleStamp.cmake"
            COMMAND "${CMAKE_COMMAND}" -E touch "${_QSC_STAMP}.check"
            BYPRODUCTS "${_QSC_STAMP}.check"
            VERBATIM)
        add_dependencies(${_target} ${_target}-byproducts)
    endif()
endfunction()
