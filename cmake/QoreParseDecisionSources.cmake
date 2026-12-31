# Copyright (c) 2026 Qore Technologies, s.r.o.
#
# The sources that decide parse-time choices that qcc bakes into AOT objects (qore#9142).
#
# Which variant of an overloaded function or method a call binds to, which conversion an assignment or an argument
# needs, and the type that an expression has are decided while a program is parsed, by the type matching
# (QoreTypeInfo::parseAccepts() and the QoreTypeSpec match handlers) and the overload scoring and resolution
# (QoreFunction::parseFindVariant()).  qcc compiles the result of that decision into an object, so a change to any of
# these files can change an object without changing a file that is fingerprinted by anything else, and a stale qmod
# built with the old decision would be reused.  Every file listed here must therefore be in _qcc_format_sources in
# CMakeLists.txt; qore_check_parse_decision_sources() reports the ones that are not.
#
# The type matching families are globbed, so that a new file of a family is checked without being listed; the files
# of the overload scoring and of the parse result types are listed.

# sets <out> to the parse-decision sources of the source tree <source_dir>; fails when no file of the type matching
# families is found there, as a glob that matches nothing would check nothing
function(qore_parse_decision_sources out source_dir)
    # the type matching: type information and its accepts/match logic, the type specifications and their match
    # handlers and registry, and the parse-stage type resolution
    file(GLOB _families
        ${source_dir}/include/qore/intern/QoreTypeInfo*.h
        ${source_dir}/include/qore/intern/QoreTypeSpec*.h
        ${source_dir}/include/qore/intern/QoreParseTypeInfo*.h
        ${source_dir}/lib/QoreParseTypeInfo*.cpp
        ${source_dir}/lib/QoreTypeInfo*.cpp
        ${source_dir}/lib/QoreTypeSpec*.cpp
    )
    if (NOT _families)
        message(FATAL_ERROR "no parse-decision sources found below ${source_dir}")
    endif ()
    set(_sources ${_families}
        # the overload scoring and the resolution of the variant that a call binds to
        ${source_dir}/include/qore/intern/Function.h
        ${source_dir}/lib/Function.cpp
        # the declarations that the match handlers compare: classes (qore_class_private::equal(), parseEqual() and
        # parseCheckCompatibleClass() in QoreClass.cpp), hashdecls (typed_hash_decl_private::equal(), parseEqual()
        # and HashDeclMemberInfo::equal()) and enums (qore_enum_decl_private::equal() and parseEqual())
        ${source_dir}/include/qore/intern/QoreClassIntern.h
        ${source_dir}/lib/QoreClass.cpp
        ${source_dir}/include/qore/intern/typed_hash_decl_private.h
        ${source_dir}/lib/TypedHashDecl.cpp
        ${source_dir}/include/qore/intern/qore_enum_decl_private.h
        ${source_dir}/lib/QoreEnumDecl.cpp
        # the parse result type of the arithmetic operators
        ${source_dir}/include/qore/intern/QoreArithmeticParseType.h
        # the declared type of a fold and of $1 in its expression
        ${source_dir}/lib/QoreFoldlOperatorNode.cpp
        # the declared type of a select
        ${source_dir}/lib/QoreSelectOperatorNode.cpp
        # the declared type of a slice
        ${source_dir}/lib/QoreSquareBracketsRangeOperatorNode.cpp
        # the element type or value type of the result of a map
        ${source_dir}/lib/QoreMapOperatorNode.cpp
        ${source_dir}/lib/QoreMapSelectOperatorNode.cpp
        ${source_dir}/lib/QoreHashMapOperatorNode.cpp
        ${source_dir}/lib/QoreHashMapSelectOperatorNode.cpp
        # the int, float or bool form of an operator that parse initialization stores or exchanges the node for
        ${source_dir}/lib/QoreDivisionOperatorNode.cpp
        ${source_dir}/lib/QoreLogicalEqualsOperatorNode.cpp
        ${source_dir}/lib/QoreLogicalLessThanOperatorNode.cpp
        ${source_dir}/lib/QoreLogicalLessThanOrEqualsOperatorNode.cpp
        ${source_dir}/lib/QoreLogicalGreaterThanOperatorNode.cpp
        ${source_dir}/lib/QoreLogicalGreaterThanOrEqualsOperatorNode.cpp
        ${source_dir}/lib/QorePlusEqualsOperatorNode.cpp
        ${source_dir}/lib/QoreMinusEqualsOperatorNode.cpp
        ${source_dir}/lib/QorePreIncrementOperatorNode.cpp
        ${source_dir}/lib/QorePreDecrementOperatorNode.cpp
        ${source_dir}/lib/QorePostIncrementOperatorNode.cpp
        ${source_dir}/lib/QorePostDecrementOperatorNode.cpp
        # the functions that name the stored form for the lowering
        ${source_dir}/include/qore/intern/QoreDivisionOperatorNode.h
        ${source_dir}/include/qore/intern/QoreLogicalEqualsOperatorNode.h
        ${source_dir}/include/qore/intern/QoreLogicalLessThanOperatorNode.h
        ${source_dir}/include/qore/intern/QoreLogicalLessThanOrEqualsOperatorNode.h
        ${source_dir}/include/qore/intern/QoreLogicalGreaterThanOperatorNode.h
        ${source_dir}/include/qore/intern/QoreLogicalGreaterThanOrEqualsOperatorNode.h
    )
    list(SORT _sources)
    set(${out} ${_sources} PARENT_SCOPE)
endfunction()

# sets <out> to the parse-decision sources of <source_dir> that are not in the remaining arguments (the fingerprinted
# sources); fails when there are none to check
function(qore_check_parse_decision_sources out source_dir)
    qore_parse_decision_sources(_sources "${source_dir}")
    # list(FIND) and not if(IN_LIST): IN_LIST needs policy CMP0057, which a script run with cmake -P or a project
    # without a minimum version of 3.3 does not set, and the check must not depend on the policies of its caller
    set(_fingerprinted ${ARGN})
    set(_missing)
    foreach(_source IN LISTS _sources)
        if (NOT EXISTS "${_source}")
            message(FATAL_ERROR "parse-decision source ${_source} does not exist")
        endif ()
        list(FIND _fingerprinted "${_source}" _index)
        if (_index EQUAL -1)
            list(APPEND _missing ${_source})
        endif ()
    endforeach()
    set(${out} ${_missing} PARENT_SCOPE)
endfunction()
