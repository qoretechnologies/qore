/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerEvent.h LoggerEvent class definition */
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

#ifndef _QORE_MODULE_LOGGER_LOGGEREVENT_H

#define _QORE_MODULE_LOGGER_LOGGEREVENT_H

#include "qore_logger.h"

#include "QoreLoggerLevel.h"

class QoreLoggerEvent : public AbstractPrivateData, public AbstractDestructorPrivateData {
public:
    //! Returns the Qore values that the private data holds, for the value-aware registration checks (qore#7848)
    /** Takes the lock of the field that changes (values_m), which no thread holds for long, and not m0, which can be
        held while Qore code runs: the values are read whatever that code does (qore#8061)

        @return a new list of the values (referenced), or nullptr if it cannot be made (no memory)
    */
    DLLLOCAL QoreListNode* getValuesForCheck();

    DLLLOCAL QoreLoggerEvent(QoreObject* logger, const QoreStringNode* categoryName, const QoreObject* level,
            const QoreLoggerLevel* l,
            const QoreStringNode* message, const QoreListNode* msg_args, size_t offset,
            const QoreHashNode* location_info, const QoreCallStackFramePids* location_pids, int tid,
            const DateTimeNode* now, const QoreHashNode* throwable)
            : fqcn(new QoreStringNode(logger->getClassName())), logger(logger), owns_logger(true),
            categoryName(categoryName ? categoryName->stringRefSelf() : nullptr),
            level(level ? level->objectRefSelf() : nullptr),
            lvl(l ? l->refSelf() : nullptr),
            messageFmt(message->stringRefSelf()), messageArgs(msg_args ? msg_args->listRefSelf() : nullptr),
            offset(offset),
            threadId(tid), timeStamp(now->refSelf()),
            locationInfo(location_info ? location_info->hashRefSelf() : nullptr),
            locationPids(location_pids ? *location_pids : QoreCallStackFramePids()),
            hasLocationPids(location_pids != nullptr),
            throwableInfo(throwable ? throwable->hashRefSelf() : nullptr) {
        assert(timeStamp);
        assert(logger);
        logger->ref();
    }

    DLLLOCAL QoreLoggerEvent(QoreStringNode* fqcn, const QoreStringNode* categoryName, const QoreObject* level,
            const QoreLoggerLevel* l,
            const QoreStringNode* message, const QoreListNode* msg_args, size_t offset,
            const QoreHashNode* location_info, const QoreCallStackFramePids* location_pids, int tid,
            const DateTimeNode* now, const QoreHashNode* throwable)
            : fqcn(fqcn), categoryName(categoryName ? categoryName->stringRefSelf() : nullptr),
            level(level ? level->objectRefSelf() : nullptr),
            lvl(l ? l->refSelf() : nullptr),
            messageFmt(message->stringRefSelf()), messageArgs(msg_args ? msg_args->listRefSelf() : nullptr),
            offset(offset),
            threadId(tid), timeStamp(now->refSelf()),
            locationInfo(location_info ? location_info->hashRefSelf() : nullptr),
            locationPids(location_pids ? *location_pids : QoreCallStackFramePids()),
            hasLocationPids(location_pids != nullptr),
            throwableInfo(throwable ? throwable->hashRefSelf() : nullptr) {
        assert(timeStamp);
    }

    //! Returns the full qualified classname
    DLLLOCAL QoreStringNode* getFullQualifiedClassname() const;

    //! Returns the location information for this logging event, as the code running on the current thread sees it
    /** A location that the logger took from the call stack is given as get_thread_call_stack() would give it to the
        calling code: an appender or layout in restricted code does not get the location of the host's code that
        logged the event (qore#9255); a location that Qore code gave to the event's constructor is given as it is.

        While an appender's layout formats in the current thread (QoreLoggerAppenderFormatHelper), the code that runs
        reads the location for that appender: sandboxed and tenant code entered since the formatting began gets it only
        as both it and the code that set the appender's layout see it, other code as the code that set the layout sees
        it (qore#9613; see qore_get_location_for_caller_and_receiver() and
        QoreLoggerAppenderFormatHelper::codeMark()); while the message of an event renders, which is kept for every
        reader, the whole stack counts instead of the code entered since the formatting began
        (QoreLoggerMessageRenderHelper)

        @return a new reference to the location, or nullptr if there is none or an exception was raised in \a xsink
    */
    DLLLOCAL QoreHashNode* getLocationInfo(ExceptionSink* xsink) const;

