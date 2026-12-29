/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreQuestionMarkOperatorNode.h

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

#ifndef _QORE_QOREQUESTIONMARKOPERATORNODE_H
#define _QORE_QOREQUESTIONMARKOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
class RuntimeConfig;

class QoreQuestionMarkOperatorNode : public QoreNOperatorNodeBase<3> {
public:
    //! returns true if the condition is converted to a bool with the strict-boolean policy (see evalCommon())
    DLLLOCAL virtual bool strictBoolean() const {
        return false;
    }

protected:
    template <bool StrictBoolean>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalCommon(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    static QoreString& question_mark_str;

    const QoreTypeInfo* typeInfo = nullptr;
    //! see mayGiveNothing()
    bool may_give_nothing = false;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

public:
    DLLLOCAL static QoreQuestionMarkOperatorNode* create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
            QoreValue e0, QoreValue e1, QoreValue e2);
    DLLLOCAL QoreQuestionMarkOperatorNode(const QoreProgramLocation* loc, QoreValue e0, QoreValue e1, QoreValue e2)
            : QoreNOperatorNodeBase<3>(loc, e0, e1, e2) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override {
        del = false;
        return &question_mark_str;
    }

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override {
        qore_string_private::get(str)->concatAsciiName(question_mark_str);
        return 0;
    }

    //! Returns the expression of the given branch: 0 for the condition, 1 if it is true, 2 if it is false
    DLLLOCAL QoreValue getExpression(unsigned i) const {
        assert(i < 3);
        return e[i];
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const override {
        return question_mark_str.getBuffer();
    }

    //! Returns true if the operand of a branch can have no value although its type does not show it
    DLLLOCAL virtual bool mayGiveNothing() const override {
        return may_give_nothing;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        ValueHolder n_e0(copy_value_and_resolve_lvar_refs(e[0], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e1(copy_value_and_resolve_lvar_refs(e[1], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e2(copy_value_and_resolve_lvar_refs(e[2], xsink), xsink);
        if (*xsink)
            return nullptr;
        QoreQuestionMarkOperatorNode* rv = create(getSemanticPolicy(), get_runtime_location(), n_e0.release(),
            n_e1.release(), n_e2.release());
        rv->may_give_nothing = may_give_nothing;
        return rv;
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const override {
        return true;
    }
};

#endif
