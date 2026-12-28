/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMinusOperatorNode.h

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

#ifndef _QORE_QOREMINUSOPERATORNODE_H

#define _QORE_QOREMINUSOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
class QoreMinusOperatorNode : public QoreBinaryOperatorNode<> {
public:
    DLLLOCAL QoreMinusOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryOperatorNode<>(loc, left, right), returnTypeInfo(nullptr) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override {
        del = false;
        return &minus_str;
    }

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override {
        qore_string_private::get(str)->concatAsciiName(minus_str);
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const override {
        return minus_str.getBuffer();
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return returnTypeInfo;
    }

    DLLLOCAL bool hasTimeoutVariant() const {
        return check_timeout_date_variant || check_date_timeout_variant;
    }

    //! returns True if the parser found a timeout on the left and a date on the right (issue #3157)
    DLLLOCAL bool hasTimeoutDateVariant() const {
        return check_timeout_date_variant;
    }

    //! returns True if the parser found a date on the left and a timeout on the right (issue #3157)
    DLLLOCAL bool hasDateTimeoutVariant() const {
        return check_date_timeout_variant;
    }

    //! sets the timeout flags of an operator that an AOT image rebuilds without parsing it (qore#9000)
    DLLLOCAL void setTimeoutVariants(bool timeout_date, bool date_timeout) {
        check_timeout_date_variant = timeout_date;
        check_date_timeout_variant = date_timeout;
    }

    //! Returns true if both operands can have no value, and the type of one of them does not show it
    DLLLOCAL virtual bool mayGiveNothing() const override {
        return may_give_nothing;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        QoreMinusOperatorNode* rv = copyBackgroundExplicit<QoreMinusOperatorNode>(xsink);
        if (rv) {
            rv->returnTypeInfo = returnTypeInfo;
            rv->may_give_nothing = may_give_nothing;
            rv->check_timeout_date_variant = check_timeout_date_variant;
            rv->check_date_timeout_variant = check_date_timeout_variant;
        }
        return rv;
    }

protected:
    const QoreTypeInfo* returnTypeInfo;
    bool check_timeout_date_variant = false;
    bool check_date_timeout_variant = false;
    //! see mayGiveNothing()
    bool may_give_nothing = false;

    DLLLOCAL static QoreString& minus_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;
};

#endif
