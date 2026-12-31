/* -*- indent-tabs-mode: nil -*- */
/*
    QoreParseAnalysis.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QOREPARSEANALYSIS_H
#define _QORE_INTERN_QOREPARSEANALYSIS_H

#include <cstdint>

class QoreTypeInfo;

struct QoreParseAnalysis {
    enum Flags : uint32_t {
        None = 0,
        DefinitelyAssigned = 1 << 0,
        NeverNothing = 1 << 1,
        KnownTypeInfo = 1 << 2,
        NeverThrows = 1 << 3,
        //! the type of the expression depends on the type of the last value assigned to a variable of an auto type, or
        //! on the target type of a reference through which a value is read
        /** The parser takes that type for the checks of the code that follows, but the variable, or the lvalue that the
            reference names, can hold a value of another type when the expression is evaluated.  See
            ParseNode::hasNarrowedType()

            A new origin of the flag needs a look at qore_ir_loop_body_expr_is_inert() (QoreIRLowering.cpp), which
            relies on the known ones: it does not test the flag itself
        */
        NarrowedType = 1 << 4,
        //! the narrowed type is not only the target type of a reference: it depends on the type of the last value
        //! assigned to a variable of an auto type or on the return type of a typed code reference
        /** Set only with NarrowedType, for every origin but a reference.  A reference is declared with its target type,
            and the operators that have an int, a float or a bool form take the form of that type and convert the value
            to it; an inferred type chooses no form.  See ParseNode::valueHasInferredType()
        */
        InferredType = 1 << 5,
    };

    uint32_t flags = None;
    const QoreTypeInfo* known_type = nullptr;

    void clear() {
        flags = None;
        known_type = nullptr;
    }

    void setFlag(Flags f) {
        flags |= f;
    }

    void clearFlag(Flags f) {
        flags &= ~static_cast<uint32_t>(f);
    }

    bool hasFlag(Flags f) const {
        return (flags & f) != 0;
    }

    bool neverThrows() const {
        return hasFlag(NeverThrows);
    }
};

#endif
