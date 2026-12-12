# Copyright 2026 Qore Technologies, s.r.o.
#
# The entries of stack-usage-config.txt (written by CMakeLists.txt with QORE_STACK_USAGE_REPORT for
# tools/check-stack-usage.py) that describe how libqore's sources are compiled: frame sizes depend on what GCC inlines,
# so the budget files are calibrated for one way (qore#8725).
#
#   qore_stack_usage_unit_entries(<out-var>)
#       sets <out-var> to the lines
#           single-compilation-unit=<0|1>        1 for one single compilation unit (SINGLE_COMPILATION_UNIT with
#                                                SINGLE_COMPILATION_UNIT_CHUNKS 1 or unset), else 0
#           single-compilation-unit-split=<0|1>  1 for that unit split into the interpreter's call path and the rest
#                                                (SINGLE_COMPILATION_UNIT_SPLIT), else 0
#       from the variables of the caller; each ends with a newline.  The values are always 0 or 1, as the checker
#       compares them as strings with those of the budget files.

function(qore_stack_usage_unit_entries out_var)
    if (NOT DEFINED SINGLE_COMPILATION_UNIT_CHUNKS OR SINGLE_COMPILATION_UNIT_CHUNKS STREQUAL "")
        set(_chunks 1)
    else ()
        set(_chunks "${SINGLE_COMPILATION_UNIT_CHUNKS}")
    endif ()
    if (SINGLE_COMPILATION_UNIT AND _chunks EQUAL 1)
        set(_scu 1)
    else ()
        set(_scu 0)
    endif ()
    if (_scu AND SINGLE_COMPILATION_UNIT_SPLIT)
        set(_split 1)
    else ()
        set(_split 0)
    endif ()
    set(${out_var} "single-compilation-unit=${_scu}\nsingle-compilation-unit-split=${_split}\n" PARENT_SCOPE)
endfunction()
