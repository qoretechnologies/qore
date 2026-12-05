/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreUnshiftOperatorNode.h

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

#ifndef _QORE_QOREUNSHIFTOPERATORNODE_H

#define _QORE_QOREUNSHIFTOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
class QoreMutationOperandHolder;

class QoreUnshiftOperatorNode : public QoreBinaryLValueOperatorNode {
public:
    DLLLOCAL QoreUnshiftOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryLValueOperatorNode(loc, left, right) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        del = false;
        return &unshift_str;
    }

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
        qore_string_private::get(str)->concatAsciiName(unshift_str);
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return unshift_str.getBuffer();
    }

    DLLLOCAL virtual bool hasEffect() const {
        return true;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        return copyBackgroundExplicit<QoreUnshiftOperatorNode>(xsink);
    }

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const;

    //! inserts the operand \a res at the start of the list of the lvalue that \a val holds; \a converted is the value
    //! that the last round of a retry converted, which the operation does not use (qore#7391)
    /** @return 0 if the operation was made (\a rv holds the value of the expression then), -1 if not
    */
    template <bool Lexical>
    DLLLOCAL int unshiftOn(LValueHelper& val, QoreValue converted, QoreMutationOperandHolder& res, QoreValue& rv,
            ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;

    const QoreTypeInfo* returnTypeInfo = nullptr;

    //! how the lvalue path is resolved, decided when the operation first runs (unshift and push, qore#7391)
    QoreStorePathMode store_mode;

    DLLLOCAL static QoreString& unshift_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return returnTypeInfo;
    }
};

class LexicalQoreUnshiftOperatorNode : public QoreUnshiftOperatorNode {
public:
    using QoreUnshiftOperatorNode::QoreUnshiftOperatorNode;

    QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        auto* copy = copyBackgroundExplicit<LexicalQoreUnshiftOperatorNode>(xsink);
        if (copy) {
            copy->returnTypeInfo = returnTypeInfo;
        }
        return copy;
    }

protected:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalLexical(needs_deref, xsink);
    }
};

#endif
