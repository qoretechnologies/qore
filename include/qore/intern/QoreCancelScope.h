/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreCancelScope.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QORECANCELSCOPE_H
#define _QORE_INTERN_QORECANCELSCOPE_H

#include <atomic>
#include <cstdint>

#include "qore/intern/QoreWatchdog.h"
#include "qore/intern/QoreSandboxMemory.h"

class ThreadData;

//! the most cancellation scopes that can be linked to one thread at a time; see qore_cancel_scope_enter()
constexpr unsigned QORE_CANCEL_SCOPE_MAX_PER_THREAD = 1024;

//! A cancellation scope: a request against the code that its thread runs while the scope is active
/** Created by its thread (the owner), which links it to its list of scopes (outermost first; see
    qore_cancel_scope_enter()).  Its request is made by its deadline (the watchdog: QoreTimedEvent) or by
    request() from any thread; it is delivered as \c THREAD-CANCELLED at the owner's cancellation points until the
    scope is released, and never after.  See "Cancellation scopes" in design/cooperative-cancellation.md.

    The state moves only forward: ACTIVE -> REQUESTING -> REQUESTED, and from any state to RELEASED.  The first
    ACTIVE -> REQUESTING transition wins the request: it alone sets the request's reason and publishes it.

    References: the owner's list holds one while the scope is linked, a Qore object or a C++ caller holds the others;
    the watchdog holds none (it references the scope with tryRefEvent()).
*/
struct qore_cancel_scope : public QoreTimedEvent {
public:
    //! the states of a scope
    enum State : uint8_t {
        //! no request has been made
        ACTIVE = 0,
        //! the request is being made (by the winner of the request); not delivered yet
        REQUESTING = 1,
        //! requested: delivered at the owner's cancellation points
        REQUESTED = 2,
        //! released: nothing is delivered any more
        RELEASED = 3,
    };

    //! Creates a scope with one reference for the calling thread
    /** @param tid the owner's TID
        @param serial the release count of the owner's TID (see ThreadEntry::release_count), which tells the owner
        from a later thread with the same TID
        @param timeout_ms the timeout in milliseconds, or a negative value for none
        @param reason the scope's reason (the reference is taken), or nullptr
    */
    DLLLOCAL qore_cancel_scope(int tid, uint64_t serial, int64 timeout_ms, QoreStringNode* reason);

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! References the scope unless its last reference is gone; returns true if referenced
    DLLLOCAL bool tryRef();

    //! Dereferences the scope; the last dereference unschedules and deletes it
    DLLLOCAL void deref();

    //! Makes the request of the scope, if no request has been made and it is not released; any thread
    /** @param reason the reason of the request, or nullptr for the scope's own reason
        @param expired true for the scope's deadline

        @return true if this call made the request (the first request wins), false if a request had already been made
        or the scope has been released

        Publishes the request: sets the owner's @ref QCR_SCOPE_CANCEL bit and wakes its waits if the owner still runs.
        May throw std::bad_alloc (only for a reason given), before anything is changed
    */
    DLLLOCAL bool request(const char* reason, bool expired);

    //! Makes the request of the scope as request() does if the calling code sees the owner's thread
    /** For code that may control threads only with the domains that its module declares: such code must see the owner's
        thread, as for cancel_thread() (qore#10133).  The calling thread is not the owner.

        @param reason the reason of the request, or nullptr for the scope's own reason
        @param vis what the calling code sees (qore_get_thread_visibility())

        @return 1 if this call made the request, 0 if the scope had been requested or released or its owner no longer
        runs, -1 if the calling code does not see the owner

        May throw std::bad_alloc (only for a reason given), before anything is changed
    */
    DLLLOCAL int requestVisible(const char* reason, const QoreThreadVisibility& vis);

    //! Releases the scope: it delivers nothing from now on; idempotent; never throws and allocates nothing
    /** On the owner's thread the scope is also unlinked from the owner's list (the list's reference is released);
        on another thread it stays linked until the owner's next walk of its scopes or its end
    */
    DLLLOCAL void release();

    //! Returns true if the calling thread is the scope's owner
    DLLLOCAL bool isOwner() const;

    //! Returns the state of the scope
    DLLLOCAL State getState() const {
        return static_cast<State>(state.load(std::memory_order_acquire));
    }

    //! Returns true once the scope's request has been made, also after it has been released
    DLLLOCAL bool isRequested() const {
        return requested.load(std::memory_order_acquire);
    }

    //! Returns true once the scope's deadline has made its request
    DLLLOCAL bool isExpired() const {
        return expired.load(std::memory_order_acquire);
    }

    //! Returns true until the scope is released
    DLLLOCAL bool isActive() const {
        return getState() != RELEASED;
    }

