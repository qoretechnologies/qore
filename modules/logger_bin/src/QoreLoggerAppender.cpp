/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerAppender.cpp LoggerAppender class definition */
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
#include "QC_LoggerAppender.h"
#include "QC_LoggerFilter.h"
#include "QC_LoggerAppenderQueue.h"
#include "QC_LoggerAppenderWithLayout.h"
#include "QC_LoggerEvent.h"
#include "QoreLoggerLayoutPattern.h"

namespace {
//! The arguments of a call of a method of an object of the logger in qore_logger_eval_for() (qore#8245)
struct EvalMethodArgs {
    QoreObject* obj;
    //! the method found for the class of \a obj, which can be missing (qore_logger_eval_method() raises
    //! LOGGER-ERROR then), unless \a by_name is set
    const QoreMethod* meth;
    //! the name of the method
    const char* name;
    const QoreListNode* args;
    //! set to call the method \a name of the object (a filter's eval()) instead of \a meth
    bool by_name = false;
};

QoreValue eval_method(void* arg, ExceptionSink* xsink) {
    EvalMethodArgs* a = static_cast<EvalMethodArgs*>(arg);
    return a->by_name
        ? a->obj->evalMethod(a->name, a->args, xsink)
        : qore_logger_eval_method(a->obj, a->meth, a->name, a->args, xsink);
}

//! The arguments of the builtin serialization of an appender with a layout in qore_logger_eval_for() (qore#9613)
struct SerializeBuiltinArgs {
    QoreLoggerAppenderWithLayout* a;
    const QoreObject* event;
    QoreLoggerEvent* e;
};

QoreValue serialize_builtin(void* arg, ExceptionSink* xsink) {
    SerializeBuiltinArgs* a = static_cast<SerializeBuiltinArgs*>(arg);
    return a->a->serializeImpl(xsink, a->event, a->e, true);
}
}

QoreLoggerAppender::QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self) : self(self) {
    setupMethods();
    setDirect(xsink);
}

QoreLoggerAppender::QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self, const QoreStringNode* n) : self(self),
        name(n->stringRefSelf()) {
    setupMethods();
    setDirect(xsink);
}

QoreLoggerAppender::QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self, const QoreLoggerAppender& old)
        : self(self), name(old.name ? old.name->stringRefSelf() : nullptr) {
    setupMethods();
    setDirect(xsink);
}

int qore_logger_check_appender_copy(const QoreObject* old, ExceptionSink* xsink) {
    // the copy uses the queue, the filters and the layout of the original
    return qore_logger_check_change(old, QRCK_ATTACH, nullptr, 0, "copy", xsink);
}

int QoreLoggerAppender::copyState(QoreLoggerAppender& old, ExceptionSink* xsink) {
    QoreLoggerAppenderCopyState state(xsink);
    {
        QoreAutoRWReadLocker arl(old.lock);
        old.getCopyStateLocked(state);
    }
    return setCopyState(state, xsink);
}

void QoreLoggerAppender::getCopyStateLocked(QoreLoggerAppenderCopyState& state) const {
    if (filters) {
        state.filters = filters->listRefSelf();
    }
    if (queue) {
        state.queue = queue->objectRefSelf();
    }
    if (qqueue) {
        qqueue->ref();
        state.qqueue = qqueue;
    }
}

int QoreLoggerAppender::setCopyState(QoreLoggerAppenderCopyState& state, ExceptionSink* xsink) {
    // the members hold the references: each is written first, so that a write that fails sets no field
    if (self->setMemberValue("filters", QC_LOGGERAPPENDER, state.filters ? QoreValue(state.filters->listRefSelf())
            : QoreValue(), xsink)) {
        return -1;
    }
    filters.exchange(values_m, *state.filters);
    if (self->setMemberValue("q", QC_LOGGERAPPENDER, state.queue ? QoreValue(state.queue->objectRefSelf())
            : QoreValue(), xsink)) {
        return -1;
    }
    queue.exchange(values_m, *state.queue);
    assert(!qqueue);
    qqueue = state.qqueue.release();
    return 0;
}

