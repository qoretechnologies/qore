/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerAppender.h LoggerAppender class definition */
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

#ifndef _QORE_MODULE_LOGGER_LOGGERAPPENDER_H

#define _QORE_MODULE_LOGGER_LOGGERAPPENDER_H

#include "qore_logger.h"
#include "QoreLoggerEvent.h"

#include <atomic>

class QoreLoggerStoreMark;
class QoreLoggerAppenderQueue;

//! open event
constexpr int EVENT_OPEN = 1;
//! logging event
constexpr int EVENT_LOG = 2;
//! close event
constexpr int EVENT_CLOSE = 3;

// forward references
class QoreLoggerAppenderQueue;
class QoreLoggerAppenderWithLayout;
struct QoreLoggerAppenderCopyState;

//! Checks if the calling code can copy an appender
/** A copy writes where the original does, so code that cannot change the original (one that is shared or that a
    process-wide registration accepted) cannot copy it

    @return 0 if the appender can be copied, -1 if an exception was raised
*/
DLLLOCAL int qore_logger_check_appender_copy(const QoreObject* old, ExceptionSink* xsink);

class QoreLoggerAppender : public AbstractPrivateData, public AbstractDestructorPrivateData {
public:
    DLLLOCAL QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self);

    DLLLOCAL QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self, const QoreStringNode* n);

    //! Creates the private data of a copy of an appender: closed, with the name of the original
    /** @param self the copy, which already has the members of the original

        The filters, the queue and the layout are set with copyState()
    */
    DLLLOCAL QoreLoggerAppender(ExceptionSink* xsink, QoreObject* self, const QoreLoggerAppender& old);

    //! Gives a copy the filters, the queue and the layout of the original
    /** They are read in one locked section of the original, and also written to the internal members of the copy, whose
        values were copied before, when another thread could change the original in between

        @param old the original
        @param state gets the state of the original; it holds references to what the members of the copy hold, and the
        caller keeps it until the copy has its private data
        @param xsink for exceptions

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int copyState(QoreLoggerAppender& old, QoreLoggerAppenderCopyState& state, ExceptionSink* xsink);

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            derefIntern(xsink);
            delete this;
        }
    }

    //! Returns the appender name
    DLLLOCAL QoreStringNode* getName() const;

    //! Sets the appender queue
    DLLLOCAL void setQueue(ExceptionSink* xsink, const QoreObject* queue,
            ReferenceHolder<QoreLoggerAppenderQueue>& holder);

    //! Returns async queue or @ref nothing when events are processed synchronously
    DLLLOCAL QoreObject* getQueue();

    //! Opens logging resources
    /** Waits for a close() that is still running in another thread; does nothing in the thread that runs it.  The open
        event is processed without \c lock
    */
    DLLLOCAL void open(ExceptionSink* xsink);

    //! Releases any resources allocated by the appender and closes it
    /** The appender accepts no more events from the start of the call on.  The close event is processed without
        \c lock: it can wait for a thread that logs to the appender.  Does nothing if another call closes the appender
        already, as the code for which that call waits can close it as well
    */
    DLLLOCAL void close(ExceptionSink* xsink);

    //! Returns @ref True if the appender is open and therefore active
    DLLLOCAL bool isOpen() const;

    //! Adds a filter to the chain
    DLLLOCAL void addFilter(ExceptionSink* xsink, const QoreObject* filter, bool top = false);

    //! Removes the given filter from the filter chain
    DLLLOCAL void removeFilter(ExceptionSink* xsink, const QoreObject* filter);

    //! Clears the filter chain by removing all filters
    DLLLOCAL void removeAllFilters(ExceptionSink* xsink);

    //! Returns a snapshot of the current filter chain as a list
    DLLLOCAL QoreListNode* getFilters();

    //! Pushes the given event on the queue or calls @ref processEvent() in case of synchronous processing
    DLLLOCAL bool pushEvent(ExceptionSink* xsink, int64 type, QoreValue params = QoreValue());

    //! Posts the given event to the output queue
    bool post(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e = nullptr);

    //! Processes the event to the physical target: the appender's ensureAtomicOperations() and processEventImpl()
    DLLLOCAL void processEvent(int type, const QoreValue params, ExceptionSink* xsink);

    //! Processes an event that the appender accepted (post(), pushEvent()) synchronously: processEvent() in an update
    //! scope for the appender if it is shared and the caller cannot change it (qore#8245)
    DLLLOCAL void dispatchEvent(int type, const QoreValue params, ExceptionSink* xsink);

    //! Called when the appender object is destroyed; takes over the references to the objects it uses
    /** While the appender object exists, the references to its filters, queue and layout are held by its internal
        members, where the garbage collector can follow them; the members are released with the object, but the
        private data can be referenced longer (by a Logger) and keeps using them
    */
    DLLLOCAL void destructor(ExceptionSink* xsink);

    //! Does the same for an object that is deleted without its destructor (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }

    //! Returns the Qore values that the private data holds, for the value-aware registration checks (qore#7848)
    /** Takes the lock of the fields that it reads (values_m), which no thread holds for long, and not the lock of the
        setters, which can be held while Qore code runs: the values are read whatever that code does (qore#8061)

        @return a new list of the values (referenced), or nullptr if it cannot be made (no memory)
    */
    DLLLOCAL QoreListNode* getValuesForCheck();