    //! Returns the process-unique ID of the scope
    DLLLOCAL int64 getId() const {
        return id;
    }

    //! Returns the owner's TID
    DLLLOCAL int getTid() const {
        return tid;
    }

    //! Returns the timeout in milliseconds, or a negative value for none
    DLLLOCAL int64 getTimeoutMs() const {
        return timeout_ms;
    }

    //! Returns the monotonic deadline (q_get_monotonic_us()), or 0 if there is none
    DLLLOCAL int64 getDeadlineUs() const {
        return deadline_us;
    }

    //! Returns the wall-clock deadline in microseconds since the epoch, or 0 if there is none
    DLLLOCAL int64 getWallDeadlineUs() const {
        return wall_deadline_us;
    }

    //! Returns the reason of the request; only valid once the state REQUESTED has been observed
    DLLLOCAL const QoreStringNode* getRequestReason() const {
        return req_reason;
    }

    //! Sets the ID of the Program whose code created the scope (QORE_NO_PROGRAM_ID for code with no Program); before
    //! the scope is shared
    DLLLOCAL void setCreatorProgramId(qore_program_id_t id) {
        creator_pgm_id = id;
    }

    //! Returns true if the given Program (by ID, QORE_NO_PROGRAM_ID for none) is the one whose code created the scope
    DLLLOCAL bool isCreatorProgram(qore_program_id_t id) const {
        return id == creator_pgm_id;
    }

    //! Returns a new reference to the argument of the THREAD-CANCELLED exception of the scope's request
    /** Only called by the owner thread, once the state REQUESTED has been observed.  Every exception of the request
        has the same argument, created once: the full one (with the reason and the ID) where the code of the Program
        that created the scope raises it, and one with neither elsewhere (see isOwnArg())

        @param full true for the full argument
        @param tid the owner's TID
    */
    DLLLOCAL QoreHashNode* getArg(bool full, int tid) const;

    //! Returns true if \a arg is the argument of an exception of the scope's request (see getArg())
    /** An identity check: code can only have that hash by catching the exception, so another exception that names
        the scope is not taken for it
    */
    DLLLOCAL bool isOwnArg(const QoreHashNode* arg) const {
        return arg && (arg == arg_full.load(std::memory_order_acquire)
            || arg == arg_redacted.load(std::memory_order_acquire));
    }

    //! Schedules the deadline with the watchdog; returns -1 if it cannot (no memory, the thread cannot be started)
    DLLLOCAL int schedule();

    //! References the scope for the watchdog; see QoreTimedEvent
    DLLLOCAL bool tryRefEvent() override {
        return tryRef();
    }

    //! Dereferences the scope for the watchdog; see QoreTimedEvent
    DLLLOCAL void derefEvent() override {
        deref();
    }

    //! Dereferences the scope for the watchdog unless the reference is its last; see QoreTimedEvent
    DLLLOCAL bool derefEventNotLast() override {
        return derefNotLast(refs);
    }

    //! Wins the request of the deadline; see QoreTimedEvent
    DLLLOCAL int64 onEvent(int64 now) override;

    //! Publishes the request won by onEvent(); see QoreTimedEvent
    DLLLOCAL void fireEvent() override;

#ifdef DEBUG
    //! Expires the scope as the watchdog would at its deadline (debug builds, for tests); returns false if the scope
    //! has no scheduled deadline
    DLLLOCAL bool dbgFire();
#endif

    // the owner's list; only used by the owner thread (see qore_cancel_scope_link())
    //! the next outer scope in the owner's list
    qore_cancel_scope* prev = nullptr;
    //! the next inner scope in the owner's list
    qore_cancel_scope* next = nullptr;
    //! the owner's link sequence number of the scope (see ThreadData::cancel_scope_seq)
    int64 link_seq = 0;
    //! the owner's depth of calls into sandboxed Programs when the scope was linked (see
    //! ThreadData::cancel_scope_call_depth); the scope is released when the call that linked it returns
    unsigned call_depth = 0;
    //! true while the scope is in the owner's list
    bool linked = false;

private:
    // wins the request under the thread list's lock (QoreThreadList::requestVisibleScopeCancel())
    friend class QoreThreadList;

