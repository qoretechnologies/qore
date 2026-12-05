/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLogicalAbsoluteNotEqualsOperatorNode.h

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

#ifndef _QORE_QORELOGICALABSOLUTENOTEQUALSOPERATORNODE_H

#define _QORE_QORELOGICALABSOLUTENOTEQUALSOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
class QoreLogicalAbsoluteNotEqualsOperatorNode : public QoreLogicalAbsoluteEqualsOperatorNode {
public:
    DLLLOCAL QoreLogicalAbsoluteNotEqualsOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreLogicalAbsoluteEqualsOperatorNode(loc, left, right) {
    }

    // if del is true, then the returned QoreString * should be deleted, if false, then it must not be
    DLLLOCAL virtual QoreString* getAsString(bool &del, int foff, ExceptionSink *xsink) const {
        del = false;
        return &logical_absolute_not_equals_str;
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
        qore_string_private::get(str)->concatAsciiName(logical_absolute_not_equals_str);
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char *getTypeName() const {
        return logical_absolute_not_equals_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        return copyBackgroundExplicit<QoreLogicalAbsoluteNotEqualsOperatorNode>(xsink);
    }

protected:
    DLLLOCAL static QoreString& logical_absolute_not_equals_str;

    DLLLOCAL virtual bool invertResult() const {
        return true;
    }

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink *xsink) const {
        QoreValue rv = QoreLogicalAbsoluteEqualsOperatorNode::evalImpl(needs_deref, xsink);
        if (*xsink)
            return QoreValue();
        return !rv.getAsBool();
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        int err = QoreLogicalAbsoluteEqualsOperatorNode::parseInitImpl(val, parse_context);
        // make sure to reverse sense of comparison if this expression was resolved to a constant boolean value
        if (val.isBool()) {
            val = !val.getAsBool();
        }
        return err;
    }
};

#endif
