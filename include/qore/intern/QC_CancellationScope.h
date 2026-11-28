/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_CancellationScope.h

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

#ifndef _QORE_CLASS_CANCELLATIONSCOPE_H
#define _QORE_CLASS_CANCELLATIONSCOPE_H

#include "qore/intern/QoreCancelScope.h"

DLLLOCAL extern qore_classid_t CID_CANCELLATIONSCOPE;
DLLLOCAL extern QoreClass* QC_CANCELLATIONSCOPE;
DLLLOCAL QoreClass* initCancellationScopeClass(QoreNamespace& ns);

//! The private data of a CancellationScope object: a reference to its scope
class QoreCancellationScope : public AbstractPrivateData {
public:
    //! takes the reference of \a scope
    DLLLOCAL QoreCancellationScope(qore_cancel_scope* scope) : scope(scope) {
        assert(scope);
    }

    DLLLOCAL qore_cancel_scope* get() const {
        return scope;
    }

protected:
    DLLLOCAL virtual ~QoreCancellationScope() {
        // the object's scope is released when the object goes: the request of a scope never outlives it
        scope->release();
        scope->deref();
    }

private:
    qore_cancel_scope* scope;
};

#endif
