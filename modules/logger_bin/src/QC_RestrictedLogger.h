/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QC_RestrictedLogger.h RestrictedLogger class definition */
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
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO LEVEL SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_MODULE_LOGGER_QC_RESTRICTEDLOGGER_H
#define _QORE_MODULE_LOGGER_QC_RESTRICTEDLOGGER_H

#include "QC_LoggerInterface.h"
#include "QC_LoggerLevel.h"
#include "QC_LoggerEvent.h"
#include "QoreLogger.h"

//! The private data of a RestrictedLogger: the logger that it logs through
/** The wrapped logger is held by the \c logger internal member of the RestrictedLogger object, where the garbage
    collector follows the reference, and \c obj points to it; a method can still run in another thread when the object
    is deleted, so the private data holds the reference itself from then on (see destructor()).  \c l is the private
    data of the wrapped logger if it is a @ref Qore::Logger::Logger "Logger" (also of a subclass).  An object of the
    class Logger itself is logged to directly (\c direct); the methods of any other wrapped object are called by name,
    so that a logger of a subclass of Logger that overrides a logging method, a masking LoggerWrapper and a logger of
    the user's class see the calls that they would see from the code that holds them.
*/
class QoreRestrictedLogger : public AbstractPrivateData, public AbstractDestructorPrivateData {
public:
    //! the members are set by the constructor of the class, after this object holds nothing that it must release
    DLLLOCAL QoreRestrictedLogger(QoreObject* obj) : obj(obj) {
    }

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            if (l) {
                l->deref(xsink);
            }
            if (owns_obj) {
                obj->deref(xsink);
            }
            delete this;
        }
    }

    //! Takes over the reference to the wrapped logger from the object, whose members are released next
    DLLLOCAL void destructor() {
        assert(!owns_obj);
        obj->ref();
        owns_obj = true;
    }

    //! Does the same for an object that is deleted without its destructor
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor();
    }

    //! the wrapped logger object, which the RestrictedLogger object holds
    QoreObject* obj;
    //! the private data of the wrapped logger if it is a Logger (a reference), otherwise null
    QoreLogger* l = nullptr;
    //! True if the wrapped object is of the class Logger itself and is logged to directly through \c l
    bool direct = false;

protected:
    //! true once the object is deleted: the private data holds a reference to \c obj
    bool owns_obj = false;

    DLLLOCAL virtual ~QoreRestrictedLogger() {
    }
};

//! the private data visitor of the RestrictedLogger class: what a registration walk checks besides the wrapped logger
DLLLOCAL QoreListNode* qore_restricted_logger_check_values(AbstractPrivateData* pd);

DLLEXPORT extern qore_classid_t CID_RESTRICTEDLOGGER;
DLLLOCAL extern QoreClass* QC_RESTRICTEDLOGGER;

DLLLOCAL QoreClass* initRestrictedLoggerClass(QoreNamespace& ns);

#endif