void QoreLoggerAppender::setDirect(ExceptionSink* xsink) {
    const QoreClass* cls = self->getClass();
    const QoreMethod* m = qore_logger_find_method(*cls, "pushEvent");
    direct_push_event = m && m->isBuiltin();
    m = qore_logger_find_method(*cls, "ensureAtomicOperations");
    direct_ensure_atomic_operations = m && m->isBuiltin();
    m = qore_logger_find_method(*cls, "serializeImpl");
    if (m && m->isBuiltin()) {
        ReferenceHolder<QoreLoggerAppenderWithLayout> a(
            self->tryGetReferencedPrivateData<QoreLoggerAppenderWithLayout>(CID_LOGGERAPPENDERWITHLAYOUT, xsink),
            xsink
        );
        if (a) {
            al = a.release();
        }
    }
}

//! Returns the appender name
QoreStringNode* QoreLoggerAppender::getName() const {
    return !name || name->empty() ? new QoreStringNode : name->stringRefSelf();
}

//! Sets the appender queue.
/**
    Data are passed to target device synchronously
    unless queue is assigned. In this case data are queued and
    dedicated process will process it asynchronously

    @param queue the queue to set

    @throw "LOGGER-ERROR" thrown if the appender is opened, or while another thread opens or closes it
*/
void QoreLoggerAppender::setQueue(ExceptionSink* xsink, const QoreObject* queue,
        ReferenceHolder<QoreLoggerAppenderQueue>& holder) {
    // the queue object that the member held, released after the lock, so that the write releases nothing that runs
    // code: the write then fails only if it is refused, and changes nothing then (qore#7950)
    ReferenceHolder<QoreObject> displaced(xsink);
    // the queue is marked before the lock is taken, once the change is known to be made (qore#7882)
    QoreLoggerStoreMark sm(self);
    while (true) {
        {
            QoreAutoRWReadLocker arl(lock);
            if (active || change != Change::NONE) {
                xsink->raiseException("LOGGER-ERROR", "Appender is opened or being closed");
                return;
            }
        }
        if (sm.mark(QoreValue(const_cast<QoreObject*>(queue)), xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        setQueueLocked(xsink, queue, holder, displaced);
        return;
    }
}

void QoreLoggerAppender::setQueueLocked(ExceptionSink* xsink, const QoreObject* queue,
        ReferenceHolder<QoreLoggerAppenderQueue>& holder, ReferenceHolder<QoreObject>& displaced) {
    // also while close() runs: the appender still uses its queue
    if (active || change != Change::NONE) {
        xsink->raiseException("LOGGER-ERROR", "Appender is opened or being closed");
        return;
    }
    //printd(5, "QoreLoggerAppender::setQueue() this: %p self: %p old queue: %p qq: %p new: %p\n", this, self,
    //    this->queue, qqueue, queue);
    // the member holds the reference to the queue object: it is written first, so that a write that is refused (the
    // object is shared or registered, or was deleted) leaves the queue as it was (qore#7882, qore#7950)
    assert(!queue == !holder);
    displaced = this->queue ? this->queue->objectRefSelf() : nullptr;
    self->setValue("q", queue ? QoreValue(queue->objectRefSelf()) : QoreValue(), xsink);
    if (*xsink) {
        return;
    }
    if (qqueue) {
        qqueue->deref(xsink);
        qqueue = nullptr;
    }
    // the field that the visitor of the registration walks reads (qore#8061)
    this->queue.exchange(values_m, const_cast<QoreObject*>(queue));
    if (queue) {
        qqueue = holder.release();
    }
}

//! Returns async queue or @ref nothing when events are processed synchronously
/**
*/
QoreObject* QoreLoggerAppender::getQueue() {
    QoreAutoRWReadLocker awl(lock);
    return queue ? queue->objectRefSelf() : nullptr;
}

bool QoreLoggerAppender::startChange(Change c) {
    AutoLocker al(change_m);
    while (change != Change::NONE) {
        // the thread that makes the change cannot wait for itself, and a second close() has nothing to do: it does not
        // wait, as the first one can wait for the code that calls it
        if (change_tid == q_gettid() || (c == Change::CLOSE && change == Change::CLOSE)) {
            return false;
        }
        change_cond.wait(change_m);
    }
    QoreAutoRWWriteLocker awl(lock);
    if (active == (c == Change::OPEN)) {
        return false;
    }
    change = c;
    change_tid = q_gettid();
    if (c == Change::CLOSE) {
        active = false;
    }
    return true;
}

void QoreLoggerAppender::endChange() {
    AutoLocker al(change_m);
    change = Change::NONE;
    change_tid = 0;
    change_cond.broadcast();
}

//! Opens logging resources
/**
    The appender must be opened to accept any logging events
*/
void QoreLoggerAppender::open(ExceptionSink* xsink) {
    if (!startChange(Change::OPEN)) {
        return;
    }
    ON_BLOCK_EXIT_OBJ(*this, &QoreLoggerAppender::endChange);
    // without the lock, as the close event: its code can use the appender, or wait for a thread that does; a thread
    // that logs meanwhile waits for the end of the change in post() (waitForOpen())
    pushEvent(xsink, EVENT_OPEN);
    QoreAutoRWWriteLocker awl(lock);
    active = true;
}

void QoreLoggerAppender::waitForOpen() {
    if (change != Change::OPEN) {
        return;
    }
    AutoLocker al(change_m);
    // not the thread that opens the appender, which would wait for itself: the appender is not open for it yet
    while (change == Change::OPEN && change_tid != q_gettid()) {
        change_cond.wait(change_m);
    }
}

//! Releases any resources allocated by the appender and closes it
void QoreLoggerAppender::close(ExceptionSink* xsink) {
    if (!startChange(Change::CLOSE)) {
        return;
    }
    ON_BLOCK_EXIT_OBJ(*this, &QoreLoggerAppender::endChange);
    // without the lock, which a thread that logs to the appender needs: the close event can wait for such a thread
    pushEvent(xsink, EVENT_CLOSE);
}

//! Returns @ref True if the appender is open and therefore active
bool QoreLoggerAppender::isOpen() const {
    return active;
}

//! Adds a filter to the chain
/**
    @param filter the new filter to add
    @param top if @ref True then the filter is added at the start of the filter chain, if @ref False (the default),
    the filter is added at the end of the chain
    @throw "LOGGER-ERROR" thrown if the filter is already in the list
*/
void QoreLoggerAppender::addFilter(ExceptionSink* xsink, const QoreObject* filter, bool top) {
    ReferenceHolder<QoreObject> filt(filter->objectRefSelf(), xsink);
    // the list that the member held, released after the lock (see setFiltersLocked())
    ReferenceHolder<QoreListNode> displaced(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        // the new filter list is marked before the lock is taken, once the change is known to be made: the filter,
        // and the filters that the list holds now (qore#7882)
        if (hasFilter(filter)) {
            xsink->raiseException("LOGGER-ERROR", "Filter already exists in list");
            return;
        }
        if (sm.mark(QoreValue(const_cast<QoreObject*>(filter)), xsink) || markFilters(sm, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        addFilterLocked(xsink, filter, filt, top, displaced);
        return;
    }
}

bool QoreLoggerAppender::hasFilter(const QoreObject* filter) {
    QoreAutoRWReadLocker arl(lock);
    if (filters) {
        ConstListIterator i(filters);
        while (i.next()) {
            if (i.getValue().get<const QoreObject>() == filter) {
                return true;
            }
        }
    }
    return false;
}

int QoreLoggerAppender::markFilters(QoreLoggerStoreMark& sm, ExceptionSink* xsink) {
    ValueHolder cur(self->getReferencedMemberNoMethod("filters", QC_LOGGERAPPENDER, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return sm.markElements(cur->getType() == NT_LIST ? cur->get<const QoreListNode>() : nullptr, xsink);
}

void QoreLoggerAppender::addFilterLocked(ExceptionSink* xsink, const QoreObject* filter,
        ReferenceHolder<QoreObject>& filt, bool top, ReferenceHolder<QoreListNode>& displaced) {
    if (filters) {
        ConstListIterator i(filters);
        while (i.next()) {
            if (i.getValue().get<const QoreObject>() == filter) {
                xsink->raiseException("LOGGER-ERROR", "Filter already exists in list");
                return;
            }
        }
    }
    // the filters internal member is set to a new list, so that the garbage collector sees the change
    ReferenceHolder<QoreListNode> l(filters ? filters->copy() : new QoreListNode(QC_LOGGERFILTER->getTypeInfo()),
        xsink);
    // a list that cannot be made (ex: no memory) is not published
    if (top ? l->insert(filt.release(), xsink) : l->push(filt.release(), xsink)) {
        return;
    }
    setFiltersLocked(xsink, l.release(), displaced);
}

int QoreLoggerAppender::setFiltersLocked(ExceptionSink* xsink, QoreListNode* l,
        ReferenceHolder<QoreListNode>& displaced) {
    assert(!owns_refs);
    // the list that the member holds is kept, so that the write releases nothing that runs code (the destructor of a
    // filter): the write then fails only if it is refused, and changes nothing then (qore#7950)
    displaced = filters ? filters->listRefSelf() : nullptr;
    // the member holds the reference to the list: it is written first, so that a write that is refused (the object is
    // shared or registered, or was deleted) leaves the filters as they were, and the list, which the write consumes,
    // is not used (qore#7882)
    if (self->setMemberValue("filters", QC_LOGGERAPPENDER, l, xsink)) {
        return -1;
    }
    // the field that the visitor of the registration walks reads (qore#8061)
    filters.exchange(values_m, l);
    return 0;
}

void QoreLoggerAppender::destructor(ExceptionSink* xsink) {
    QoreAutoRWWriteLocker awl(lock);
    if (owns_refs) {
        return;
    }
    if (filters) {
        filters->ref();
    }
    if (queue) {
        queue->ref();
    }
    takeRefsLocked();
    owns_refs = true;
}

//! Removes the given filter from the filter chain.
/**
    @param filter the filter to remove
*/
void QoreLoggerAppender::removeFilter(ExceptionSink* xsink, const QoreObject* filter) {
    // the removed filter is released after the lock, so that its destructor, if it runs, does not run with the lock
    // held
    ReferenceHolder<QoreListNode> removed(xsink);
    // the list that the member held, released after the lock (see setFiltersLocked())
    ReferenceHolder<QoreListNode> displaced(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        // the filters that the new list holds are marked before the lock is taken (qore#7882)
        if (markFilters(sm, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        if (!filters) {
            return;
        }
        ConstListIterator i(filters);
        while (i.next()) {
            if (i.getValue().get<const QoreObject>() == filter) {
                // the filters internal member is set to a new list, so that the garbage collector sees the change
                ReferenceHolder<QoreListNode> l(filters->copy(), xsink);
                // the filter stays in the chain if the change is refused; the extracted reference is released then
                // too
                removed = l->extract(i.index(), 1);
                setFiltersLocked(xsink, l.release(), displaced);
                return;
            }
        }
        return;
    }
}

//! Clears the filter chain by removing all filters
void QoreLoggerAppender::removeAllFilters(ExceptionSink* xsink) {
    // the removed filters are released after the lock, so that their destructors, if they run, do not run with the
    // lock held
    ReferenceHolder<QoreListNode> removed(xsink);
    QoreAutoRWWriteLocker awl(lock);
    if (filters) {
        // the member is written first: the chain is cleared only if the write is not refused (qore#7882, qore#7950);
        // the list is kept, so that the write releases nothing that runs code, and released after the lock
        removed = filters->listRefSelf();
        if (self->setMemberValue("filters", QC_LOGGERAPPENDER, QoreValue(), xsink)) {
            return;
        }
        // the field that the visitor of the registration walks reads (qore#8061)
        filters.exchange(values_m, nullptr);
    }
}

//! Returns the filter chain as a list
/**
    Note that appender filter chain may be modified as internal lock is released when copy of list is returned
*/
QoreListNode* QoreLoggerAppender::getFilters() {
    QoreAutoRWReadLocker awl(lock);
    return filters ? filters->listRefSelf() : new QoreListNode(QC_LOGGERFILTER->getTypeInfo());
}

//! Pushes the given event on the queue or calls @ref processEvent() in case of synchronous processing
/**
    @param type the event type
    @param params parameters for the event according to the event type

    @return @ref True if the event was accepted/processed, @ref False if not

    @see @ref processEvent()
*/
bool QoreLoggerAppender::pushEvent(ExceptionSink* xsink, int64 type, QoreValue params) {
    {
        QoreAutoRWReadLocker awl(lock);
        // a queue whose object was destroyed is processed by nobody: the event is processed synchronously (qore#7881)
        if (queue && !(qqueue && qqueue->isClosed())) {
            bool rv = pushQueueLocked(xsink, type, params);
            // also when the queue was closed while the event was pushed
            if (rv || *xsink || !qqueue || !qqueue->isClosed()) {
                return rv;
            }
        }
    }

    dispatchEvent(type, params, xsink);
    return true;
}

// Pushes data on the queue
bool QoreLoggerAppender::pushQueueLocked(ExceptionSink* xsink, int64 type, const QoreValue params) {
    assert(queue);
    //printd(5, "QoreLoggerAppender::pushQueueLocked() queue: %p qqueue: %p type: %d\n", queue, qqueue, type);
    if (qqueue) {
        // false if the event was not queued: also when the queue was closed (qore#7881)
        return qqueue->push(xsink, self, type, params);
    }

    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(self->objectRefSelf(), xsink);
    args->push(type, xsink);
    args->push(params.refSelf(), xsink);
    QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
    ValueHolder v(queue->evalMethod("push", *args, xsink), xsink);
    return v->getAsBool();
}

//! Posts the given event to the output queue
/**
    Invokes filters; when the event is accepted then it is posted to the queue in case of
    asynchronous processing, or it is immediately logged by the @ref processEvent() method
    in case of synchronous processing.

    @see @ref processEvent()

    @param event the event to post

    @return True if the event has been posted, @ref False if not (filtered out, appender inactive,
    event not accepted on queue, etc)
 */
 bool QoreLoggerAppender::post(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e) {
    // this appender processes the event for itself, also when an appender's formatting logs to it: no appender's view
    // applies to its filters and its Qore code (qore#9613); an appender with a layout sets its own in its formatting
    // (QoreLoggerAppenderFormatHelper: its decision, its view and its mark).  The decision on the host's values and the
    // mark of a formatting that this call runs in are kept for the filters and a serializeImpl() without a layout
    // (qore#9613): the code entered since the outer formatting began decides for the public format calls in them, as
    // for the rest of that formatting, and an outer decision that leaves out the host's values stays (fails closed).
    // Without the mark the calling code would decide, which differs from the outer formatting for code restricted
    // only by its parse options below it, and lets the host's code that sandboxed code called answer for itself
    QoreLoggerAppenderLocationViewHelper location_view_helper(nullptr);
    // optimistically create method argument list
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(event->objectRefSelf(), xsink);

    // an appender that the caller cannot change (shared with restricted code, or registered, for code of an
    // isolation domain) runs the code of its filters, its serialization and its event processing in update scopes
    // for the objects that the code changes (qore_logger_eval_for()); the event's message, whose parameters run code
    // that the caller gave (LoggerEventParameter), is rendered first, here, in the caller's context, so that no scope
    // runs code of the caller (qore#8245).  The message of a shared appender is rendered first for every caller, so
    // that it is rendered in the same place whoever logs.  The message is rendered also for an event that a filter
    // then denies
    if (qore_object_is_shared(self) || !qore_logger_caller_may_change(self)) {
        ReferenceHolder<QoreLoggerEvent> rev(xsink);
        QoreLoggerEvent* re = e;
        if (!re) {
            rev = event->tryGetReferencedPrivateData<QoreLoggerEvent>(CID_LOGGEREVENT, xsink);
            if (*xsink) {
                return false;
            }
            re = *rev;
        }
        if (re) {
            SimpleRefHolder<QoreStringNode> msg(re->getMessage(xsink));
            if (*xsink) {
                return false;
            }
        }
    }

    // an event that is logged while another thread opens the appender is logged once it is open
    waitForOpen();
    {
        // the filters run without the lock, as their code can change the appender or wait for a thread that does; a
        // change sets a new list (setFiltersLocked()), so the filters of this event are those that it started with
        ReferenceHolder<QoreListNode> event_filters(xsink);
        {
            QoreAutoRWReadLocker arl(lock);
            if (!active) {
                return false;
            }
            if (filters) {
                event_filters = filters->listRefSelf();
            }
        }

        if (event_filters) {
            assert(!*xsink);
            ConstListIterator i(*event_filters);
            QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
            while (i.next()) {
                QoreObject* filter = const_cast<QoreObject*>(i.getValue().get<QoreObject>());
                // a filter of the logger that keeps state in its members (ex: a counter) keeps it for every caller
                EvalMethodArgs ea{filter, nullptr, "eval", *args, true};
                ValueHolder v(qore_logger_eval_for(filter, eval_method, &ea, xsink), xsink);
                if (*xsink) {
                    return false;
                }
                assert(v->getType() == NT_INT);
                int64 d = v->getAsBigInt();
                if (d == DENY) {
                    return false;
                }
                if (d == ACCEPT) {
                    break;
                }
            }
            // the code of a filter can have closed the appender, which then drops the event
            QoreAutoRWReadLocker arl(lock);
            if (!active) {
                return false;
            }
        }
    }
    ValueHolder v(xsink);
    if (al) {
        ReferenceHolder<QoreLoggerEvent> ev(xsink);
        if (!e) {
            ev = event->tryGetReferencedPrivateData<QoreLoggerEvent>(CID_LOGGEREVENT, xsink);
            if (*xsink) {
                return false;
            }
            e = *ev;
        }
        if (e) {
            v = al->serializeImpl(xsink, event, e, true);
        } else {
            // if we get one non-matching event, we set al to nullptr
            QoreAutoRWWriteLocker arl(lock);
            al->deref(xsink);
            al = nullptr;
        }
    }
    if (!al) {
        // the builtin serializeImpl() of LoggerAppenderWithLayout, which no Qore code overrides: it is called with no
        // Qore code in between, so the layout's builtin formatting is the appender's own (qore#9613); al is not set
        // for an appender whose private data is set after its constructor ran setDirect()
        ReferenceHolder<QoreLoggerAppenderWithLayout> wl(xsink);
        ReferenceHolder<QoreLoggerEvent> ev(xsink);
        if (serializeImplMeth && serializeImplMeth->isBuiltin()
                && serializeImplMeth->getClass()->isEqual(*QC_LOGGERAPPENDERWITHLAYOUT)) {
            wl = self->tryGetReferencedPrivateData<QoreLoggerAppenderWithLayout>(CID_LOGGERAPPENDERWITHLAYOUT, xsink);
            if (*xsink) {
                return false;
            }
            if (wl && !e) {
                ev = event->tryGetReferencedPrivateData<QoreLoggerEvent>(CID_LOGGEREVENT, xsink);
                if (*xsink) {
                    return false;
                }
                e = *ev;
            }
        }
        QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
        // the appender's own serialization, which can keep state in its members, as its event processing can
        if (wl && e) {
            SerializeBuiltinArgs sa{*wl, event, e};
            v = qore_logger_eval_for(self, serialize_builtin, &sa, xsink);
        } else {
            EvalMethodArgs ea{self, serializeImplMeth, "serializeImpl", *args};
            v = qore_logger_eval_for(self, eval_method, &ea, xsink);
        }
    }
    if (*xsink || !v) {
        return false;
    }
    if (direct_push_event) {
        return pushEvent(xsink, EVENT_LOG, *v);
    } else {
        args = new QoreListNode(autoTypeInfo);
        args->push(EVENT_LOG, xsink);
        args->push(v.release(), xsink);
        QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
        // the appender's own pushEvent(), which keeps state in its members as its event processing can
        EvalMethodArgs ea{self, pushEventMeth, "pushEvent", *args};
        v = qore_logger_eval_for(self, eval_method, &ea, xsink);
        if (*xsink || !v) {
            return false;
        }
        return v->getAsBool();
    }
}

namespace {
//! The code that qore_logger_eval_for() runs in an update scope (qore#8245)
struct LoggerEvalArgs {
    q_logger_eval_t f;
    void* arg;
    //! set when the update runs: the scope was opened
    bool ran = false;
};

QoreValue logger_eval_in_scope(QoreObject* /* obj */, void* arg, ExceptionSink* xsink) {
    LoggerEvalArgs* a = static_cast<LoggerEvalArgs*>(arg);
    a->ran = true;
    return a->f(a->arg, xsink);
}

//! The arguments of the event processing of an appender (qore#8245)
struct ProcessEventArgs {
    QoreLoggerAppender* appender;
    int type;
    QoreValue params;
};

QoreValue process_event(void* arg, ExceptionSink* xsink) {
    ProcessEventArgs* a = static_cast<ProcessEventArgs*>(arg);
    a->appender->processEvent(a->type, a->params, xsink);
    return QoreValue();
}

}

bool qore_logger_caller_may_change(const QoreObject* obj) {
    // as a shared object (restricted code) and as a registered one (code of an isolation domain, qore#8245); a caller
    // that may change the object (trusted code, or code of a Program whose restrictions do not cover the object, such
    // as code with restricting parse options and no sandbox) needs no update scope: the object's code changes its
    // members with the caller's own rights, as it did before the object was shared, and an update scope, which runs
    // the code as the object's Program, would give it no right that it does not have
    ExceptionSink check_xsink;
    if (!qore_check_shared_object_change(obj, "process an event of", &check_xsink)
            && !qore_check_registered_object_change(obj, QRCK_DATA, nullptr, 0, "process an event of",
                &check_xsink)) {
        return true;
    }
    check_xsink.clear();
    return false;
}

QoreValue qore_logger_eval_for(QoreObject* obj, q_logger_eval_t f, void* arg, ExceptionSink* xsink) {
    // the object's state is read when its code runs, not when the event was posted: a logger can be published
    // between post() and the processing of the event (ex: by another thread), and the object's code then needs the
    // scope that the frozen object requires (review nit)
    if (obj && !qore_logger_caller_may_change(obj)) {
        LoggerEvalArgs args{f, arg};
        ExceptionSink scope_xsink;
        ValueHolder rv(qore_update_shared_object(obj, logger_eval_in_scope, &args, &scope_xsink), xsink);
        if (args.ran) {
            xsink->assimilate(scope_xsink);
            return rv.release();
        }
        // the scope was not opened (no update ran): the scope is refused with SHARED-OBJECT-ERROR (the object is
        // not shared but only registered, which code of an isolation domain cannot change (qore#8934); the object's
        // Program is restricted, or the object has none and the calling code cannot share objects; or the calling
        // code is code that restricted code called in another update scope, as when restricted code logs again from
        // code that the logging of an event ran), the object's Program is being deleted, or there was no memory for
        // it.  The refusal is not an error of the logging code, so it is not raised: the code runs without the scope,
        // as it did before the object was shared or registered, with the checks of the calling code, which refuse a
        // change of the object (the appenders that check their caller refuse the event with SHARED-OBJECT-ERROR, or
        // with SANDBOX-REGISTRATION-ERROR for code of an isolation domain, see dispatchEvent()); it fails closed
        printd(5, "qore_logger_eval_for() obj: %p (%s): no update scope, running with the caller's checks\n", obj,
            obj->getClassName());
        scope_xsink.clear();
    }
    return f(arg, xsink);
}

int qore_logger_check_change(const QoreObject* self, QoreRegisteredChangeKind kind, const QoreValue* values,
        size_t count, const char* what, ExceptionSink* xsink) {
    if (qore_check_shared_object_update(self, what, xsink)) {
        return -1;
    }
    return qore_check_registered_object_change(self, kind, values, count, what, xsink);
}

int qore_logger_check_appender_change(const QoreObject* self, const char* what, ExceptionSink* xsink) {
    return qore_logger_check_change(self, QRCK_DATA, nullptr, 0, what, xsink);
}

//! Processes an event that the appender accepted in post() or that its own code pushed, synchronously
/** An appender of a logger that every Program of the process shares (ex: the async I/O logger, qore#8245) is shared:
    restricted code that logs through the logger then cannot change it.  The appender's own code processes the event,
    and may keep state in its members (ex: a buffer of events), so for a caller that cannot change the appender it
    runs in an update scope for the appender: its code, in the appender's Program, changes the appender's members as
    for any caller.  The scope runs no code of the caller: post() renders the event's message, whose parameters run
    the caller's code, in the caller's context before the event gets here, and code in a restricted Program that the
    appender's code calls still acts for restricted code.  If no scope can be opened (the appender's Program is
    restricted, or the calling code is code that restricted code called in another update scope), the event is
    processed as before, as for any shared object.  Only the events that reach the appender through post() (and its
    own pushEvent()) are processed so: a call of the public processEvent() method is a change of the appender by its
    caller (see QC_LoggerAppender.qpp)
*/
void QoreLoggerAppender::dispatchEvent(int type, const QoreValue params, ExceptionSink* xsink) {
    ProcessEventArgs args{this, type, params};
    qore_logger_eval_for(self, process_event, &args, xsink).discard(xsink);
}

//! Processes the event to the physical target
void QoreLoggerAppender::processEvent(int type, const QoreValue params, ExceptionSink* xsink) {
    // the following call may return a lock holder object that will be released when the local variable goes
    // out of scope
    ReferenceHolder<QoreListNode> margs(new QoreListNode(autoTypeInfo), xsink);
    ValueHolder holder0(xsink);
    if (!direct_ensure_atomic_operations) {
        margs->push(type, xsink);
        QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
        holder0 = qore_logger_eval_method(self, ensureAtomicOperationsMeth, "ensureAtomicOperations", *margs, xsink);
        margs = new QoreListNode(autoTypeInfo);
    }
    margs->push(type, xsink);
    margs->push(params.refSelf(), xsink);
    QoreObjectContextHelper och(self, QC_LOGGERAPPENDER);
    qore_logger_eval_method(self, processEventImplMeth, "processEventImpl", *margs, xsink).discard(xsink);
}

void QoreLoggerAppender::derefIntern(ExceptionSink* xsink) {
    // the filters and the queue are referenced here only after the object is destroyed, see destructor()
    if (owns_refs) {
        if (filters) {
            filters->deref(xsink);
        }
        if (queue) {
            queue->deref(xsink);
        }
    }
    if (qqueue) {
        qqueue->deref(xsink);
    }
    if (al) {
        al->deref(xsink);
    }
}

void QoreLoggerAppender::setupMethods() {
    const QoreClass* cls = self->getClass();
    serializeImplMeth = qore_logger_find_method(*cls, "serializeImpl");
    pushEventMeth = qore_logger_find_method(*cls, "pushEvent");
    ensureAtomicOperationsMeth = qore_logger_find_method(*cls, "ensureAtomicOperations");
    processEventImplMeth = qore_logger_find_method(*cls, "processEventImpl");
}

QoreListNode* QoreLoggerAppender::getValuesForCheck() {
    // the filters, queue and layout are the internal members too, which the check also walks (qore#7848)
    try {
#ifdef DEBUG
        if (dbg_values_busy.busy()) {
            return nullptr;
        }
#endif
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        // the lock of the fields that are read, which no thread holds for long: the setters' lock, which can be held
        // while Qore code runs, is not taken, so that the values are read whatever that code does (qore#8061)
        AutoLocker al(values_m);
        if (filters) {
            rv->push(filters->refSelf(), nullptr);
        }
        if (queue) {
            rv->push(queue->objectRefSelf(), nullptr);
        }
        addValuesForCheckLocked(**rv);
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_logger_appender_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLoggerAppender*>(pd)->getValuesForCheck();
}
