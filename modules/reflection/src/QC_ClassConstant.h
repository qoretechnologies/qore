/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QC_ClassConstant.h ClassConstant class definition */
/*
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

#ifndef _QORE_INTERN_QC_CLASSCONSTANT_H

#define _QORE_INTERN_QC_CLASSCONSTANT_H

#include "QC_AbstractConstant.h"

class QoreReflectionClassConstant : public QoreReflectionConstant {
public:
    const QoreClass* cls;
    //! the count of \a cls (the class only, not the values of its constants), which references its parent classes
    ReflectionClassRef cls_ref;

    DLLLOCAL QoreReflectionClassConstant(QoreProgram* pgm, const QoreExternalConstant* ce, const QoreClass* cls) :
        QoreReflectionConstant(pgm, ce), cls(cls), cls_ref(cls) {
    }

    DLLLOCAL virtual const QoreClass* getClass() const {
        return cls;
    }
};

DLLEXPORT extern qore_classid_t CID_CLASSCONSTANT;
DLLLOCAL extern QoreClass* QC_CLASSCONSTANT;

DLLLOCAL void preinitClassConstantClass();
DLLLOCAL QoreClass* initClassConstantClass(QoreNamespace& ns);

#endif
