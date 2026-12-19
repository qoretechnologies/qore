/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerInterface.h LoggerInterface class definition */
/*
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

#ifndef _QORE_MODULE_LOGGER_LOGGERINTERFACE_H

#define _QORE_MODULE_LOGGER_LOGGERINTERFACE_H

#include "qore_logger.h"

class QoreLoggerInterface : public AbstractPrivateData {
public:
    DLLLOCAL QoreLoggerInterface(QoreObject* self) : logArgs(qore_logger_find_method(*self->getClass(), "logArgs")) {
    }

    //! Returns itself after referencing
    DLLLOCAL QoreLoggerInterface* refSelf() const {
        ref();
        return const_cast<QoreLoggerInterface*>(this);
    }

    //! Calls the logArgs() method of the object's class with the given arguments
    /** Raises a Qore exception if no logArgs() method was found for the object's class (it cannot happen for a class
        that inherits LoggerInterface, as that declares it, but a null method is never dereferenced; qore#9310)
    */
    DLLLOCAL QoreValue evalLogArgs(QoreObject* self, const QoreListNode* args, ExceptionSink* xsink) const {
        return qore_logger_eval_method(self, logArgs, "logArgs", args, xsink);
    }

    const QoreMethod* logArgs;
};

#endif
