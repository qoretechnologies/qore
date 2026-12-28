/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePreDecrementEqualsOperatorNode.h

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

#ifndef _QORE_QOREPREDECREMENTOPERATORNODE_H
#define _QORE_QOREPREDECREMENTOPERATORNODE_H

class QorePreDecrementOperatorNode : public QorePreIncrementOperatorNode {
    friend class QorePostDecrementOperatorNode;
OP_COMMON

protected:
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

public:
    //! copies the operator for a background expression as this operator, not as the one it derives from (issue #5723)
    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<QorePreDecrementOperatorNode>(xsink);
    }

    DLLLOCAL QorePreDecrementOperatorNode(const QoreProgramLocation* loc, QoreValue exp)
            : QorePreIncrementOperatorNode(loc, exp) {
    }
};

#endif
