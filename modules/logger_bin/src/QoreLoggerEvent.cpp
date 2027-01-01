/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerEvent.cpp LoggerEvent class definition */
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

#include "qore_logger.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "QC_LoggerEvent.h"
#include "QC_LoggerLevel.h"
#include "QoreLoggerEvent.h"
#include "QoreLoggerLayoutPattern.h"

#include <memory>

static QoreNeverDestroyed<SimpleRefHolder<DateTimeNode>> logger_event_startTime_storage;
SimpleRefHolder<DateTimeNode>& QoreLoggerEvent::startTime = logger_event_startTime_storage.value;
static QoreNeverDestroyed<Sequence> logger_event_sequence_storage(1);
Sequence& QoreLoggerEvent::sequence = logger_event_sequence_storage.value;
static QoreNeverDestroyed<QoreThreadLock> logger_event_m_storage;
QoreThreadLock& QoreLoggerEvent::m = logger_event_m_storage.value;
QoreForkHandlerRegistration* QoreLoggerEvent::sequence_fork_reg = nullptr;
QoreForkHandlerRegistration* QoreLoggerEvent::m_fork_reg = nullptr;

void QoreLoggerEvent::init(ExceptionSink* xsink) {
    int us;
    int64 seconds = q_epoch_us(us);
    startTime = DateTimeNode::makeAbsolute(currentTZ(), seconds, us);

    // the events can be created in a child process created with fork(); the holders of both locks only allocate
    // and free memory
    assert(!sequence_fork_reg && !m_fork_reg);
    sequence_fork_reg = qore_register_fork_handler(QFR_MODULE_LEAF, "logger_event_sequence",
        qore_fork_prepare_thread_lock, qore_fork_parent_thread_lock, qore_fork_child_thread_lock,
        static_cast<QoreThreadLock*>(&sequence));
    m_fork_reg = qore_register_fork_handler(QFR_MODULE_LEAF, "logger_event_start_time", qore_fork_prepare_thread_lock,
        qore_fork_parent_thread_lock, qore_fork_child_thread_lock, &m);
    if (!sequence_fork_reg || !m_fork_reg) {
        xsink->outOfMemory();
    }
}

void QoreLoggerEvent::del() {
#ifdef DEBUG
    qore_logger_dbg_del_arrived(QLSH_EVENT);
#endif
    // the start time is released when the module is deleted, while the types still exist; its holder is never
    // destroyed (qore#8833)
    SimpleRefHolder<DateTimeNode> st;
    {
        AutoLocker al(m);
        st = startTime.release();
    }
#ifdef DEBUG
    qore_logger_dbg_del_finished(QLSH_EVENT);
#endif

    qore_unregister_fork_handler(m_fork_reg);
    m_fork_reg = nullptr;
    qore_unregister_fork_handler(sequence_fork_reg);
    sequence_fork_reg = nullptr;
}

//! Returns the full qualified classname
QoreStringNode* QoreLoggerEvent::getFullQualifiedClassname() const {
    return fqcn ? fqcn->stringRefSelf() : nullptr;
}

//! Returns the location information for this logging event
QoreHashNode* QoreLoggerEvent::getLocationInfo(ExceptionSink* xsink) const {
    if (!locationInfo) {
        return nullptr;
    }
    // a location taken from the call stack is given as the reading code would get it from the call stack (qore#9255)
    if (hasLocationPids) {
        // code that runs while an appender's layout formats the event (a layout's format(), a message parameter)
        // reads it for the appender: sandboxed and tenant code entered in the formatting gets the location only as
        // both it and the code that set the appender's layout see it, so that the appender's view never widens its
        // view (qore#9613; also a method of an object or a call reference that has the provenance of sandboxed code,
        // such as a call of this method on an event logged while sandboxed code was on the stack); other code, also a
        // host's pattern that the host's layout calls for sandboxed code that logged, gets it as the appender sees it,
        // so that its view never widens the appender's (qore#9255)
        // while the message of an event renders, which is kept for every reader, the whole stack counts (no mark):
        // sandboxed code below the formatting as well (qore#9613)
        if (const QoreLocationReceiverView* view = QoreLoggerAppenderFormatHelper::locationView()) {
            return qore_get_location_for_caller_and_receiver(locationInfo, locationPids, *view, xsink,
                QoreLoggerMessageRenderHelper::active() ? nullptr : QoreLoggerAppenderFormatHelper::codeMark());
        }
        // a message that renders outside the formatting of an appender: as the code that runs sees it, and as the
        // whole stack sees it (also the file names)
        if (QoreLoggerMessageRenderHelper::active()) {
            std::unique_ptr<QoreLocationReceiverView, void (*)(QoreLocationReceiverView*)>
                own(qore_location_receiver_view_capture(xsink), qore_location_receiver_view_delete);
            if (!own) {
                return nullptr;
            }
            return qore_get_location_for_caller_and_receiver(locationInfo, locationPids, *own, xsink);
        }
        return qore_get_location_for_caller(locationInfo, locationPids, xsink);
    }
    return locationInfo->hashRefSelf();
}