    //! the process-unique ID
    int64 id;
    //! the owner's TID
    int tid;
    //! the release count of the owner's TID when the scope was created
    uint64_t serial;
    //! the timeout in milliseconds, or a negative value for none
    int64 timeout_ms;
    //! the monotonic deadline, or 0
    int64 deadline_us = 0;
    //! the wall-clock deadline, or 0
    int64 wall_deadline_us = 0;
    //! the scope's own reason, or nullptr; immutable
    QoreStringNode* reason;
    //! the reason of the request, or nullptr; set by the winner of the request before the state REQUESTED
    QoreStringNode* req_reason = nullptr;
    //! the reference count
    std::atomic<int> refs{1};
    //! the state (see State)
    std::atomic<uint8_t> state{ACTIVE};
    //! true once the request has been made
    std::atomic<bool> requested{false};
    //! true once the deadline has made the request
    std::atomic<bool> expired{false};
    //! true while onEvent() has won a request that fireEvent() has not published yet; only used by the watchdog thread
    bool fire_pending = false;
    //! the memory of the scope charged to the sandbox call that created it (see QoreSandboxChargeRecord)
    QoreSandboxChargeRecord sb;
    //! the ID of the Program whose code created the scope (see setCreatorProgramId())
    qore_program_id_t creator_pgm_id = 0;
    //! the arguments of the exceptions of the request (see getArg()), created by the owner, read by any thread
    mutable std::atomic<QoreHashNode*> arg_full{nullptr};
    mutable std::atomic<QoreHashNode*> arg_redacted{nullptr};

    //! Wins the request: sets the reason (taken) and the state; returns false if the request is not won (the reason
    //! is then released); never throws
    DLLLOCAL bool win(QoreStringNode* reason, bool expired);

    //! Publishes a request won: sets the owner's bit and wakes it
    DLLLOCAL void publish();

    DLLLOCAL ~qore_cancel_scope();
};

//! the ThreadCancelInfo hashdecl (ql_thread.qpp); set in StaticSystemNamespace::StaticSystemNamespace()
DLLLOCAL extern const TypedHashDecl* hashdeclThreadCancelInfo;

//! Returns the hash of a cancellation request: the \c arg of THREAD-CANCELLED, or a hash<ThreadCancelInfo>
/** @param scope the scope of the request, or nullptr for an external request (cancel_thread())
    @param reason the reason of an external request, or nullptr
    @param tid the TID of the thread
    @param full for a scope: true to give the reason and the ID of the scope, which only the code of the Program
    that created it sees
    @param typed true for a hash<ThreadCancelInfo> (thread_cancel_info()), false for the untyped hash with the same
    keys that is the \c arg of THREAD-CANCELLED (qore#8313: handlers of any exception read keys of \c arg that other
    errors have, which raise INVALID-MEMBER on a hashdecl)
*/
DLLLOCAL QoreHashNode* qore_make_thread_cancel_info(const qore_cancel_scope* scope, const QoreStringNode* reason,
        int tid, bool full = true, bool typed = false);

//! Returns the cancellation request that the current thread's next cancellation point outside a deferral would raise
//! as THREAD-CANCELLED, as a hash<ThreadCancelInfo>, or nullptr if there is none
DLLLOCAL QoreHashNode* qore_thread_cancel_info();

//! Returns true if the exception's error is THREAD-CANCELLED and its argument is that of the scope's request
DLLLOCAL bool qore_cancel_scope_exception_is_own(const qore_cancel_scope* scope, const QoreValue err,
        const QoreValue arg);

//! Returns the argument for an exception that replaces the given one of the current thread, or nullptr for none
/** If the exception is one of the request of a scope of the thread, the argument is the one without the reason and the
    ID, by which the owner of the scope still recognizes the request; see qore_cancel_scope::getArg()

    @return a new reference
*/
DLLLOCAL QoreHashNode* qore_cancel_scope_redacted_arg(const QoreValue err, const QoreValue arg);

//! Makes the forking thread's requests again in a child created with fork()
/** A request that the parent's watchdog (a scope's deadline, a call budget's limit) or another thread won before the
    fork but had not published yet would never set the thread's bit in the child, where that thread does not exist:
    the thread sets its scope bit if one of its linked scopes is requested, and its limit bit if one of its budgets
    has expired.  Its next call of user code looks for an interrupt that was requested before the fork, and it looks
    here for a memory limit that is exceeded.  Called by qore_sandbox_watchdog_after_fork()
*/
DLLLOCAL void qore_cancel_after_fork();

#ifdef DEBUG
//! Clears the current thread's scope bit without walking its scopes, as if a request had not been published yet
//! (debug builds, for tests of qore_cancel_after_fork())
DLLLOCAL void qore_cancel_scope_dbg_drop_bit();

//! Returns the number of walks of the current thread's scope list that its cancellation checks made (debug builds)
DLLLOCAL int64 qore_cancel_scope_dbg_walk_count();

//! Makes the next check of the current thread that finds no requested scope request \a scope (referenced here) in the
//! window between its walk and the clear of its bit (debug builds, for tests)
DLLLOCAL void qore_cancel_scope_dbg_set_clear_window(qore_cancel_scope* scope);

//! Returns the number of times the window of qore_cancel_scope_dbg_set_clear_window() was reached (debug builds)
DLLLOCAL int64 qore_cancel_scope_dbg_clear_window_count();
#endif

#endif
