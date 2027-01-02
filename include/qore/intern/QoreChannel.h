/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreChannel.h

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

#ifndef _QORE_INTERN_QORECHANNEL_H
#define _QORE_INTERN_QORECHANNEL_H

#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/HttpClientProgress.h"
#include "qore/intern/QoreConsumeHook.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/qore_thread_intern.h"
#include <qore/Qore.h>
#include <qore/QoreCondition.h>
#include <qore/QoreReferenceCounter.h>
#include <qore/AbstractPrivateData.h>

#include <atomic>
#include <deque>
#include <optional>
#include <vector>

class QoreStoredValueCheck;

//! Returns the number of the process among those that fork() made of each other; see QoreForkHandlers.h
DLLLOCAL unsigned qore_fork_get_generation();

//! Heap-allocated, refcounted waiter for channel_select deterministic wakeup
/** channel_select creates one SelectWaiter, registers it with all channels.
    Channel operations copy the pointer (bumping refcount), release channel lock,
    then signal under the waiter's own lock.  Refcounting prevents use-after-free
    when channel_select returns while in-flight notifications hold pointers.

    In a child process created with fork(), the lock of an inherited waiter can be held by a thread that does not exist
    there: channels drop such a waiter without touching it, and a call that is in progress makes a new one.
*/
struct SelectWaiter : public QoreReferenceCounter {
    QoreThreadLock lock;
    QoreCondition cond;
    bool notified = false;
    const unsigned fork_generation = qore_fork_get_generation();

    //! Returns true if a process that this one descends from made the waiter
    bool isInherited() const {
        return fork_generation != qore_fork_get_generation();
    }

    void ref() { ROreference(); }
    void deref() {
        if (ROdereference()) {
            delete this;
        }
    }
};

//! RAII helper that collects SelectWaiter pointers and notifies them on destruction
/** Declared before AutoLocker in channel methods so it destructs *after* the
    channel lock is released, ensuring notifications fire outside the channel lock.
*/
class WaiterNotifyHelper {
    std::vector<SelectWaiter*> waiters;

public:
    ~WaiterNotifyHelper() {
        flush();
    }

    //! Fire notifications immediately and clear the list
    void flush() {
        for (auto* w : waiters) {
            {
                AutoLocker al(&w->lock);
                w->notified = true;
                w->cond.broadcast();
            }
            w->deref();
        }
        waiters.clear();
    }

    //! Copy all registered external waiters (bumps refcount on each)
    void addAll(const std::vector<SelectWaiter*>& external_waiters) {
        for (auto* w : external_waiters) {
            w->ref();
            waiters.push_back(w);
        }
    }
};

//! A typed channel for inter-thread communication with close semantics
/** In a child process created with fork(), the first use of a channel makes it one of the new process (see enter()).
*/
class QoreChannel : public AbstractPrivateData, public AbstractDestructorPrivateData {
public:
    DLLLOCAL QoreChannel(int cap) : cap(cap), closed(false), deleted(false),
        send_waiting(0), recv_waiting(0) {
        // For unbuffered (cap=0): we use a single-slot handoff mechanism
        if (cap == 0) {
            unbuffered_has_value = false;
        }
    }

    //! Sends a value into the channel
    /** An unbuffered channel hands the value over: the call returns when a receiver has taken it.  A call that ends
        before that (a timeout or an interrupt) takes its value back, so that no receiver gets it.

        @param val the value to send; the channel takes the reference in every case
        @param timeout_ms timeout in milliseconds for the whole call; 0 = infinite
        @param xsink exception sink
        @param check the check of the value for a caller that has the object of the channel (see
        QoreStoredValueCheck); nullptr for a value that the library sends
        @return 0 on success, -1 on error/timeout
    */
    DLLLOCAL int send(QoreValue val, int64 timeout_ms, ExceptionSink* xsink,
            QoreStoredValueCheck* check = nullptr) {
        SendResult rc = cap
            ? sendBuffered(val, timeout_ms, xsink, check)
            : sendUnbuffered(val, timeout_ms, xsink, check);
        if (rc == SendResult::NotSent) {
            // released here, after the lock
            val.discard(xsink);
        }
        return rc == SendResult::Sent ? 0 : -1;
    }