    //! Returns the location information for this logging event, as the code whose view is \a view sees it
    /** For the builtin formatting of an appender's layout only (QoreLoggerAppenderWithLayout::serializeImpl()), whose
        result the appender gets: the location is given with the view of the code that set the layout (qore#9255);
        Qore code that runs in the formatting reads it with getLocationInfo()

        @return a new reference to the location, or nullptr if there is none or an exception was raised in \a xsink
    */
    DLLLOCAL QoreHashNode* getLocationInfoForAppender(const QoreLocationReceiverView& view, ExceptionSink* xsink)
            const;

    //! Returns a new event with the given message and throwable and the other values of this event (qore#9255)
    /** The location is kept with the Programs that decide which code sees it, so that the new event gives it to
        each reader as this one does

        @return a new LoggerEvent object, or nullptr if an exception was raised in \a xsink
    */
    DLLLOCAL QoreObject* copyWithMessage(const QoreStringNode* message, const QoreListNode* msg_args,
            const QoreHashNode* throwable, ExceptionSink* xsink) const;

    //! Returns the level of this event
    DLLLOCAL QoreObject* getLevel(ExceptionSink* xsink);

    //! Returns the logger level object for this event
    DLLLOCAL const QoreLoggerLevel* getLoggerLevel() const;

    //! Returns the logger which created the event
    DLLLOCAL QoreObject* getLogger() const;

    //! Returns the thread id which is related to event
    DLLLOCAL int getThreadId() const;

    //! Returns the category name
    DLLLOCAL QoreStringNode* getCategoryName() const;

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            if (lvl) {
                lvl->deref(xsink);
            }
            // the level, the arguments and the throwable are referenced by the object's internal members while it is
            // bound to one, see bind()
            if (owns_refs) {
                if (level) {
                    level->deref(xsink);
                }
                if (messageArgs) {
                    messageArgs->deref(xsink);
                }
                if (throwableInfo) {
                    throwableInfo->deref(xsink);
                }
            }
            if (owns_logger) {
                logger->deref(xsink);
            }
            if (locationInfo) {
                locationInfo->deref(xsink);
            }
            delete this;
        }
    }

    //! Binds the event to its LoggerEvent object
    /** Hands the references to the level, the arguments and the throwable over to the object's internal members,
        where the garbage collector can follow them (see design/dgc.md, Pattern A), and the reference to the logger to
        the logger internal member, which must be set.  Must be called after the private data is set in the object, by
        a caller with a reference to the event: other code that has the object can delete it at any time.  If it is
        deleted already, the event keeps its references.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int bind(QoreObject* obj, ExceptionSink* xsink);

    //! Called when the LoggerEvent object is destroyed; takes over the references to the values in its members
    /** The members are released with the object, but the private data can be referenced longer
    */
    DLLLOCAL void destructor(ExceptionSink* xsink);

    //! Does the same for an object that is deleted without its destructor (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }

    //! Returns the event timestamp as an @ref absolute_dates "absolute date/time value"
    DLLLOCAL DateTimeNode* getTimeStamp() const;

    //! Returns a relative timestamp for the event
    /**
        Returns a @ref relative_dates "relative date/time value" for the amount of time passed
        from the beginning of execution to the time when the event was constructed.

        @see @ref getStartTime()
    */
    DLLLOCAL DateTimeNode* getRelativeTime(ExceptionSink* xsink) const;

    //! Returns throwable info, if any
    DLLLOCAL QoreHashNode* getThrowableInfo() const;

    //! Generates a globally unique integer identifier and associates it to the event
    DLLLOCAL int getUniqueId() const;

    //! Returns the string message for the logging event
    DLLLOCAL QoreStringNode* getMessage(ExceptionSink* xsink) const;

    //! Returns the time when the application/logger started to calculate relative time
    DLLLOCAL static DateTimeNode* getStartTime();

    //! Sets the starting time for relative time
    DLLLOCAL static void setStartTime(const DateTimeNode* time);

    //! initializes the static data and registers the fork handlers of the static locks; called by the module
    //! initialization
    DLLLOCAL static void init(ExceptionSink* xsink);

    //! releases the start time and removes the fork handlers of the static locks; called when the module is deleted
    DLLLOCAL static void del();