protected:
    //! The owning object
    QoreObject* self;
    //! Method objects for faster calls
    const QoreMethod* serializeImplMeth = nullptr,
        * pushEventMeth = nullptr,
        * ensureAtomicOperationsMeth = nullptr,
        * processEventImplMeth = nullptr;

    //! Is pushEvent() native?
    bool direct_push_event;

    //! Is ensureAtomicOperations() native?
    bool direct_ensure_atomic_operations;

    // Read-write lock
    QoreRWLock lock;

    //! The lock of the fields that the visitor of the registration walks reads: \c filters, \c queue and the layout
    //! of a subclass (qore#8061)
    /** Innermost: a setter, which holds \c lock, takes it only to change those fields, after it wrote the internal
        member that holds the new value (which marks the value if the appender is registered); it calls no Qore code,
        frees nothing that runs code, takes no other lock and raises no exception with it held.  getValuesForCheck()
        takes it alone, so it waits only for such a change
    */
    mutable QoreThreadLock values_m;

#ifdef DEBUG
public:
    //! Makes getValuesForCheck() say that the values cannot be read now (tests, qore#8061)
    QoreLoggerDbgValuesBusy dbg_values_busy;

    //! Runs \a code with the lock that the setters take held for writing; the visitor of the registration walks does
    //! not wait for it (tests, qore#7882, qore#8061)
    DLLLOCAL void dbgWithLock(const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
        QoreAutoRWWriteLocker awl(lock);
        code->execValue(nullptr, xsink).discard(xsink);
    }

    //! Returns true if the lock that the setters take is free now: the current thread does not hold it, nor does
    //! another (tests: the code that a marking walk runs, qore#7882)
    DLLLOCAL bool dbgLockFree() {
        if (lock.trywrlock()) {
            return false;
        }
        lock.unlock();
        return true;
    }
protected:
#endif

    // The appender's name
    SimpleRefHolder<QoreStringNode> name;

    //! An inactive appender won't accept any logging request; changed with \c lock held
    std::atomic<bool> active{false};

    //! What open() or close() is doing now
    enum class Change { NONE, OPEN, CLOSE };

    //! The lock of \c change and \c change_tid; taken before \c lock, and not held while events are processed
    QoreThreadLock change_m;
    QoreCondition change_cond;
    //! read with \c change_m or \c lock held, changed with both held, except at the end of open() and close()
    std::atomic<Change> change{Change::NONE};
    //! The thread that runs open() or close()
    int change_tid = 0;

    //! Marks the start of open() or close()
    /** @return true if the caller makes the change, and calls endChange() then; false if there is nothing to do
    */
    DLLLOCAL bool startChange(Change c);
    DLLLOCAL void endChange();

    //! Waits until an open() that another thread runs has ended, so that an event logged meanwhile is not dropped
    /** Called without \c lock held
    */
    DLLLOCAL void waitForOpen();

    //! Filter chain; referenced by the filters internal member, or here after the object is destroyed (owns_refs);
    //! changed only with values_m held (qore#8061)
    QoreLoggerVisitedField<QoreListNode*> filters;

    //! Async queue (LoggerAppenderQueue object); referenced by the q internal member, or here after the object is
    //! destroyed (owns_refs); changed only with values_m held (qore#8061)
    QoreLoggerVisitedField<QoreObject*> queue;

    //! True if the references to filters, queue and layout are held by the private data
    bool owns_refs = false;

    //! References the state that a copy takes over; called with the lock held
    DLLLOCAL virtual void getCopyStateLocked(QoreLoggerAppenderCopyState& state) const;

    //! Sets the state in a copy, which no other thread can use yet; returns -1 if an exception was raised
    DLLLOCAL virtual int setCopyState(QoreLoggerAppenderCopyState& state, ExceptionSink* xsink);

    //! Takes over the references held by the internal members of the subclasses; called with the lock held
    DLLLOCAL virtual void takeRefsLocked() {
    }

    //! Adds the Qore values that a subclass's private data holds to the list; called with values_m held (qore#7848,
    //! qore#8061)
    DLLLOCAL virtual void addValuesForCheckLocked(QoreListNode& l) const {
    }

    //! Sets the filters internal member to the given list and points to it; called with the lock held
    /** The member is written first: a write that is refused (a shared or registered object changed by restricted
        code, or a deleted object) releases the list and leaves the appender as it was (qore#7882, qore#7950); the
        list that the member held is kept in \a displaced, so that the write releases nothing that runs code (the
        destructor of a filter), and the caller releases it after the lock

        @return 0 if the filters were set, -1 if an exception was raised
    */
    DLLLOCAL int setFiltersLocked(ExceptionSink* xsink, QoreListNode* l, ReferenceHolder<QoreListNode>& displaced);

    //! Sets the queue; called with the lock held, once the queue was marked (qore#7882); the queue object that the
    //! member held is kept in \a displaced, which the caller releases after the lock (qore#7950)
    DLLLOCAL void setQueueLocked(ExceptionSink* xsink, const QoreObject* queue,
            ReferenceHolder<QoreLoggerAppenderQueue>& holder, ReferenceHolder<QoreObject>& displaced);

    //! Adds the filter; called with the lock held, once the new filter list was marked (qore#7882); the list that
    //! the member held is kept in \a displaced, which the caller releases after the lock (qore#7950)
    DLLLOCAL void addFilterLocked(ExceptionSink* xsink, const QoreObject* filter, ReferenceHolder<QoreObject>& filt,
            bool top, ReferenceHolder<QoreListNode>& displaced);

    //! Returns true if the filter is in the filter list now
    DLLLOCAL bool hasFilter(const QoreObject* filter);

    //! Marks the filters that the filters internal member holds now with \a sm, before the lock is taken: a change
    //! of the list stores them again (qore#7882)
    DLLLOCAL int markFilters(QoreLoggerStoreMark& sm, ExceptionSink* xsink);
    QoreLoggerAppenderQueue* qqueue = nullptr;

    // Native implementation for the serializeImpl() call
    QoreLoggerAppenderWithLayout* al = nullptr;

    //! Set direct flags
    DLLLOCAL void setDirect(ExceptionSink* xsink);

    // Pushes data on the queue
    DLLLOCAL bool pushQueueLocked(ExceptionSink* xsink, int64 type, const QoreValue params);

    DLLLOCAL virtual void derefIntern(ExceptionSink* xsink);

    //! Setup methods
    DLLLOCAL void setupMethods();
};

