/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreValueBound.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

/*  The bodies of QoreValue's DLLEXPORT_BOUND functions (isNothing(), isNull() and getType(), qore#7006) and of the
    helper of getType(), for the sources of libqore that are compiled in a translation unit of their own (qore#7936).

    These functions are exported, and libqore's own calls of them bind to its definitions (protected visibility on
    ELF), so that the compiler can inline them where it sees their bodies.  lib/QoreValue.cpp defines them, so in the
    single compilation unit every source sees them.  A source of libqore that is compiled outside it (such as
    lib/QoreIRInterpreter.cpp) would not, and would call them out of line: each QoreValue whose type it tests would
    then need an address, and so a stack slot of its own.

    lib/QoreValue.cpp defines QORE_VALUE_BOUND_DEFINE before it includes this file: it gets the exported definitions.
    Any other source gets the same bodies for inlining only (GNU inline semantics: no out-of-line definition is
    emitted, and a call that is not inlined calls the exported definition), so the bodies cannot differ.  With a
    compiler without GNU inline semantics, and on Windows, where DLLEXPORT_BOUND is a plain export, another source gets
    nothing and calls the exported definitions.

    A source that includes this file without QORE_VALUE_BOUND_DEFINE must not be in the translation unit of
    lib/QoreValue.cpp: the file has no include guard, and the two sets of definitions are not allowed in one unit.
*/

#include <qore/Qore.h>

#if defined(QORE_VALUE_BOUND_DEFINE)
#define QORE_VALUE_BOUND_FUNCTION
#elif (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
#define QORE_VALUE_BOUND_FUNCTION extern inline __attribute__((gnu_inline))
#endif

#ifdef QORE_VALUE_BOUND_FUNCTION

//! The type of an enum value: the type of its value
/** Out of line, so that QoreValue::getType() keeps no value on its stack and needs no stack frame (and no stack
    protector check) for the other kinds of value (qore#7936).  Static, so that each source that includes this file
    sees its body: a source that inlines getType() then knows that it only reads the value whose address it gets, so
    that the value can stay in a register; with a function that it does not see, the address would escape at each
    inlined getType(), and each value whose type it tests would need a stack slot (QoreIRInterpreter::execute(): 128
    bytes).  It does not get GNU inline semantics as the functions below do: GCC ignores gnu_inline on a noinline
    function, and each source would define it.  The functions below refer to it although each source has their
    bodies, which the one-definition rule does not allow for an inline function that is defined in several units;
    here only lib/QoreValue.cpp defines them, and the other sources only inline them, each with its own copy of this
    helper, which does the same in every copy.
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD qore_type_t qore_enum_value_type(const QoreValue& v) {
    return v.getEnumMember()->getValue().getType();
}

QORE_VALUE_BOUND_FUNCTION bool QoreValue::isNothing() const {
    if (bits == VAL_NOTHING) {
        return true;
    }
    if (isPointer()) {
        return is_nothing(getPointerUnsafe());
    }
    return false;
}

QORE_VALUE_BOUND_FUNCTION bool QoreValue::isNull() const {
    if (bits == VAL_NULL) {
        return true;
    }
    if (isPointer()) {
        return is_null(getPointerUnsafe());
    }
    return false;
}

QORE_VALUE_BOUND_FUNCTION qore_type_t QoreValue::getType() const {
    // the tags of a node and an integer first, the types of most of the values that the runtime checks (#7006): no
    // other kind of value has either tag (an encoded double, a special value, a short string, an opaque value and an
    // enum have tags of their own), so the type is the one that the tests below give
    const uint64_t t = tag();
    if (t == TAG_POINTER) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getType() : NT_NOTHING;
    }
    if (t == TAG_INT48) {
        return NT_INT;
    }
    // no value, the most frequent value after those (an unassigned value, the result of a call that returns nothing),
    // and an opaque value, which holds a node as a pointer value does; after the opaque test the value is not a
    // pointer value, so it is no value or null only as VAL_NOTHING or VAL_NULL, which isNothing() and isNull() were
    // called for (qore#7936)
    if (bits == VAL_NOTHING) {
        return NT_NOTHING;
    }
    if (isOpaque()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getType() : NT_NOTHING;
    }
    if (isFloat()) {
        return NT_FLOAT;
    }
    if (isBool()) {
        return NT_BOOLEAN;
    }
    if (isChar()) {
        return NT_CHAR;
    }
    if (isEnum()) {
        // Return the base type for C++ dispatch compatibility
        return qore_enum_value_type(*this);
    }
    if (bits == VAL_NULL) {
        return NT_NULL;
    }
    if (isShortString()) {
        return NT_STRING;
    }
    return NT_NOTHING;
}

#undef QORE_VALUE_BOUND_FUNCTION

#endif
