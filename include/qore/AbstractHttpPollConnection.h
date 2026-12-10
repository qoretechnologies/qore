/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    AbstractHttpPollConnection.h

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

#ifndef _QORE_ABSTRACTHTTPPOLLCONNECTION_H

#define _QORE_ABSTRACTHTTPPOLLCONNECTION_H

#include <qore/QoreLib.h>

#include <qore/AbstractPrivateData.h>
#include <qore/QoreThreadLock.h>
#include <qore/QoreCondition.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

// Forward declarations for ready-notifier support
class QoreEventNotifier;
class QoreObject;
class QoreConnectionDestinations;

//! C++ base class providing connection state management for HTTP poll connections
/** This class implements the connection state machine (CONNECTING, READY,
    DRAINING, CLOSED) entirely in C++, enabling:

    1. <b>I/O thread safety</b>: onConnectionReady() is pure C++ — no Qore
       interpreter involvement on the I/O thread (no Mutex, no evalMethod).

    2. <b>Lock-free state reads</b>: isReady(), isClosed(), isDraining() use
       atomic loads — no lock contention from app threads.

    3. <b>DGC-visible ownership</b>: Poll ops store the connection in a Qore
       internal_members slot (DGC can follow the ref) and keep only a weak
       link (AbstractHttpPollConnectionLink) to this priv data for I/O-thread
       calls: each use takes a reference from the link, which the connection
       clears when it is destroyed (qore#9092).

    State values match Qore's HttpClientConnectionState enum:
    - CONNECTING = 0
    - READY = 1
    - DRAINING = 2
    - CLOSED = 3

    @par Lock ordering
    AbstractHttpPollConnectionPriv::lock (outermost) ->
    Http{2,3}ClientPollOperationPriv::stream_lock (inner).
    onConnectionReady() only acquires this lock, never stream_lock.

    @since %Qore 3.0
*/
class AbstractHttpPollConnectionPriv;
class AbstractHttpPollConnectionLink;

class AbstractHttpPollConnectionPriv : public AbstractPrivateData {
public:
    //! Disarms the link of the connection (see AbstractHttpPollConnectionLink)
    DLLEXPORT ~AbstractHttpPollConnectionPriv();

    //! Returns the link of the connection, with a reference of its own that the caller must release
    /** Created at the first call.  The link belongs to the connection: an operation that cuts it (the close of the
        connection through the operation's disarmConnectionPriv(), or the connection's destruction) cuts it for every
        operation that holds it, so an operation that shares the connection with another finds no connection after
        that and closes only itself.  Internal connections have one operation each.

        @return the link

        @since %Qore 3.0
    */
    DLLEXPORT AbstractHttpPollConnectionLink* getLink();

    //! Connection states — values match Qore HttpClientConnectionState enum
    enum State : int {
        CONNECTING = 0,
        READY = 1,
        DRAINING = 2,
        CLOSED = 3
    };

    // --- I/O thread safe (pure C++, no Qore interpreter) ---

    //! Called by poll op from I/O thread when connection is established
    /** Pure C++: atomic state set + condition broadcast + notifier signaling.
        No evalMethod, no Qore Mutex — safe on the I/O thread.
    */
    DLLEXPORT void onConnectionReady();

    // --- App thread ---

    //! Blocks until the state leaves CONNECTING, the timeout expires, or the thread is cancelled
    /** Every state transition broadcasts the condition this waits on, so a transition is never missed.  The wait ends
        at once if the thread is cancelled (with cancel_thread() or by the request of a cancellation scope) or its
        program is interrupted, as waitForStateChange() does (qore#8883).

        @param timeout_ms the maximum time to wait in milliseconds; 0 does not wait; < 0 means no timeout
        @param xsink raises \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED if the wait was interrupted

        @return true if the state is READY after the wait; false if the timeout expired, the connection left
        CONNECTING for another state, or an exception was raised

        @since %Qore 3.0
    */
    DLLEXPORT bool waitForReady(int64_t timeout_ms, ExceptionSink* xsink);

    //! Blocks until the state differs from @a from_state, the timeout expires, or the thread is cancelled
    /** Every state transition broadcasts the condition this waits on, so a change is never missed: if the state
        already differs from @a from_state, the call returns at once.  The wait ends at once if the thread is
        cancelled or its program is interrupted.

        @param from_state the state to wait to leave
        @param timeout_ms the maximum time to wait in milliseconds; <= 0 means no timeout
        @param xsink raises \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED if the wait was interrupted

        @return the state after the wait; equal to @a from_state if the timeout expired; -1 if an exception was
        raised

        @since %Qore 3.0
    */
    DLLEXPORT int waitForStateChange(int from_state, int64_t timeout_ms, ExceptionSink* xsink);