    //! Receives a value from the channel
    /** @param timeout_ms timeout in milliseconds; 0 = infinite; not used if \a pw is given
        @param xsink exception sink
        @param timed_out set to true on timeout
        @param has_value set to true if a value was actually received (distinguishes NOTHING value from closed+drained)
        @param pw if not nullptr, the wait for data of the response of an HTTP request, which has a limit of its own
        @return the received value, or NOTHING if channel is closed and drained
    */
    DLLLOCAL QoreValue recv(int64 timeout_ms, ExceptionSink* xsink, bool& timed_out, bool& has_value,
            HttpClientProgressWait* pw = nullptr) {
        timed_out = false;
        has_value = false;

        // reports the value taken to the consume hook after the lock is released
        QoreConsumeNotifier cn;
        WaiterNotifyHelper wnh;
        Locker al(*this);

        int rc = pw ? waitForHttpDataLocked(*pw, xsink) : waitForValueLocked(timeout_ms, xsink);
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            passOnReadableLocked();
            return QoreValue();
        }
        if (deleted) {
            xsink->raiseException("CHANNEL-ERROR", "Channel has been deleted in another thread");
            return QoreValue();
        }
        if (lostLocked()) {
            raiseLost(xsink);
            return QoreValue();
        }
        if (!hasValueLocked()) {
            // the timeout, or the channel is closed with no value available
            timed_out = rc == QORE_COND_RESULT_TIMEOUT;
            return QoreValue();
        }

