/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerLayoutPattern.h LoggerLayoutPattern class definition */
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

#ifndef _QORE_MODULE_LOGGER_LOGGERLAYOUTPATTERN_H

#define _QORE_MODULE_LOGGER_LOGGERLAYOUTPATTERN_H

#include "QoreLoggerPattern.h"
#include "QoreLoggerEvent.h"

#include <qore/QoreSandboxManager.h>

#include <atomic>

//! default layout pattern
#define DEFAULT_PATTERN "%r [%t] %p %c - %m%n"

//! default date format
#define DEFAULT_DATE_FORMAT "YYYY-MM-DD HH:mm:SS.u"

class QoreLoggerLayoutPattern : public QoreLoggerPattern {
public:
    static SimpleRefHolder<QoreStringNode>& HostName;
    static SimpleRefHolder<QoreStringNode>& LineDelimeter;

    //! releases the static strings; called when the module is deleted
    /** Their holders are never destroyed, so the strings are released here, while the types still exist (qore#8833)
    */
    DLLLOCAL static void del();

    //! Returns the cached hostname, or an empty string after module delete (qore#9070)
    DLLLOCAL static QoreStringNode* getHostName();

    //! Returns the line delimiter for the current OS, even after module delete (qore#9070)
    DLLLOCAL static QoreStringNode* getLineDelimiter();

    DLLLOCAL QoreLoggerLayoutPattern(QoreObject* self) : QoreLoggerPattern(self),
            host_info(callerMayReadExternalInfo()) {
    }

    //! Re-decides whether the hostname, the PID and the environment are formatted for the code that sets a pattern
    /** A layout whose pattern code restricted from external information sets formats none of them (qore#7586)
    */
    DLLLOCAL void patternSetByCaller() {
        host_info = callerMayReadExternalInfo();
    }

    //! Returns true if the code that creates or calls the layout may read external information; fails closed
    DLLLOCAL static bool callerMayReadExternalInfo() {
#ifdef QORE_HAVE_CALLER_AMBIENT_PREDICATES
        return qore_caller_may_read_external_info();
#else
        // a libqore that cannot evaluate the rule: fail closed
        return false;
#endif
    }

    DLLLOCAL virtual ~QoreLoggerLayoutPattern() {
    }

    //! Formats the field \a key
    /** @param appender_view the view of the code that set the layout of the appender that formats the event, only for
        the appender's builtin formatting (QoreLoggerAppenderWithLayout::serializeImpl() called by
        QoreLoggerAppender::post()), whose result the appender gets: the location fields are given as that code sees
        them (qore#9255); nullptr: Qore code formats (the public format methods, the builtin serializeImpl() method
        called by an override), and gets them as it sees them (see QoreLoggerEvent::getLocationInfo(), qore#9613)
    */
    DLLLOCAL QoreValue resolveField(QoreObject* event, QoreLoggerEvent* ev, const QoreStringNode* key,
            const QoreStringNode* option, const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) const;

    //! Format event record
    /** @param appender_view see resolveField()
    */
    DLLLOCAL virtual QoreStringNode* format(ExceptionSink* xsink, const QoreValue data, const QoreObject* event,
            QoreLoggerEvent* e, const QoreLocationReceiverView* appender_view = nullptr) const;

private:
    //! if the hostname, the PID and the values of environment variables are formatted (\c %h, \c %P, \c %E)
    /** Not if code restricted from external information created the layout or set its pattern; an appender of the
        host formats them whatever code logs through it, as the file names of the Logger file appenders do, while a
        direct call of the layout's format methods by such code gets none of them (see QoreLoggerHostInfoHelper,
        qore#7586)
    */
    std::atomic<bool> host_info;
};

//! Leaves the host's values out of the fields that a layout formats in a call of its public format methods by code
//! restricted from external information (qore#7586)
/** The formatting of an appender (QoreLoggerAppenderWithLayout) marks itself with QoreLoggerAppenderFormatHelper,
    so that the layout of an appender of the host keeps its fields when it formats for such code
*/
class QoreLoggerHostInfoHelper {
public:
    DLLLOCAL QoreLoggerHostInfoHelper();
    DLLLOCAL ~QoreLoggerHostInfoHelper();

    //! returns true if the host's values are left out in this thread
    DLLLOCAL static bool suppressed();

private:
    bool set = false;
};

//! Marks the formatting of an appender in this thread
/** For an appender that may format the host's values (see QoreLoggerAppenderWithLayout::host_info),
    QoreLoggerHostInfoHelper does not apply in it; for one that may not, the host's values are left out in it
*/
class QoreLoggerAppenderFormatHelper {
public:
    /** @param host_info if the appender may format the host's values
        @param view the view of the call-site locations of the code that set the appender's layout, for which the
        code that runs while it formats reads the locations of events (qore#9255, qore#9613; see
        QoreLoggerEvent::getLocationInfo()); nullptr: the view of the code running
    */
    DLLLOCAL QoreLoggerAppenderFormatHelper(bool host_info, const QoreLocationReceiverView* view);
    DLLLOCAL ~QoreLoggerAppenderFormatHelper();

    //! returns true if an appender that may format the host's values formats in this thread
    DLLLOCAL static bool active();

    //! returns the view of the locations for the appender that formats in this thread, if any (qore#9255)
    /** Only ever narrows the view of the code that runs (see QoreLoggerEvent::getLocationInfo(), qore#9613)
    */
    DLLLOCAL static const QoreLocationReceiverView* locationView();

private:
    bool prev;
    bool suppressing;
    const QoreLocationReceiverView* prev_view;
};

//! Sets the view of the locations for the appender that processes an event in this thread, for its scope (qore#9613)
/** An appender that an appender's formatting logs to (ex: from a message parameter's callback) processes the event
    for itself, not for the appender that formats: QoreLoggerAppender::post() sets no view, and an appender with a
    layout sets its own in its formatting
*/
class QoreLoggerAppenderLocationViewHelper {
public:
    DLLLOCAL QoreLoggerAppenderLocationViewHelper(const QoreLocationReceiverView* view);
    DLLLOCAL ~QoreLoggerAppenderLocationViewHelper();

    QoreLoggerAppenderLocationViewHelper(const QoreLoggerAppenderLocationViewHelper&) = delete;
    QoreLoggerAppenderLocationViewHelper& operator=(const QoreLoggerAppenderLocationViewHelper&) = delete;

private:
    const QoreLocationReceiverView* prev_view;
};

#endif