protected:
    //! Fully Qualified Class Name of the calling category class.
    SimpleRefHolder<QoreStringNode> fqcn;

    //! The logger, which the object's logger internal member holds while the object exists
    QoreObject* const logger = nullptr;
    //! true if the private data holds a reference to the logger: before bind() and once the object is deleted
    bool owns_logger = false;

    //! The category (logger) name.
    SimpleRefHolder<QoreStringNode> categoryName;

    //! Level of the logging event; changed only with values_m held once the event is published (qore#8061)
    QoreLoggerVisitedField<QoreObject*> level;
    QoreLoggerLevel* lvl = nullptr;

    //! The application supplied message of logging event (not rendered)
    SimpleRefHolder<QoreStringNode> messageFmt;

    //! arguments to be rendered
    QoreListNode* const messageArgs = nullptr;

    //! Starting argument element in messageArgs
    size_t offset = 0;

    //! The application supplied message rendered through the rendering mechanism.
    mutable SimpleRefHolder<QoreStringNode> renderedMessage;

    //! related thread id
    int threadId;

    //! event time stamp
    SimpleRefHolder<DateTimeNode> timeStamp;

    //! location information where the logging was performed.
    QoreHashNode* const locationInfo = nullptr;

    //! the Programs of the call site of locationInfo, which decide which code sees it (qore#9255)
    const QoreCallStackFramePids locationPids;

    //! true if locationPids is set: the logger took the location from the call stack; false: Qore code gave it
    const bool hasLocationPids = false;

    //! internal representation of throwable
    QoreHashNode* const throwableInfo = nullptr;

    //! unique id
    int uniqueId = sequence.next();

    //! Atomicity lock for internal changes
    mutable QoreThreadLock m0;

    //! The lock of the fields that the visitor of the registration walks reads (qore#8061)
    /** Of those fields, only \c level changes once the event is made (getLevel()): it is set with this lock held
        (innermost: no Qore code runs, nothing is freed, no other lock is taken and no exception is raised with it
        held), after the internal member that holds the new level was written, which marks it if the event is
        registered; getValuesForCheck() takes it alone, so it waits only for that change
    */
    mutable QoreThreadLock values_m;

#ifdef DEBUG
public:
    //! Makes getValuesForCheck() say that the values cannot be read now (tests, qore#8061)
    QoreLoggerDbgValuesBusy dbg_values_busy;

    //! Runs \a code with m0 held; the visitor of the registration walks does not wait for it (tests, qore#7882,
    //! qore#8061)
    DLLLOCAL void dbgWithLock(const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
        AutoLocker al(m0);
        code->execValue(nullptr, xsink).discard(xsink);
    }
protected:
#endif


    //! The object the event is bound to, see bind(); not referenced, as the object owns the private data
    QoreObject* self = nullptr;

    //! True if the references to level, messageArgs and throwableInfo are held by the private data
    bool owns_refs = true;
    //! True once the LoggerEvent object is deleted; changed with m0 held
    bool object_deleted = false;

    //! unique id generator
    static Sequence& sequence;

    //! origin stamp to calculate relative time
    static SimpleRefHolder<DateTimeNode>& startTime;

    //! Global atomicity lock
    static QoreThreadLock& m;

    //! the fork handlers of the unique id generator and the atomicity lock, which are leaf locks (see
    //! QoreForkHandler.h)
    static QoreForkHandlerRegistration* sequence_fork_reg;
    static QoreForkHandlerRegistration* m_fork_reg;

    //! Render the log message
    DLLLOCAL void renderMessageLocked(ExceptionSink* xsink) const;
};

//! the private data visitor of the class (qore#7848)
DLLLOCAL QoreListNode* qore_logger_event_check_values(AbstractPrivateData* pd);

#endif
