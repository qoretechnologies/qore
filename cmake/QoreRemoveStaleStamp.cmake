# Copyright (c) 2026 Qore Technologies, s.r.o.
#
# usage: cmake -DSTAMP=<stamp> -DFILES=<file>|<file>... -P QoreRemoveStaleStamp.cmake
#
# Removes the stamp of a command of qore_stamped_command_target() (QoreStampedCommand.cmake) when one of its byproducts
# does not exist, so that the Makefile generators, which have no rule for a byproduct, run the command again.

if (NOT DEFINED STAMP OR "${STAMP}" STREQUAL "" OR NOT DEFINED FILES OR "${FILES}" STREQUAL "")
    message(FATAL_ERROR "QoreRemoveStaleStamp.cmake requires -DSTAMP=... -DFILES=...")
endif()
string(REPLACE "|" ";" _files "${FILES}")
foreach(_file IN LISTS _files)
    if (NOT EXISTS "${_file}")
        file(REMOVE "${STAMP}")
        break()
    endif()
endforeach()
