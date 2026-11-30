# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Rewrites the optional module stamp of an AOT module (.qmod) when a module of one of its failed %try-module
# directives has been installed since the module was compiled (qore#6145).
#
# qcc writes the paths where those modules could be installed, and are not, to <qmod>.d.optional; the .qmod depends
# on the stamp, and this script runs before it in every build: the stamp is rewritten only when one of the paths
# exists now, so that the module is rebuilt then, and is left unchanged otherwise, also by a file added beside the
# paths.  After the rebuild the paths of the module that became available are no longer listed, and the stamp is
# left as it is.
#
# The stamp names the present paths with the generation of the candidate list: a number that this script counts up
# each time it finds another content in the list than in the build before (<stamp>.list holds the SHA-256 digest of
# the content it saw last and the generation).  A module that is installed again after the module was compiled
# without it is so seen too, as the compile without it has listed its paths again (qore#8161): the compile with the
# module listed them no more, and this script saw that list in the build of the compile without it, before that
# compile.  Neither the content of the module (a module installed again unchanged) nor the time of the list (which a
# compile can give it in the second, or at the time, of an earlier list) tells that.  A list that a compile rewrites
# with the same content is the same generation, which rebuilds nothing; the stamp is rewritten only while a path is
# present, when the generation or the present paths change, and <stamp>.list only after a compile that changed the
# list.  A damaged <stamp>.list (or one that is lost) is replaced, with a generation after the stamp's.
#
# -DCANDIDATES=<qmod>.d.optional  -DSTAMP=<qmod>.optional.stamp

if (NOT DEFINED CANDIDATES OR NOT DEFINED STAMP)
    message(FATAL_ERROR "QoreOptionalModuleStamp.cmake: CANDIDATES and STAMP are required")
endif()

set(_present "")
if (EXISTS "${CANDIDATES}")
    file(SHA256 "${CANDIDATES}" _listed)
    file(STRINGS "${CANDIDATES}" _candidates)
    foreach (_path IN LISTS _candidates)
        if (_path AND EXISTS "${_path}" AND NOT IS_DIRECTORY "${_path}")
            string(APPEND _present "${_path}\n")
        endif()
    endforeach()
else()
    # no list yet (the module was never compiled)
    set(_listed "none")
endif()

if (NOT EXISTS "${STAMP}")
    file(WRITE "${STAMP}" "")
endif()

# the generation of the list: the last one if this script saw the same list then, else the next
set(_state "${STAMP}.list")
set(_generation "")
if (EXISTS "${_state}")
    file(STRINGS "${_state}" _state_lines LIMIT_COUNT 2)
    list(LENGTH _state_lines _state_count)
    if (_state_count EQUAL 2)
        list(GET _state_lines 0 _state_listed)
        list(GET _state_lines 1 _state_generation)
        string(LENGTH "${_state_generation}" _state_generation_length)
        # at most 18 digits, which math() can count up
        if (_state_generation MATCHES "^[0-9]+$" AND _state_generation_length LESS_EQUAL 18)
            if (_state_listed STREQUAL _listed)
                set(_generation "${_state_generation}")
            else()
                math(EXPR _generation "${_state_generation} + 1")
            endif()
        endif()
    endif()
endif()
if (_generation STREQUAL "")
    # no state, or a damaged one: one after the generation of the stamp, so that a present path is seen as new (the
    # stamp of an earlier version of this script starts with the time of the list, a number too)
    set(_generation 1)
    file(STRINGS "${STAMP}" _stamp_lines LIMIT_COUNT 1)
    string(LENGTH "${_stamp_lines}" _stamp_generation_length)
    if (_stamp_lines MATCHES "^[0-9]+$" AND _stamp_generation_length LESS_EQUAL 18)
        math(EXPR _generation "${_stamp_lines} + 1")
    endif()
endif()
set(_state_content "${_listed}\n${_generation}\n")
set(_old_state "")
if (EXISTS "${_state}")
    file(READ "${_state}" _old_state)
endif()
if (NOT _old_state STREQUAL _state_content)
    file(WRITE "${_state}" "${_state_content}")
endif()

if (_present)
    set(_content "${_generation}\n${_present}")
    file(READ "${STAMP}" _old)
    if (NOT _old STREQUAL _content)
        file(WRITE "${STAMP}" "${_content}")
    endif()
endif()
