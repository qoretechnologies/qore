/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAbstractLoggerInterface.h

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

#ifndef _QORE_QOREABSTRACTLOGGERINTERFACE_H

#define _QORE_QOREABSTRACTLOGGERINTERFACE_H

class QoreStringNode;
class ExceptionSink;

#include <qore/AbstractPrivateData.h>

//! Minimal abstract logger interface for use in libqore
/** This provides a logging interface that can be used by C++ classes in libqore
    without depending on the Logger module.

    @since %Qore 3.0
*/
class QoreAbstractLoggerInterface : public AbstractPrivateData {
public:
    //! Logs a message with format arguments
    /** @param level the log level
        @param msg the format string
        @param args the format arguments (may be nullptr)
        @param xsink for Qore-language exception handling
    */
    virtual void logArgs(int level, const QoreStringNode* msg, const QoreListNode* args,
        ExceptionSink* xsink) = 0;

    //! Returns true if logging is enabled for the given level
    /** @param level the log level to check
        @return true if logging is enabled for the given level
    */
    virtual bool isEnabledFor(int level) const = 0;

    //! Returns itself after referencing
    DLLLOCAL QoreAbstractLoggerInterface* refSelf() const {
        ref();
        return const_cast<QoreAbstractLoggerInterface*>(this);
    }
};

// Standard logger levels matching Qore::Logger::LoggerLevel
constexpr int QORE_LOG_LEVEL_TRACE  =  5000;
constexpr int QORE_LOG_LEVEL_DEBUG  = 10000;
constexpr int QORE_LOG_LEVEL_DETAIL = 15000;
constexpr int QORE_LOG_LEVEL_INFO   = 20000;
constexpr int QORE_LOG_LEVEL_WARN   = 30000;
constexpr int QORE_LOG_LEVEL_ERROR  = 40000;
constexpr int QORE_LOG_LEVEL_FATAL  = 50000;

#endif // _QORE_QOREABSTRACTLOGGERINTERFACE_H
