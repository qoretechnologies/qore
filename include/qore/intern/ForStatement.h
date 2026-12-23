/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ForStatement.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_FORSTATEMENT_H

#define _QORE_FORSTATEMENT_H

#include "qore/intern/AbstractStatement.h"

class StatementBlock;
class LVList;
class RuntimeConfig;

class ForStatement : public AbstractStatement {
public:
    DLLLOCAL static ForStatement* create(LexicalSemanticPolicy policy, int start_line, int end_line,
            QoreValue a, QoreValue c, QoreValue i, StatementBlock* cd);
    DLLLOCAL ForStatement(int start_line, int end_line, QoreValue a, QoreValue c, QoreValue i, StatementBlock* cd);
    DLLLOCAL virtual ~ForStatement();
    DLLLOCAL virtual void parseCommit(QoreProgram* pgm);

    DLLLOCAL QoreValue getAssignment() const {
        return assignment;
    }

    DLLLOCAL QoreValue getCond() const {
        return cond;
    }

    DLLLOCAL QoreValue getIterator() const {
        return iterator;
    }

    //! @see AbstractStatement::mayHaveNestedScopeLocals()
    /** The variables that the statement declares are locals of a nested scope, as those of a foreach statement; only
        those that can hold an object count, as the release of any other (the index of a loop) has no effect to order
        (qore#9860).
    */
    DLLLOCAL virtual bool mayHaveNestedScopeLocals(unsigned depth) const {
        return (lvars && lvars->mayHoldObject()) || (code && code->mayHaveNestedScopeLocals(depth));
    }

    DLLLOCAL StatementBlock* getCode() const {
        return code;
    }

    DLLLOCAL const LVList* getLVList() const {
        return lvars;
    }

protected:
    template <bool StrictBoolean>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int execCommon(QoreValue& return_value, ExceptionSink* xsink);
    template <bool StrictBoolean>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int execCommon(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);

private:
    QoreValue assignment{};
    QoreValue cond{};
    QoreValue iterator{};
    StatementBlock* code;
    LVList* lvars = nullptr;

    DLLLOCAL virtual int execImpl(QoreValue& return_value, ExceptionSink *xsink);
    DLLLOCAL virtual int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL virtual int parseInitImpl(QoreParseContext& parse_context);
};

#endif
