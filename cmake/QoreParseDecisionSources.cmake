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
# of the overload scoring and of the parse result types are listed.  The parse initialization of expressions and
# statements is found by the content of the files, so that a new or a changed file is checked without being listed.

# sets <out> to the parse-decision sources of the source tree <source_dir>; fails when no file of the type matching
# families is found there, as a glob that matches nothing would check nothing.  The remaining arguments are files that
# the search by content leaves out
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
        # the type and the value of a constant, which replace its name (ConstantEntry::parseInit())
        ${source_dir}/lib/ConstantList.cpp
        # the type of a variable by its kind, and the declared type of a global variable
        ${source_dir}/include/qore/intern/VarRefNode.h
        ${source_dir}/include/qore/intern/Variable.h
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
    # the files that define the parse initialization of an expression or a statement, which decides the type of the
    # expression and the node that replaces it, that note, keep or ask for a type that is inferred or comes from the
    # target of a reference (ParseNarrowedTypeScope, LocalVar::parseSetNarrowedType()), or the headers of nodes that
    # return a fixed type: compiled code follows these decisions
    # a definition in a source file starts in the first column; one in a header has its body there
    set(_init "(^|;)[A-Za-z][^;]*::parseInit((Impl|OperatorImpl|Intern[A-Za-z]*|[A-Za-z]+Initialization)\\(")
    set(_init "${_init}|\\(Qore(Value|ParseContext)&)")
    set(_init "${_init}|parseInit((Impl|OperatorImpl|Intern[A-Za-z]*)\\(|\\(QoreValue&)[^;]*{")
    set(_narrowed "ParseNarrowedTypeScope::|arkNarrowedType\\(|parse(Set|Merge|Reset)NarrowedType\\(")
    set(_narrowed "${_narrowed}|value(HasNarrowed|HasInferred)Type\\(")
    set(_type "any|auto|bigInt|binary|bool|callReference|char|code|date|float|hash|iterator|list|listOrNothing")
    set(_type "(${_type}|nothing|number|object|runTimeClosure|string)")
    file(GLOB _candidates ${source_dir}/include/qore/intern/*.h ${source_dir}/lib/*.cpp)
    # ql_debug.cpp has parse initializations of its tests only
    list(REMOVE_ITEM _candidates ${source_dir}/lib/ql_debug.cpp ${ARGN})
    foreach(_candidate IN LISTS _candidates)
        # most files have none of the names; only the others are split into lines, which takes much longer
        file(READ "${_candidate}" _text)
        string(FIND "${_text}" "parseInit" _init_pos)
        string(FIND "${_text}" "NarrowedType" _narrowed_pos)
        string(FIND "${_text}" "InferredType(" _inferred_pos)
        if (_candidate MATCHES "Node\\.h$" AND "${_text}" MATCHES "return [^\n]*${_type}TypeInfo;")
            list(APPEND _sources ${_candidate})
        elseif (NOT "${_init_pos}${_narrowed_pos}${_inferred_pos}" STREQUAL "-1-1-1")
            file(STRINGS "${_candidate}" _lines REGEX "parseInit|NarrowedType|InferredType")
            if ("${_lines}" MATCHES "${_init}|${_narrowed}")
                list(APPEND _sources ${_candidate})
            endif ()
        endif ()
    endforeach()
    list(REMOVE_DUPLICATES _sources)
    list(SORT _sources)
    set(${out} ${_sources} PARENT_SCOPE)
endfunction()

# sets <out> to the files that are in both lists, whose names are given: a file is either fingerprinted or excluded
function(qore_find_common_sources out list1 list2)
    set(_common)
    foreach(_source IN LISTS ${list1})
        list(FIND ${list2} "${_source}" _index)
        if (NOT _index EQUAL -1)
            list(APPEND _common ${_source})
        endif ()
    endforeach()
    set(${out} ${_common} PARENT_SCOPE)
endfunction()

# sets <out> to the parse-decision sources of <source_dir> that are not in the remaining arguments (the fingerprinted
# sources); fails when there are none to check.  The files in the variable QORE_PARSE_DECISION_EXCLUDED_SOURCES of the
# caller are left out of the search by content
function(qore_check_parse_decision_sources out source_dir)
    qore_parse_decision_sources(_sources "${source_dir}" ${QORE_PARSE_DECISION_EXCLUDED_SOURCES})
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