QoreHashNode* QoreLoggerEvent::getLocationInfoForAppender(const QoreLocationReceiverView& view,
        ExceptionSink* xsink) const {
    if (!locationInfo) {
        return nullptr;
    }
    // the builtin formatting of the appender's layout, whose result the appender gets: the location is
    // given as the code that set the layout sees it, not as the code that logs (whose thread formats) sees it
    // (qore#9255)
    if (hasLocationPids) {
        return qore_get_location_for_receiver(locationInfo, locationPids, view, xsink);
    }
    return locationInfo->hashRefSelf();
}

QoreObject* QoreLoggerEvent::copyWithMessage(const QoreStringNode* message, const QoreListNode* msg_args,
        const QoreHashNode* throwable, ExceptionSink* xsink) const {
    ReferenceHolder<QoreObject> rv(new QoreObject(QC_LOGGEREVENT, getProgram()), xsink);
    // the level object of the copy is made from the level when it is read (see getLevel())
    QoreLoggerEvent* ev = new QoreLoggerEvent(fqcn ? fqcn->stringRefSelf() : new QoreStringNode, *categoryName,
        nullptr, lvl, message, msg_args, 0, locationInfo, hasLocationPids ? &locationPids : nullptr, threadId,
        *timeStamp, throwable);
    // no other code has the object yet
    rv->setPrivate(CID_LOGGEREVENT, ev);
    if (ev->bind(*rv, xsink)) {
        return nullptr;
    }
    return rv.release();
}

//! Returns the level of this event
QoreObject* QoreLoggerEvent::getLevel(ExceptionSink* xsink) {
    AutoLocker al(m0);
    if (!level && lvl) {
        lvl->ref();
        ReferenceHolder<QoreObject> holder(new QoreObject(QC_LOGGERLEVEL, getProgram(), lvl), xsink);
        if (!owns_refs) {
            // the level internal member holds the reference
            if (self->setMemberValue("level", QC_LOGGEREVENT, holder->objectRefSelf(), xsink)) {
                return nullptr;
            }
            // the field that the visitor of the registration walks reads (qore#8061)
            level.exchange(values_m, *holder);
        } else {
            level.exchange(values_m, holder.release());
        }
    }
    return level ? level->objectRefSelf() : nullptr;
}

int QoreLoggerEvent::bind(QoreObject* obj, ExceptionSink* xsink) {
    AutoLocker al(m0);
    assert(owns_refs);
    assert(!self);
    // other code deleted the object since it got the private data, or before
    if (object_deleted) {
        return 0;
    }
    // the members get their own references; only when all are set, the private data drops its references
    if (level && obj->setMemberValue("level", QC_LOGGEREVENT, level->objectRefSelf(), xsink)) {
        return -1;
    }
    if (messageArgs && obj->setMemberValue("messageArgs", QC_LOGGEREVENT, messageArgs->listRefSelf(), xsink)) {
        return -1;
    }
    if (throwableInfo && obj->setMemberValue("throwableInfo", QC_LOGGEREVENT, throwableInfo->hashRefSelf(),
            xsink)) {
        return -1;
    }
    if (level) {
        level->deref(xsink);
    }
    if (messageArgs) {
        messageArgs->deref(xsink);
    }
    if (throwableInfo) {
        throwableInfo->deref(xsink);
    }
    if (owns_logger) {
        logger->deref(xsink);
        owns_logger = false;
    }
    self = obj;
    owns_refs = false;
    return 0;
}

void QoreLoggerEvent::destructor(ExceptionSink* xsink) {
    AutoLocker al(m0);
    object_deleted = true;
    if (owns_refs) {
        // not bound to the object: the event still has its own references
        return;
    }
    if (level) {
        level->ref();
    }
    if (messageArgs) {
        messageArgs->ref();
    }
    if (throwableInfo) {
        throwableInfo->ref();
    }
    // the logger internal member holds it until now
    if (logger) {
        logger->ref();
        owns_logger = true;
    }
    owns_refs = true;
    self = nullptr;
}

//! Returns the logger level object for this event
const QoreLoggerLevel* QoreLoggerEvent::getLoggerLevel() const {
    return lvl;
}

//! Returns the logger which created the event
QoreObject* QoreLoggerEvent::getLogger() const {
    return logger ? logger->objectRefSelf() : nullptr;
}

//! Returns the thread id which is related to event
int QoreLoggerEvent::getThreadId() const {
    return threadId;
}

//! Returns the category name
QoreStringNode* QoreLoggerEvent::getCategoryName() const {
    return categoryName ? categoryName->stringRefSelf() : nullptr;
}