        QoreValue rv;
        if (cap == 0) {
            rv = takeUnbufferedLocked();
        } else {
            rv = buffer->front();
            buffer->pop_front();
            syncChargeLocked();
            send_cond.signal();
        }
        has_value = true;
        if (consume_hook) {
            cn.set(consume_hook, consume_hook->measure(rv));
        }
        wnh.addAll(external_waiters);
        return rv;
    }

    //! Non-blocking send of a value that the library sends
    DLLLOCAL bool trySend(QoreValue val) {
        qore_sb_adopt_put(sb_owner.get(), val);
        return trySend(val, nullptr, nullptr);
    }

    //! Non-blocking send
    /** @param val the value
        @param check the check of the value; see send()
        @param xsink exception sink for the check

        @return true if the channel took the value; if not, the caller still has it, and an exception was raised if it
        was refused
    */
    DLLLOCAL bool trySend(QoreValue val, QoreStoredValueCheck* check, ExceptionSink* xsink) {
        WaiterNotifyHelper wnh;
        Locker sl(*this);
        if (runCheckLocked(sl, check, xsink) < 0) {
            return false;
        }
        if (closed || deleted) {
            return false;
        }
        if (cap == 0) {
            // Unbuffered: can only send if a receiver is waiting and slot is empty
            if (!unbuffered_has_value && recv_waiting > 0) {
                storeUnbufferedLocked(val);
                wnh.addAll(external_waiters);
                return true;
            }
            return false;
        }
        if (cap > 0 && (int)buffer->size() >= cap) {
            return false;
        }
        buffer->push_back(val);
        syncChargeLocked();
        recv_cond.signal();
        wnh.addAll(external_waiters);
        return true;
    }

    //! Non-blocking receive
    /** @param has_value set to true if a value was received
        @return the value or NOTHING
    */
    DLLLOCAL QoreValue tryRecv(bool& has_value) {
        // reports the value taken to the consume hook after the lock is released
        QoreConsumeNotifier cn;
        WaiterNotifyHelper wnh;
        Locker al(*this);
        has_value = false;
        if (cap == 0) {
            if (unbuffered_has_value) {
                QoreValue rv = takeUnbufferedLocked();
                if (consume_hook) {
                    cn.set(consume_hook, consume_hook->measure(rv));
                }
                wnh.addAll(external_waiters);
                has_value = true;
                return rv;
            }
            return QoreValue();
        }
        if (!hasValueLocked()) {
            return QoreValue();
        }
        has_value = true;
        QoreValue rv = buffer->front();
        buffer->pop_front();
        syncChargeLocked();
        if (consume_hook) {
            cn.set(consume_hook, consume_hook->measure(rv));
        }
        send_cond.signal();
        wnh.addAll(external_waiters);
        return rv;
    }

    //! Sets the hook that is told about the values taken from the channel, and those dropped with it
    /** See QoreConsumeHook for the lock order.  Values already in the channel are reported when they are taken.
    */
    DLLLOCAL void setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
        Locker al(*this);
        consume_hook = std::move(hook);
    }

    //! Non-blocking send of the error that ends the stream, and close, under the channel's lock
    /** A receiver that gets the value finds the channel closed (qore#8675); the value is given as trySend() gives
        it, and the channel is closed whether or not it could be.

        The channel keeps a reference to the error, also if it could not be sent, for the other receivers, which find
        the channel closed without a value (see refFailure(); qore#9828).  It is not kept if the channel was closed
        before: the stream had ended for its receivers then, and the error is a consequence of that, such as that of
        a connection closed after a 101 response or after giveUp().

        @return true if the value was sent; the caller keeps its reference otherwise
    */
    DLLLOCAL bool trySendAndClose(QoreValue val) {
        qore_sb_adopt_put(sb_owner.get(), val);
        WaiterNotifyHelper wnh;
        Locker al(*this);
        bool sent = false;
        if (!closed && !deleted) {
            if (cap == 0) {
                if (!unbuffered_has_value && recv_waiting > 0) {
                    storeUnbufferedLocked(val);
                    sent = true;
                }
            } else if (cap < 0 || (int)buffer->size() < cap) {
                buffer->push_back(val);
                syncChargeLocked();
                sent = true;
            }
        }
        if (!closed) {
            failure = val.refSelf();
        }
        closed = true;
        send_cond.broadcast();
        recv_cond.broadcast();
        wnh.addAll(external_waiters);
        return sent;
    }

    //! Closes the channel
    DLLLOCAL void close() {
        WaiterNotifyHelper wnh;
        Locker al(*this);
        closed = true;
        send_cond.broadcast();
        recv_cond.broadcast();
        wnh.addAll(external_waiters);
    }

    //! Closes the channel of a response that is given up by its receiver (qore#9828)
    /** The channel is marked in the same locked section as it is closed, so that a receiver that finds it closed finds
        the mark too.  The values in the channel stay there, as with close().
    */
    DLLLOCAL void giveUp() {
        WaiterNotifyHelper wnh;
        Locker al(*this);
        given_up = true;
        if (!closed) {
            cut = true;
            closed = true;
        }
        send_cond.broadcast();
        recv_cond.broadcast();
        wnh.addAll(external_waiters);
    }

    //! Returns true if giveUp() was called, also if the sender had closed the channel before, or if fork() did it
    DLLLOCAL bool isGivenUp() const {
        Locker al(*this);
        return given_up;
    }

    //! Returns true if giveUp() or an error closed the channel, so that its values can end before the response
    DLLLOCAL bool isCut() const {
        Locker al(*this);
        return cut || !failure.isNothing();
    }

    //! Returns the error that closed the channel, or nullptr; the caller owns the reference returned
    DLLLOCAL QoreHashNode* refFailure() const {
        Locker al(*this);
        return failure.getType() == NT_HASH ? failure.get<const QoreHashNode>()->hashRefSelf() : nullptr;
    }

    DLLLOCAL bool isClosed() const {
        Locker al(*this);
        return closed;
    }

    DLLLOCAL int size() const {
        Locker al(*this);
        if (cap == 0) {
            return unbuffered_has_value ? 1 : 0;
        }
        return buffer ? (int)buffer->size() : 0;
    }

    DLLLOCAL int capacity() const {
        return cap;
    }

    //! Waits for the channel to become non-empty or closed.
    //! Non-destructive — does not consume any value.
    /** @param timeout_ms wait budget; @c 0 = non-blocking check,
        negative = wait forever, positive = wait up to the given number
        of milliseconds
        @param xsink exception sink (for deletion/interrupt detection)

        @return @c true if the channel has at least one buffered value or
            is closed; @c false if no readable state is available before
            the timeout expires, in non-blocking mode, or on interrupt.
            Callers typically follow up with @ref tryRecv or @ref recv
            to fetch the value.
    */
    DLLLOCAL bool waitReadable(int64 timeout_ms, ExceptionSink* xsink) {
        Locker al(*this);

        // Non-blocking check: inspect channel state without touching
        // the condition variable.  This is the correct async-friendly
        // path for isDataAvailable(0) — no poll, no wait.
        if (timeout_ms == 0) {
            return hasValueLocked() || closed || deleted;
        }

        // timeout_ms < 0  → wait indefinitely
        // timeout_ms > 0  → wait up to timeout_ms milliseconds
        if (hasValueLocked() || closed || deleted) {
            return true;
        }
        int rc = waitForValueLocked(timeout_ms, xsink);
        // this wait takes no value
        passOnReadableLocked();
        return rc != QORE_COND_RESULT_INTERRUPTED && (hasValueLocked() || closed || deleted);
    }

    DLLLOCAL bool empty() const {
        Locker al(*this);
        return !hasValueLocked();
    }

    //! Does the same for an object whose destructor is not run (its constructor or its \c copy() failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }

    //! Called from destructor
    DLLLOCAL void destructor(ExceptionSink* xsink) {
        // released last, after the lock and when every waiter is told: the destructor of a value can wait for a thread
        // that uses the channel
        ValueRelease values(xsink);
        // reports the values dropped with the channel to the consume hook after the lock is released
        QoreConsumeNotifier cn;
        WaiterNotifyHelper wnh;
        Locker al(*this);
        // a second call finds nothing left to do
        if (deleted) {
            return;
        }
        if (int blocked = send_waiting + recv_waiting + (handoff_waiting ? 1 : 0)) {
            xsink->raiseException("CHANNEL-ERROR", "Channel deleted while %d thread%s blocked on it", blocked,
                blocked == 1 ? " is" : "s are");
        }
        deleted = true;
        closed = true;
        send_cond.broadcast();
        recv_cond.broadcast();
        wnh.addAll(external_waiters);

        // take the values left; they are reported to the consume hook as consumed
        if (!lostLocked()) {
            values.take(*buffer);
            syncChargeLocked();
        }
        if (unbuffered_has_value) {
            values.add(unbuffered_value);
            unbuffered_value = QoreValue();
            unbuffered_has_value = false;
        }
        if (consume_hook) {
            if (size_t dropped = values.measure(*consume_hook)) {
                cn.set(consume_hook, dropped);
            }
        }
    }

    //! Register an external waiter (for channel_select)
    DLLLOCAL void registerExternalWaiter(SelectWaiter* w) {
        w->ref();  // bump refcount for the channel's copy
        Locker al(*this);
        external_waiters.push_back(w);
    }

    //! Deregister an external waiter
    /** It is not registered any more if the channel was made one of a new process meanwhile (see renew()): a call of
        channel_select() releases channels and values, and so can run code that calls fork()
    */
    DLLLOCAL void deregisterExternalWaiter(SelectWaiter* w) {
        {
            Locker al(*this);
            for (auto it = external_waiters.begin(); it != external_waiters.end(); ++it) {
                if (*it == w) {
                    external_waiters.erase(it);
                    break;
                }
            }
        }
        w->deref();
    }

    //! Returns the per-stream send/recv phase state shared between ChannelAction and channel waiters
    DLLLOCAL HttpClientRequestPhaseState* getPhaseState() {
        return &phase_state;
    }

    //! Returns the per-stream exact-once recv-warning flag shared between ChannelAction and channel waiters
    DLLLOCAL std::atomic<bool>* getRecvWarningFlag() {
        return &phase_state.recv_warn_emitted;
    }

    //! Records the start of the HTTP request send phase for this channel's stream
    /** Called before the request is submitted, and so before another thread has the channel */
    DLLLOCAL void markSendStart(int64 ts) {
        if (!http_progress) {
            http_progress = std::make_shared<HttpClientProgress>();
        }
        phase_state.markSendStart(ts);
    }

    //! Returns the record of the data of the HTTP request whose response the channel delivers, if it is one
    DLLLOCAL const std::shared_ptr<HttpClientProgress>& getHttpProgress() const {
        return http_progress;
    }

    //! Adds a new reference to each value sent and not yet received to \a values (qore#9732)
    /** The consume hook holds no Qore value

        @return 0 if all values were given, -1 if they cannot be read now
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const;

protected:
    DLLLOCAL virtual ~QoreChannel() {
        // Drain any remaining buffered values to prevent leaks.
        // Values can be left in the buffer when the channel is closed
        // before all values are consumed (e.g., error paths, timeouts).
        ExceptionSink xsink;
        // also the last reference can be the first use of the channel in a child of fork()
        enter();
        // the values dropped with the channel are reported to the consume hook as consumed
        size_t dropped = 0;
        if (!lostLocked()) {
            for (auto& v : *buffer) {
                if (consume_hook) {
                    dropped += consume_hook->measure(v);
                }
                v.discard(&xsink);
            }
            buffer->clear();
        }
        sb.release();
        if (cap == 0 && unbuffered_has_value) {
            if (consume_hook) {
                dropped += consume_hook->measure(unbuffered_value);
            }
            unbuffered_value.discard(&xsink);
            unbuffered_has_value = false;
        }
        failure.discard(&xsink);
        if (dropped) {
            consume_hook->consumed(dropped);
        }
    }

private:
    //! Makes the channel one of this process; called before each time that the lock is taken (see Locker)
    /** In a child process created with fork(), a thread of the parent that held the lock at the moment of fork() does not
        exist, so the lock would never be free.  No thread of this process can hold it before the first one comes here
    */
    DLLLOCAL void enter() const {
        if (process_generation.load(std::memory_order_acquire) != qore_fork_get_generation()) [[unlikely]] {
            const_cast<QoreChannel*>(this)->renew();
        }
    }

    //! The first use of the channel in a child process created with fork(): drops the threads that waited for it
    /** If a thread of the parent held the lock, the channel can be half changed.  It is then given up without being
        read: its values are not released, and it is closed for good (see lostLocked()).  Never throws
    */
    DLLLOCAL void renew() noexcept;

    //! Holds the channel's lock, which the channel takes only in this way or by getValuesForCheck()
    /** The wait for the data of an HTTP response gets the lock held, and takes it again itself: HttpClientProgressWait
        in the waiting thread, and HttpClientReadPassWaiter::done() in the I/O thread of the connection.  Neither calls
        enter(): the thread that waits took the lock with this class before
    */
    class Locker : public SafeLocker {
    public:
        DLLLOCAL explicit Locker(const QoreChannel& c) : SafeLocker(prepare(c)) {
        }

    private:
        DLLLOCAL static QoreThreadLock* prepare(const QoreChannel& c) {
            c.enter();
            return &c.lck;
        }
    };

    //! Returns true if the process was forked while a thread was using the channel; called with the lock held
    /** The channel is closed then, and has no value
    */
    DLLLOCAL bool lostLocked() const {
        return !buffer;
    }

    //! Raises the exception of a channel that was given up in a child process
    DLLLOCAL static void raiseLost(ExceptionSink* xsink) {
        xsink->raiseException("CHANNEL-ERROR", "the Channel cannot be used: the process was forked while a thread was "
            "using the channel; create a new Channel in the child process");
    }

    //! Raises the exception of a send to a closed channel; called with the lock held
    DLLLOCAL void raiseClosedLocked(ExceptionSink* xsink) const {
        if (lostLocked()) {
            raiseLost(xsink);
        } else {
            xsink->raiseException("CHANNEL-CLOSED", "cannot send on a closed channel");
        }
    }

    //! Values taken from the channel, which are released when it is destroyed; declared before the lock
    class ValueRelease {
    public:
        DLLLOCAL explicit ValueRelease(ExceptionSink* xsink) : xsink(xsink) {
        }

        DLLLOCAL ValueRelease(const ValueRelease&) = delete;
        DLLLOCAL ValueRelease& operator=(const ValueRelease&) = delete;

        DLLLOCAL ~ValueRelease() {
            for (auto& v : values) {
                v.discard(xsink);
            }
        }

        //! Takes all values of the buffer; does not allocate memory
        DLLLOCAL void take(std::deque<QoreValue>& buffer) {
            assert(values.empty());
            values.swap(buffer);
        }

        //! Adds a value, whose reference is taken
        DLLLOCAL void add(QoreValue v) {
            values.push_back(v);
        }

        //! Returns the size of the values for the hook
        DLLLOCAL size_t measure(QoreConsumeHook& hook) const {
            size_t rv = 0;
            for (auto& v : values) {
                rv += hook.measure(v);
            }
            return rv;
        }

    private:
        ExceptionSink* xsink;
        std::deque<QoreValue> values;
    };

    //! What became of the value of a send
    enum class SendResult {
        Sent,       //!< the channel or a receiver has it
        NotSent,    //!< an exception was raised, and the caller still has it
        Dropped,    //!< an exception was raised, and the channel released it
    };

    //! Returns the timeout of the next wait of a call: -1 for none, 0 if its time has passed
    /** @param deadline the deadline of the whole call, set with its first wait: a call that does not wait does not
        read the clock
        @param timeout_ms the timeout of the call; none if it is not positive
    */
    DLLLOCAL static int64 nextWaitMs(std::optional<QoreWaitDeadline>& deadline, int64 timeout_ms) {
        if (!deadline) {
            deadline.emplace(timeout_ms);
        }
        return deadline->active() ? deadline->remainingMs() : -1;
    }

    //! Returns true if a sender can store its value; called with the lock held
    DLLLOCAL bool hasRoomLocked() const {
        assert(!lostLocked());
        return cap ? cap < 0 || (int)buffer->size() < cap : !unbuffered_has_value;
    }

    //! Returns true if a receiver can take a value; called with the lock held
    DLLLOCAL bool hasValueLocked() const {
        return cap ? buffer && !buffer->empty() : unbuffered_has_value;
    }

    //! Waits until there is a value, or the channel is closed or deleted; called with the lock held
    /** @param timeout_ms the timeout of the whole wait, however often it is woken; none if it is not positive
        @param xsink exception sink

        @return QORE_COND_RESULT_INTERRUPTED if an exception was raised, QORE_COND_RESULT_TIMEOUT if the time has passed
        without any of these, 0 otherwise
    */
    DLLLOCAL int waitForValueLocked(int64 timeout_ms, ExceptionSink* xsink) {
        std::optional<QoreWaitDeadline> deadline;
        while (!hasValueLocked() && !deleted && !closed) {
            int64 wait_ms = nextWaitMs(deadline, timeout_ms);
            if (!wait_ms) {
                return QORE_COND_RESULT_TIMEOUT;
            }
            ++recv_waiting;
            if (!cap && !external_waiters.empty()) {
                // a send case of channel_select() can only hand its value to a receiver that waits: tell it that there
                // is one; under the channel's lock, as nothing takes that lock with a waiter's lock held
                WaiterNotifyHelper wnh;
                wnh.addAll(external_waiters);
            }
            int rc = recv_cond.waitWithInterrupt(&lck, wait_ms, xsink);
            --recv_waiting;
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                return rc;
            }
        }
        return 0;
    }

    //! waitForValueLocked() with the limit of an HTTP request, for a buffered channel; called with the lock held
    DLLLOCAL int waitForHttpDataLocked(HttpClientProgressWait& pw, ExceptionSink* xsink) {
        assert(cap);
        // the wait can throw std::bad_alloc
        struct WaitingHelper {
            int& waiting;

            explicit WaitingHelper(int& waiting) : waiting(waiting) {
                ++waiting;
            }

            ~WaitingHelper() {
                --waiting;
            }
        } wh(recv_waiting);
        return pw.wait(lck, recv_cond, xsink, [this]() { return hasValueLocked() || deleted || closed; });
    }

    //! Wakes another receiver if a waiter that may have used up a signal leaves a value; called with the lock held
    DLLLOCAL void passOnReadableLocked() {
        if (recv_waiting && hasValueLocked()) {
            recv_cond.signal();
        }
    }

    //! Stores a value in the empty slot of an unbuffered channel, which takes the reference; called with the lock held
    DLLLOCAL void storeUnbufferedLocked(QoreValue val) {
        assert(!unbuffered_has_value);
        unbuffered_value = val;
        unbuffered_has_value = true;
        recv_cond.signal();
    }

    //! Takes the value from the slot of an unbuffered channel; called with the lock held
    /** The sender that waits for the handoff of its value and the senders that wait for the slot share a condition
    */
    DLLLOCAL QoreValue takeUnbufferedLocked() {
        assert(unbuffered_has_value);
        QoreValue rv = unbuffered_value;
        unbuffered_value = QoreValue();
        unbuffered_has_value = false;
        handoff_waiting = false;
        ++handoffs_completed;
        send_cond.broadcast();
        return rv;
    }

    //! Checks a value before it is stored, if the object of the channel is registered; called with the lock held
    /** The one place where the senders of a registered channel are checked; see QoreStoredValueCheck for why no
        value is stored unchecked if it is called after every wait.  The slot of an unbuffered channel is a store like
        any other: also a value for a receiver that waits passes through it, and the receiver can be code of the host
        that takes what the registered channel gives it.

        @param sl the lock, which is released while the value is checked and held again when the call returns

        @return 0 if there was nothing to check, and the lock was held all the time; 1 if the value was checked, so that
        the state of the channel can have changed; -1 if an exception was raised
    */
    DLLLOCAL int runCheckLocked(SafeLocker& sl, QoreStoredValueCheck* check, ExceptionSink* xsink);

    //! Waits until a sender can store its value, and checks it; called with the lock held
    /** @param sl the lock, which is held when the call returns
        @param deadline the time for the whole send, also if it waits again after the check
        @param timeout_ms the timeout for the exception
        @param xsink exception sink
        @param check the check of the value or nullptr

        @return 0 if the value can be stored now, -1 if an exception was raised
    */
    DLLLOCAL int waitForRoomLocked(SafeLocker& sl, std::optional<QoreWaitDeadline>& deadline, int64 timeout_ms,
            ExceptionSink* xsink, QoreStoredValueCheck* check) {
        while (true) {
            // before the wait, so that a refused value does not wait, and after it, as the channel can be registered
            // meanwhile
            int rc = runCheckLocked(sl, check, xsink);
            if (rc < 0) {
                // the signal of room can have woken this sender: it is for the next one then
                if (send_waiting && hasRoomLocked()) {
                    send_cond.signal();
                }
                return -1;
            }
            if (rc && deleted) {
                xsink->raiseException("CHANNEL-ERROR", "Channel has been deleted in another thread");
                return -1;
            }
            if (closed) {
                raiseClosedLocked(xsink);
                return -1;
            }
            if (hasRoomLocked()) {
                return 0;
            }
            if (waitForSignalLocked(deadline, timeout_ms, xsink)) {
                return -1;
            }
        }
    }

    //! Waits until there is room; called with the lock held; returns -1 if an exception was raised
    DLLLOCAL int waitForSignalLocked(std::optional<QoreWaitDeadline>& deadline, int64 timeout_ms,
            ExceptionSink* xsink) {
        while (!hasRoomLocked()) {
            int64 wait_ms = nextWaitMs(deadline, timeout_ms);
            int rc = QORE_COND_RESULT_TIMEOUT;
            if (wait_ms) {
                ++send_waiting;
                rc = send_cond.waitWithInterrupt(&lck, wait_ms, xsink);
                --send_waiting;
            }
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                // the signal of a slot that became free can have woken this sender: it is for the next one then
                if (send_waiting && hasRoomLocked()) {
                    send_cond.signal();
                }
                return -1;
            }
            if (deleted) {
                xsink->raiseException("CHANNEL-ERROR", "Channel has been deleted in another thread");
                return -1;
            }
            if (closed) {
                raiseClosedLocked(xsink);
                return -1;
            }
            if (rc == QORE_COND_RESULT_TIMEOUT && !hasRoomLocked()) {
                raiseSendTimeout(timeout_ms, xsink);
                return -1;
            }
        }
        return 0;
    }

    //! Accounts the memory of the buffer in the sandbox memory accounting, as for the storage of a list
    /** Called with the lock held whenever the number of values in the buffer has changed.  If the thread has no charge
        (the host's or the library's), a buffer without one is charged to the call that created the channel, as the
        entries of a queue are
    */
    DLLLOCAL void syncChargeLocked() {
        const size_t size = buffer->size() * sizeof(QoreValue);
        if (sb_owner.get() && !sb.charge && !qore_sb_mem.charge) {
            sb.adopt(sb_owner.get(), size);
            return;
        }
        sb.sync(size);
    }

    DLLLOCAL static void raiseSendTimeout(int64 timeout_ms, ExceptionSink* xsink) {
        xsink->raiseException("CHANNEL-TIMEOUT", "timed out after " QLLD "ms waiting to send on channel", timeout_ms);
    }

    //! send() for a channel with a buffer
    DLLLOCAL SendResult sendBuffered(QoreValue val, int64 timeout_ms, ExceptionSink* xsink,
            QoreStoredValueCheck* check) {
        std::optional<QoreWaitDeadline> deadline;
        WaiterNotifyHelper wnh;
        Locker sl(*this);
        if (waitForRoomLocked(sl, deadline, timeout_ms, xsink, check)) {
            return SendResult::NotSent;
        }
        buffer->push_back(val);
        syncChargeLocked();
        recv_cond.signal();
        wnh.addAll(external_waiters);
        return SendResult::Sent;
    }

    //! send() for a channel without a buffer: returns when a receiver has taken the value
    DLLLOCAL SendResult sendUnbuffered(QoreValue val, int64 timeout_ms, ExceptionSink* xsink,
            QoreStoredValueCheck* check) {
        std::optional<QoreWaitDeadline> deadline;
        uint64_t handoff;
        {
            // the external waiters are told once the lock is released, before this sender waits
            WaiterNotifyHelper wnh;
            Locker sl(*this);
            if (waitForRoomLocked(sl, deadline, timeout_ms, xsink, check)) {
                return SendResult::NotSent;
            }
            handoff = handoffs_completed;
            storeUnbufferedLocked(val);
            // from here on, also before this sender waits: a deletion in between reports it too
            handoff_waiting = true;
            wnh.addAll(external_waiters);
        }

        WaiterNotifyHelper wnh;
        Locker al(*this);
        // the first handoff after the value was stored is that of this value, also if another sender has filled the
        // slot again before this one has the lock (qore#9769); a value sent before the channel was closed can still be
        // received
        while (handoffs_completed == handoff && !deleted) {
            int64 wait_ms = nextWaitMs(deadline, timeout_ms);
            // without the exception sink: whether the value was delivered is decided here, once and with the lock held,
            // and an exception means that it was not
            int rc = QORE_COND_RESULT_TIMEOUT;
            if (wait_ms) {
                rc = send_cond.waitWithInterrupt(&lck, wait_ms);
            }
            if (handoffs_completed != handoff || deleted) {
                // a cancellation of a thread whose value was taken is raised at its next cancellation point
                break;
            }
            if (rc == QORE_COND_RESULT_TIMEOUT) {
                raiseSendTimeout(timeout_ms, xsink);
            } else if (rc != QORE_COND_RESULT_INTERRUPTED || !qore_check_cancel(xsink, "send on a channel")) {
                continue;
            }
            // take the value back: the slot is this sender's until its value is taken
            assert(unbuffered_has_value);
            unbuffered_value = QoreValue();
            unbuffered_has_value = false;
            handoff_waiting = false;
            // no other sender waits for a handoff now: all of them wait for the slot
            send_cond.signal();
            // nor a send case of channel_select(), which can hand its value to a receiver that waits: the wake-up of
            // the slot's value may have gone to another receiver, whose own wait has ended meanwhile
            wnh.addAll(external_waiters);
            return SendResult::NotSent;
        }
        if (handoffs_completed == handoff) {
            xsink->raiseException("CHANNEL-ERROR", "Channel has been deleted in another thread");
            return SendResult::Dropped;
        }
        return SendResult::Sent;
    }

    //! charged to the sandbox call that created the channel; destroyed last
    QoreSandboxContainerCharge sb_owner{sizeof(QoreChannel)};
    mutable QoreThreadLock lck;
    //! for the senders that wait until they can store a value, and the one that waits until its value is taken
    QoreCondition send_cond;
    //! signalled when there is a value to take
    QoreCondition recv_cond;
    //! the values sent and not yet received; none if the channel was given up in a child process (see lostLocked())
    /** In a child process, also the values that senders of the parent had put into the slot of an unbuffered channel,
        which nothing receives and which are released with the channel; renew() is the only place where the buffer of
        an unbuffered channel is used
    */
    std::optional<std::deque<QoreValue>> buffer{std::in_place};
    //! the sandbox memory charge of the buffer's places; see syncChargeLocked()
    QoreSandboxChargeRecord sb;
    int cap;
    bool closed;
    bool deleted;
    //! giveUp() was called (qore#9828), or the channel was given up in a child process
    bool given_up = false;
    //! giveUp() closed the channel (qore#9828), or it was given up in a child process
    bool cut = false;
    //! the error that closed the channel (see trySendAndClose(); qore#9828)
    QoreValue failure;
    int send_waiting;
    int recv_waiting;

    // Unbuffered mode
    uint64_t handoffs_completed = 0;
    //! the sender whose value is in the slot waits until it is taken (not counted in send_waiting, which is the number
    //! of the senders that a free slot can wake up)
    bool handoff_waiting = false;
    QoreValue unbuffered_value;
    bool unbuffered_has_value = false;

    // External waiters for channel_select
    std::vector<SelectWaiter*> external_waiters;

    //! told about the values taken from the channel and those dropped with it, if set; see QoreConsumeHook
    std::shared_ptr<QoreConsumeHook> consume_hook;

    //! the process that the lock and the waiting threads belong to (see qore_fork_get_generation())
    /** Written last by the first use of the channel in this process (see enter()), and read without the lock
    */
    std::atomic<unsigned> process_generation{qore_fork_get_generation()};

    //! shared HTTP client send/recv phase timestamps and exact-once operation warning guards
    HttpClientRequestPhaseState phase_state;

    //! the time of the last data of the HTTP request, set by markSendStart()
    std::shared_ptr<HttpClientProgress> http_progress;
};

//! The values visitor of the Channel class (qpp class property \c values_visitor; qore#9732)
/** The methods that store or take values check them against a registered channel (see QoreStoredValueCheck), but the
    class is not registrable for code that a sandbox governs

    @return a new list of the values; nullptr if they cannot be read
*/
DLLLOCAL QoreListNode* qore_channel_check_values(AbstractPrivateData* pd);

// defined after the class of the object, which the check needs
#include "qore/intern/QoreObjectIntern.h"

inline int QoreChannel::runCheckLocked(SafeLocker& sl, QoreStoredValueCheck* check, ExceptionSink* xsink) {
    if (!check || !check->neededLocked()) [[likely]] {
        return 0;
    }
    sl.unlock();
    int rc = check->run(xsink);
    // the check releases values, whose destructors can run code that calls fork(): the lock can be one of another
    // process
    enter();
    sl.lock();
    return rc ? -1 : 1;
}

#endif // _QORE_INTERN_QORECHANNEL_H