    //! Transitions to DRAINING (GOAWAY received)
    DLLEXPORT void setDraining() {
        AutoLocker al(lock);
        State cur = static_cast<State>(state.load(std::memory_order_acquire));
        if (cur == READY) {
            state.store(DRAINING, std::memory_order_release);
            ready_cond.broadcast();
        }
    }

    //! Transitions to CLOSED
    /** Idempotent — safe to call multiple times.  On the first transition
        from CONNECTING/READY to CLOSED, fires @ref onClosedHook() exactly
        once after all internal locks are released and after all
        @c ready_notifiers have been signaled.  Subsequent calls are
        no-ops with respect to the hook (notifiers and the broadcast still
        run for backwards compatibility).
    */
    DLLEXPORT void setClosed();

    //! Virtual hook invoked exactly once on the first close transition.
    /** Subclasses override this to react to closure (e.g., a connection
        manager evicting the connection from its pool).  Called outside of
        any internal lock held by this class — implementations may safely
        acquire other locks, but should not block for long because
        @ref setClosed may be invoked from the async I/O thread.

        @par Lock ordering
        Implementations must take their own internal locks BEFORE any
        manager-level pool lock that might call back into this class.
        See @c design/http-client-manager-cpp-port.md for the full lock
        ordering rules.

        @par One-shot semantics
        Guaranteed to fire at most once per object lifetime.  Even if
        @ref setClosed is called repeatedly (e.g., by both the I/O thread
        on idle timeout and the app thread on @c closeConnection), the
        hook fires once on the first call.

        @since %Qore 3.0
    */
    DLLEXPORT virtual void onClosedHook() {}

    //! Returns the number of active streams of the operation that \a op is; see tryBeginIdleClose()
    typedef int (*active_stream_count_t)(const void* op);

    //! Called by the I/O thread when the idle timeout of the connection expires, before it closes the connection
    /** Returns false if the connection must not be closed for its idle timeout: a request has reserved a stream of
        it and not yet submitted, or has submitted since the operation found the connection idle (a pooled client
        connection, see HttpClientConnectionBase); the operation then starts a new idle period.  Returns true
        otherwise; a connection that returns true then accepts no reservation.

        @param active_streams returns the number of active streams of the operation (read after the reservations,
        under the connection's reservation lock: a submit counts its active stream before it releases its
        reservation); may be nullptr
        @param op the operation, for \a active_streams

        @since %Qore 3.0
    */
    DLLEXPORT virtual bool tryBeginIdleClose(active_stream_count_t active_streams, const void* op) {
        return true;
    }

    //! Asks the connection behind a back-pointer that @a lock protects whether it may be closed for its idle timeout
    /** Calls tryBeginIdleClose() without holding @a lock, with a reference of its own (the connection's reservation
        lock is taken before the operation's lock elsewhere); returns true if there is no connection (#6184)

        @param lock the lock that protects @a conn
        @param conn the back-pointer
        @param active_streams returns the number of active streams of the operation (see tryBeginIdleClose())
        @param op the operation
        @param xsink for exceptions releasing the reference

        @since %Qore 3.0
    */
    template <typename T>
    DLLLOCAL static bool idleCloseAllowed(QoreThreadLock& lock, T* const& conn, active_stream_count_t active_streams,
            const void* op, ExceptionSink* xsink) {
        T* c;
        {
            AutoLocker al(lock);
            c = conn;
            if (c && !c->optRef()) {
                c = nullptr;
            }
        }
        if (!c) {
            return true;
        }
        bool rv = c->tryBeginIdleClose(active_streams, op);
        c->deref(xsink);
        return rv;
    }

    // --- Lock-free accessors ---

    //! Returns true when the connection is ready to accept requests
    DLLEXPORT bool isReady() const {
        return state.load(std::memory_order_acquire) == READY;
    }

    //! True if the connection was ever ready (i.e., the connect handshake completed)
    /** Latched on the CONNECTING → READY transition by @ref onConnectionReady; never
        cleared.  Lets a <tt>startPollConnect</tt> caller distinguish "connect succeeded but
        peer closed quickly" (success) from "connect failed before ever readying"
        (failure) when racing with @ref setClosed.

        @since %Qore 3.0
    */
    DLLEXPORT bool wasReady() const {
        return was_ready.load(std::memory_order_acquire);
    }