//! the private data visitor of the LoggerAppender classes (qore#7848)
DLLLOCAL QoreListNode* qore_logger_appender_check_values(AbstractPrivateData* pd);

//! Refuses the calling code a change of an appender by a builtin method that the appender's own code also calls
/** For the primitives that process an event or hand out what the appender writes to (processEvent(),
    processEventImpl() of the builtin appenders, getFile()): a shared appender (one of a published logger) is changed
    by no restricted code, except by the appender's own code in the update scope in which it processes an event that
    it accepted (QoreLoggerAppender::dispatchEvent()); an appender that a process-wide registration accepted is checked
    as for any data change of it (qore#8245)

    @param self the appender
    @param what what is changed, phrased for an object (ex: \c "process an event of")
    @param xsink for the exception

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_logger_check_appender_change(const QoreObject* self, const char* what, ExceptionSink* xsink);

//! Returns true if the calling code may change \a obj itself (ex: the host's code): it needs no update scope
/** The code may change it as a shared object (code that is not restricted) and as one that a process-wide
    registration accepted (code of no isolation domain); true for an object that is neither
*/
DLLLOCAL bool qore_logger_caller_may_change(const QoreObject* obj);

//! The code that qore_logger_eval_for() runs
typedef QoreValue (*q_logger_eval_t)(void* arg, ExceptionSink* xsink);

//! Runs code of the logger module that changes \a obj for the calling code
/** \a obj is a filter, a layout or an appender of the logger, whose own code runs: for a caller that cannot change
    the object (restricted code that logs through a published logger, whose objects every Program shares, or code of an
    isolation domain, for an object that a process-wide registration accepted), the code runs in an update scope for
    the object, so that the object's code keeps its state in its members, and writes to what it holds, as for any
    caller (a filter that counts the events, a layout or an appender that buffers them, a file appender).  The scope
    runs no code of the caller: post() renders the event's message, whose parameters run code that the caller gave,
    before it runs the filters, for an appender that is shared or that the caller cannot change when the event is
    posted (an appender of a logger that is published while the event is posted can render the message in the scope:
    the caller's code then acts for the caller there and changes nothing); code of a restricted Program that the
    object's code calls still acts for restricted code, and the object's code changes nothing once such code ran.  If
    no scope can be opened, the code runs without one, as for any shared object (qore#8245)

    @param obj the object that the code changes
    @param f the code
    @param arg the argument of \a f
    @param xsink for the exceptions of \a f

    @return the value of \a f
*/
DLLLOCAL QoreValue qore_logger_eval_for(QoreObject* obj, q_logger_eval_t f, void* arg, ExceptionSink* xsink);

#endif
