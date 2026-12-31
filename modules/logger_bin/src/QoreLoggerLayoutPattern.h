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

    //! Creates the private data of a copy: the values of the host are formatted only if the original formats them and
    //! the code that makes the copy may have them
    DLLLOCAL QoreLoggerLayoutPattern(QoreObject* self, const QoreLoggerLayoutPattern& old)
            : QoreLoggerPattern(self, old), host_info(old.host_info && callerMayReadExternalInfo()) {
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
        QoreLoggerAppender::post(), with a pattern layout or one of a subclass that does not override format()), whose
        result the appender gets: the location fields are given as that code sees them (qore#9255); nullptr: Qore code
        formats (the public format methods, the builtin serializeImpl() method called by an override), and gets them
        as it sees them (see QoreLoggerEvent::getLocationInfo(), qore#9613)
    */
    DLLLOCAL QoreValue resolveField(QoreObject* event, QoreLoggerEvent* ev, const QoreStringNode* key,
            const QoreStringNode* option, const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) const;

    //! Format event record
    /** @param appender_view see resolveField()
    */
    DLLLOCAL virtual QoreStringNode* format(ExceptionSink* xsink, const QoreValue data, const QoreObject* event,
            QoreLoggerEvent* e, const QoreLocationReceiverView* appender_view) const;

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
/** Outside an appender's formatting, the calling code decides.  In the formatting of an appender that may format the
    host's values, the code entered since the formatting began decides (QoreCallerCodeMark, qore#9613): the host's
    layouts, also those defined in a user module, get them whatever code logged, while sandboxed code restricted from
    external information that runs in the formatting (a layout, a message parameter's callback, also through module
    code that it calls) gets none of them; code restricted only by its parse options gets them there, as before
    qore#9613.  While the message of an event renders, which is kept for every reader, sandboxed code restricted from
    external information anywhere on the stack counts as well (QoreLoggerMessageRenderHelper).  In the formatting of
    an appender that may not format them, no public format call gets them.  The
    appender's own formatting calls no public format method (see QoreLoggerAppenderWithLayout::serializeImpl()) and
    is decided by QoreLoggerAppenderFormatHelper
*/
class QoreLoggerHostInfoHelper {
public:
    DLLLOCAL QoreLoggerHostInfoHelper();
    DLLLOCAL ~QoreLoggerHostInfoHelper();

    QoreLoggerHostInfoHelper(const QoreLoggerHostInfoHelper&) = delete;
    QoreLoggerHostInfoHelper& operator=(const QoreLoggerHostInfoHelper&) = delete;

    //! returns true if the host's values are left out in this thread
    DLLLOCAL static bool suppressed();

private:
    bool set = false;
};

//! Marks the formatting of an appender in this thread, for its scope
/** The appender's own formatting formats the host's values if the appender may (see
    QoreLoggerAppenderWithLayout::host_info), whatever code logs through it and whatever public format call of
    restricted code it runs in.  If it may, the code entered in its formatting decides for the public format methods
    that it calls (QoreLoggerHostInfoHelper, by the mark of this helper); if it may not, no public format call in its
    formatting gets them.  The mark also decides which code reads the locations of events in the formatting
    (QoreLoggerEvent::getLocationInfo()).  The destructor restores the state of the thread on every exit, also when the
    formatting raises an exception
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

    QoreLoggerAppenderFormatHelper(const QoreLoggerAppenderFormatHelper&) = delete;
    QoreLoggerAppenderFormatHelper& operator=(const QoreLoggerAppenderFormatHelper&) = delete;

    //! returns the view of the locations for the appender that formats in this thread, if any (qore#9255)
    /** Only ever narrows the view of the code that runs (see QoreLoggerEvent::getLocationInfo(), qore#9613)
    */
    DLLLOCAL static const QoreLocationReceiverView* locationView();

    //! returns the mark of the code that runs in the formatting of an appender in this thread, if any (qore#9613)
    DLLLOCAL static const QoreCallerCodeMark* codeMark();

private:
    //! the depth of the public format calls that leave out the host's values, restored after the formatting
    int prev_suppressed;
    //! the appender's decision: 1 if the host's values are left out in its formatting, otherwise 0
    int suppressed;
    const QoreLocationReceiverView* prev_view;
    //! the mark of the code that runs in the formatting (qore#9613)
    QoreCallerCodeMark mark;
    //! the mark of the formatting that this one runs in, restored after the formatting
    const QoreCallerCodeMark* prev_mark;
    //! the depth of the renderings of a message that this formatting runs in, restored after the formatting
    int prev_message_renders;
};

//! Marks the rendering of the message of an event in this thread, for its scope (qore#9613)
/** The message is rendered once, by the first code that reads it, and kept for every later reader: also sandboxed
    code that is on the stack below the formatting of an appender in which a message parameter of the host renders
    it, or that gets the event afterwards.  So while it renders, the code below an appender's formatting counts as
    well: the host's values are left out of the public format calls in it if sandboxed code restricted from external
    information is anywhere on the stack (QoreCallerCodeMark::stackMayReadExternalInfo(), QoreLoggerHostInfoHelper),
    and the locations that it reads are given as both the appender and the whole stack see them
    (QoreLoggerEvent::getLocationInfo()).  An appender's formatting in the rendering (an event that a message parameter
    logs) is rendered for that appender again (QoreLoggerAppenderFormatHelper)
*/
class QoreLoggerMessageRenderHelper {
public:
    DLLLOCAL QoreLoggerMessageRenderHelper();
    DLLLOCAL ~QoreLoggerMessageRenderHelper();

    QoreLoggerMessageRenderHelper(const QoreLoggerMessageRenderHelper&) = delete;
    QoreLoggerMessageRenderHelper& operator=(const QoreLoggerMessageRenderHelper&) = delete;

    //! returns true while a message renders in this thread, in the innermost formatting of an appender or outside any
    DLLLOCAL static bool active();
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