    //! Returns true when the connection is closed
    DLLEXPORT bool isClosed() const {
        return state.load(std::memory_order_acquire) == CLOSED;
    }

    //! Returns true when existing requests may finish but no new requests are accepted
    DLLEXPORT bool isDraining() const {
        return state.load(std::memory_order_acquire) == DRAINING;
    }

    //! Returns the current state as an int matching HttpClientConnectionState enum
    DLLEXPORT int getState() const {
        return state.load(std::memory_order_acquire);
    }

    //! Takes the connection from a back-pointer that @a lock protects, with a reference of its own
    /** Clears @a conn.  Returns @c nullptr if there is no connection, or if its last reference is already gone: the
        connection is being destroyed then, and its destructor closes it.

        The caller marks the returned connection closed with setClosed() and then releases the reference, both
        without holding @a lock: setClosed() can release the last reference held by others, so the release here can
        destroy the connection, and its destructor takes @a lock to disarm the back-pointer.

        @param lock the lock that protects @a conn
        @param conn the back-pointer; cleared

        @return the connection with a reference that the caller must release, or @c nullptr

        @since %Qore 3.0
    */
    template <typename T>
    DLLLOCAL static T* takeBackPointer(QoreThreadLock& lock, T*& conn) {
        AutoLocker al(lock);
        T* rv = conn;
        conn = nullptr;
        if (rv && !rv->optRef()) {
            return nullptr;
        }
        return rv;
    }

    //! Registers an EventNotifier to be signaled when the connection becomes ready or closed
    /** If the connection is already in a decided state (READY, DRAINING, or CLOSED), returns
        \c false immediately — the caller should not poll and may proceed directly.
        If the connection is still CONNECTING, queues the notifier and returns \c true —
        the caller should poll the notifier and re-check state when it fires.

        The \a notifier and \a notifier_obj must be ref'd by the caller before this call
        (the priv takes ownership of both refs and will deref them after signaling).

        @param notifier the raw QoreEventNotifier private data pointer (caller ref'd)
        @param notifier_obj the QoreObject owning the EventNotifier (caller ref'd)
        @return true if the notifier was queued (caller should poll), false if already decided
    */
    DLLEXPORT bool registerReadyNotifier(QoreEventNotifier* notifier, QoreObject* notifier_obj);

    DLLEXPORT void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            delete this;
        }
    }

    //! Records where the connection leads
    /** Called by the protocol implementation with the destinations of its socket before it reports the connection
        ready; a connection pool checks them against the network sandbox of the code it hands the connection to.

        @param d the destinations; a null pointer if the socket's connect did not record them

        @since %Qore 3.0
    */
    DLLLOCAL void setDestinations(std::shared_ptr<const QoreConnectionDestinations> d) {
        std::lock_guard<std::mutex> l(destinations_lock);
        destinations.swap(d);
    }

    //! Returns where the connection leads, or a null pointer if not known (yet)
    /** @since %Qore 3.0
    */
    DLLLOCAL std::shared_ptr<const QoreConnectionDestinations> getDestinations() const {
        std::lock_guard<std::mutex> l(destinations_lock);
        return destinations;
    }

private:
    //! The weak back-link for the poll operations; created by getLink(), disarmed by the destructor
    std::atomic<AbstractHttpPollConnectionLink*> link{nullptr};

    //! Where the connection leads; guarded by @ref destinations_lock
    std::shared_ptr<const QoreConnectionDestinations> destinations;

    //! Guards @ref destinations; a leaf lock: nothing else is locked while it is held
    mutable std::mutex destinations_lock;

    //! Connection state — values match Qore HttpClientConnectionState enum
    std::atomic<int> state{CONNECTING};

    //! Latched true on the first CONNECTING → READY transition; never cleared.
    std::atomic<bool> was_ready{false};

    //! Lock for state transitions + condition broadcasts
    QoreThreadLock lock;

    //! Condition for waitForReady() and state transitions
    QoreCondition ready_cond;

    //! EventNotifiers to signal when connection becomes ready or closes
    /** Each entry holds a ref'd QoreEventNotifier* and its owning QoreObject*.
        Populated by registerReadyNotifier(); drained (and signaled) by
        onConnectionReady() and setClosed().
    */
    std::vector<std::pair<QoreEventNotifier*, QoreObject*>> ready_notifiers;

    //! True after @ref onClosedHook has been invoked.
    /** Protected by @c lock.  Set under the lock by @ref setClosed on the
        first close transition; checked there to enforce one-shot semantics.
    */
    bool on_closed_hook_fired = false;
};

#endif // _QORE_ABSTRACTHTTPPOLLCONNECTION_H
