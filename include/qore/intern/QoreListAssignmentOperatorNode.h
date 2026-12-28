/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreListAssignmentOperatorNode.h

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

#ifndef _QORE_QORELISTASSIGNMENTOPERATORNODE_H
#define _QORE_QORELISTASSIGNMENTOPERATORNODE_H

class QoreListAssignmentOperatorNode : public QoreBinaryLValueOperatorNode {
OP_COMMON
protected:
    //! how the lvalue paths are resolved, decided when the assignment first runs: KeysFirst if the path of an lvalue
    //! has key expressions that are evaluated first (qore#7391)
    QoreStorePathMode store_mode;

    template <bool Lexical>
    DLLLOCAL QoreValue evalCommon(bool& needs_deref, ExceptionSink* xsink) const;

    //! makes the stores of the assignment; \a Slow for the first run, which decides store_mode, and for an assignment
    //! with an lvalue path whose keys are evaluated first (qore#7391)
    template <bool Lexical, bool Slow>
    DLLLOCAL QoreValue evalStores(ValueEvalOptimizedRefHolder& new_value, bool& needs_deref,
            ExceptionSink* xsink) const;

    //! makes the stores of the assignment out of line, for evalStores() with \a Slow (qore#7391)
    template <bool Lexical>
    DLLLOCAL QoreValue evalStoresSlow(ValueEvalOptimizedRefHolder& new_value, bool& needs_deref,
            ExceptionSink* xsink) const;
    DLLLOCAL int parseInitIntern(QoreParseContext& parse_context);
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

public:
    DLLLOCAL QoreListAssignmentOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryLValueOperatorNode(loc, left, right) {
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<QoreListAssignmentOperatorNode>(xsink);
    }
};

#endif