//! Returns the event timestamp as an @ref absolute_dates "absolute date/time value"
DateTimeNode* QoreLoggerEvent::getTimeStamp() const {
    return timeStamp->refSelf();
}

//! Returns a relative timestamp for the event
/**
    Returns a @ref relative_dates "relative date/time value" for the amount of time passed
    from the beginning of execution to the time when the event was constructed.

    @see @ref getStartTime()
*/
DateTimeNode* QoreLoggerEvent::getRelativeTime(ExceptionSink* xsink) const {
    SimpleRefHolder<DateTimeNode> start;
    {
        AutoLocker al(m);
#ifdef DEBUG
        qore_logger_dbg_hold_read(QLSH_EVENT);
#endif
        if (startTime) {
            start = startTime->refSelf();
        }
    }
    if (!start) {
        return DateTimeNode::makeRelative(0, 0, 0, 0, 0, 0, 0);
    }
    // a difference out of range raises INVALID-DATE (qore#6103)
    return timeStamp->subtractBy(**start, xsink);
}

//! Returns throwable info, if any
QoreHashNode* QoreLoggerEvent::getThrowableInfo() const {
    return throwableInfo ? throwableInfo->hashRefSelf() : nullptr;
}

//! Generates a globally unique integer identifier and associates it to the event
int QoreLoggerEvent::getUniqueId() const {
    return uniqueId;
}

//! Returns the string message for the logging event
QoreStringNode* QoreLoggerEvent::getMessage(ExceptionSink* xsink) const {
    AutoLocker al(m0);
    if (!renderedMessage) {
        renderMessageLocked(xsink);
        if (!renderedMessage) {
            assert(*xsink);
            return nullptr;
        }
    }
    return renderedMessage->stringRefSelf();
}

//! Returns the time when the application/logger started to calculate relative time
DateTimeNode* QoreLoggerEvent::getStartTime() {
    AutoLocker al(m);
    if (!startTime) {
        return DateTimeNode::makeAbsolute(nullptr, 0, 0);
    }
    return startTime->refSelf();
}

//! Sets the starting time for relative time
void QoreLoggerEvent::setStartTime(const DateTimeNode* time) {
    assert(time);
    AutoLocker al(m);
    startTime = time->refSelf();
}

void QoreLoggerEvent::renderMessageLocked(ExceptionSink* xsink) const {
    // the message is kept for every reader: the code below the formatting of an appender counts as well (qore#9613)
    QoreLoggerMessageRenderHelper message_render_helper;
    // evaluating of callable parameters (via LoggerEventParameter) may be used to get time consuming stuff
    // i.e. they are evaluated only when logging is performed
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(messageFmt->stringRefSelf(), xsink);
    if (messageArgs) {
        ConstListIterator i(messageArgs, (ssize_t)offset - 1);
        while (i.next()) {
            const QoreValue arg = i.getValue();
            bool done = false;
            if (arg.getType() == NT_OBJECT) {
                QoreObject* obj = const_cast<QoreObject*>(arg.get<const QoreObject>());
                // FIXME: implement proper hierarchy check with LoggerEventParameter as a base class
                if (!strcmp("LoggerEventParameter", obj->getClassName())) {
                    ExceptionSink xsink2;
                    ValueHolder v(obj->evalMethod("call", nullptr, &xsink2), xsink);
                    if (xsink2) {
                        args->push(xsink2.getExceptionInfo(), xsink);
                    } else {
                        args->push(v.release(), xsink);
                    }
                    done = true;
                }
            }
            if (!done) {
                args->push(arg.refSelf(), xsink);
            }
        }
    }
    // message is considered as printf() format so we process it this way.
    renderedMessage = q_sprintf(*args, 0, 0, xsink);
}

QoreListNode* QoreLoggerEvent::getValuesForCheck() {
    // the location is held only here; the logger, level, arguments and throwable are the internal members too
    // (qore#7848)
    try {
#ifdef DEBUG
        if (dbg_values_busy.busy()) {
            return nullptr;
        }
#endif
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        // the lock of the field that changes, which no thread holds for long: m0, which can be held while Qore code
        // runs, is not taken, so that the values are read whatever that code does (qore#8061)
        AutoLocker al(values_m);
        if (logger) {
            rv->push(logger->objectRefSelf(), nullptr);
        }
        if (level) {
            rv->push(level->objectRefSelf(), nullptr);
        }
        if (messageArgs) {
            rv->push(messageArgs->refSelf(), nullptr);
        }
        if (locationInfo) {
            rv->push(locationInfo->refSelf(), nullptr);
        }
        if (throwableInfo) {
            rv->push(throwableInfo->refSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_logger_event_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLoggerEvent*>(pd)->getValuesForCheck();
}
