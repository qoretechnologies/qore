/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreThreadList.h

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

#ifndef _QORE_QORETHREADLIST_H

#define _QORE_QORETHREADLIST_H

#include <qore/QoreRWLock.h>
#include <qore/qore_thread.h>

#include <qore/QoreCondition.h>

#include <atomic>
#include <chrono>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <pthread.h>
#include <sys/types.h>

//! Thread creation flags (bitfield)
/** @since %Qore 3.0
*/
///@{
//! Default thread behavior
static constexpr int QTF_NONE = 0;
//! Skip Qore stack guard enforcement — for lightweight C++ threads (e.g. dedicated async I/O)
/** The full stack size is usable; check_stack() will never fire.
*/
static constexpr int QTF_NO_STACK_GUARD = (1 << 0);
//! Thread lifecycle managed externally (e.g. ThreadPool) — not counted in thread_counter
/** Threads with this flag use tp_thread_counter instead, so they don't block
    QoreProgramHelper shutdown. A native cleanup worker joins them before releasing
    the counter, including native TLS destructors, after program data destruction.
*/
static constexpr int QTF_EXTERNAL_LIFECYCLE = (1 << 1);
// QTF_NO_SANDBOX_INHERIT (1 << 2) is public; see qore/qore_thread.h
static_assert(!(QTF_NO_SANDBOX_INHERIT & (QTF_NO_STACK_GUARD | QTF_EXTERNAL_LIFECYCLE)),
    "QTF_NO_SANDBOX_INHERIT must not share a bit with another thread creation flag");
///@}

// FIXME: move to config.h or something like that
// not more than this number of threads can be running at the same time
#ifndef MAX_QORE_THREADS
#define MAX_QORE_THREADS 0x2000
#endif

class ThreadData;
class ProgramThreadHub;
class QoreStringNode;

//! a cancellation request to a background thread, claimed under thread_list.lck for its lifecycle event
/** See QoreThreadList::cancelThread() and design/program-thread-lifecycle-events.md: the canceller publishes the
    claim after it releases the lock, and the thread publishes all of its claims before it publishes FINISHED, so a
    request is published even if the thread ends first; the hub publishes each claim once
*/
struct QoreLifecycleCancelClaim {
    //! the claim's generation, unique for the thread
    uint64_t gen = 0;
    //! the reason given with the request
    std::string reason;
    //! true if a reason was given
    bool has_reason = false;
};

typedef std::vector<QoreLifecycleCancelClaim> lifecycle_cancel_claims_t;

//! a pending cancellation request scoped to the Program that made it; see ThreadEntry::cancel_scoped
struct QoreScopedCancelRequest {
    //! the ID of the Program scoping the request; never 0
    qore_program_id_t pgm_id;
    //! the reason given with the request, or nullptr; the entry owns the reference
    QoreStringNode* reason;
};

//! the pending scoped cancellation requests of a thread, one per requesting Program, oldest first
typedef std::vector<QoreScopedCancelRequest> scoped_cancel_requests_t;

//! wakes every waiter of a condition registered for a cancellable wait (see ThreadEntry::waiting_on)
typedef void (*QoreCondBroadcastFn)(void* cond);

class QoreSandboxBudgetStack;
class QoreCondition;

#define QTS_AVAIL    0
#define QTS_NA       1
#define QTS_ACTIVE   2
#define QTS_RESERVED 3

#if defined(DARWIN) && MAX_QORE_THREADS > 2560 && !defined(__MAC_10_7)
// testing has revealed that darwin's pthread_create will not return an error when more than 2560 threads
// are running, however the threads are not actually started, therefore we set MAX_QORE_THREADS to 2560 on
// Darwin.  This should be much more than any program/script should need (famous last words? :-) )
// this bug is not present on 10.7.3 at least - in 10.7.3 pthread_create() returns an error after 2047
// threads have been created and therefore works reliably
#warning Darwin cannot support more than 2560 threads, MAX_QORE_THREADS set to 2560
#undef MAX_QORE_THREADS
#define MAX_QORE_THREADS 2560
#endif

class tid_node {
public:
   int tid;
   tid_node* next, *prev;

   DLLLOCAL tid_node(int ntid);
   DLLLOCAL ~tid_node();
};

//! cancellation request bit: an explicit request with cancel_thread() / qore_cancel_thread(); raises THREAD-CANCELLED
constexpr unsigned QCR_THREAD_CANCEL = (1u << 0);
//! cancellation request bit: a sandbox call budget of the thread has expired; raises SANDBOX-TIMEOUT
/** Cannot be cleared with clear_thread_cancel(); see design/sandbox-resource-limits.md
*/
constexpr unsigned QCR_SANDBOX_LIMIT = (1u << 1);
//! cancellation request bit: a cancellation scope of the thread may have been requested; raises THREAD-CANCELLED
/** A hint: set by the requester of a scope (its deadline or CancellationScope::cancel()) after the scope's state is
    REQUESTED, and cleared by the thread itself under thread_list.lck when none of its linked scopes is requested
    (see QoreThreadList::clearScopeCancel()).  Cannot be cleared with clear_thread_cancel(); see "Cancellation
    scopes" in design/cooperative-cancellation.md
*/
constexpr unsigned QCR_SCOPE_CANCEL = (1u << 2);
//! all cancellation request bits
constexpr unsigned QCR_ALL = QCR_THREAD_CANCEL | QCR_SANDBOX_LIMIT | QCR_SCOPE_CANCEL;

//! The code that started a thread, as the thread visibility rule sees it (qore#6750)
/** Recorded when the TID is taken for a thread that runs on behalf of the starting code (the \c background operator,
    q_start_thread() without \ref QTF_NO_SANDBOX_INHERIT); a thread that serves every caller (a worker of a pool or of
    the async I/O controller), a thread registered or reserved by a module and the threads that the library starts
    itself have none, and so belong to no tenant
*/
struct QoreThreadCreator {
    //! the tenant of the starting code (qore_caller_tenant_id()), or empty
    std::string tenant;
};

//! What the calling code may see of the threads of the process, and act on (qore#6750)
/** See qore_get_thread_visibility().  A restricted view shows the calling thread, the threads that code of the
    caller's tenant started (QoreThreadCreator), and the threads that run code of the caller's scope Program, whose
    call stacks are then given with the frames of that Program's code only
*/
struct QoreThreadVisibility {
    //! false: the calling code sees every thread
    bool restricted = false;
    //! the tenant whose threads the calling code sees (qore_caller_tenant_id()), or empty for none
    std::string tenant;
    //! the Program whose code a thread must run to be visible, or 0
    qore_program_id_t scope_pgm_id = 0;
    //! the TIDs of the threads that are in the scope Program (its own record), sorted: the only candidates for the
    //! rule of the code that a thread runs
    std::vector<int> scope_tids;
    //! the calling thread's TID
    int own_tid = 0;
};

struct QoreCallStackFramePids;
class QoreSandboxManager;

//! A reference to the file-system policy of code that registers to receive exceptions (qore#9181)
/** Copies share the reference; the last one releases it
*/
class QoreReceiverPolicyRef {
public:
    DLLLOCAL QoreReceiverPolicyRef() = default;
    DLLLOCAL QoreReceiverPolicyRef(const QoreReceiverPolicyRef& o);
    DLLLOCAL QoreReceiverPolicyRef(QoreReceiverPolicyRef&& o) noexcept : sm(o.sm) {
        o.sm = nullptr;
    }
    DLLLOCAL ~QoreReceiverPolicyRef();

    DLLLOCAL QoreReceiverPolicyRef& operator=(QoreReceiverPolicyRef o) noexcept {
        std::swap(sm, o.sm);
        return *this;
    }

    //! Takes the reference of \a p (which may be nullptr) and releases the one held
    DLLLOCAL void reset(QoreSandboxManager* p);

    //! Returns the manager, not referenced, or nullptr
    DLLLOCAL QoreSandboxManager* get() const {
        return sm;
    }

private:
    QoreSandboxManager* sm = nullptr;
};

//! The view of the call-stack locations of code that registers to receive exceptions later (qore#9255)
/** Captured where the code registers (a task error callback of a ThreadPool, an SQL mutation observer, a
    subscription to the thread events of a Program, an operation submitted to an AsyncIoController), and used to
    convert the exceptions that it is given later on another thread or in other code's context
    (QoreException::makeExceptionObjectForReceiver()), so that it sees the locations that it would see in an
    exception that it caught itself
*/
struct QoreReceiverLocationView {
    //! false: the receiver sees every location
    bool restricted = false;
    //! the tenant of the receiver, or empty
    std::string tenant;
    //! the scope Program of the receiver, or 0
    qore_program_id_t scope_pgm_id = 0;
    //! true if the receiver is restricted from external information (paths of the locations are restricted)
    bool no_external_info = false;
    //! true if the receiver is library code (qore_running_code_is_library()), which gets the text of the exceptions
    //! of trusted code unscrubbed where it is restricted from external information, as in its own catch blocks; the
    //! receiver decides, not the thread that converts the exception (qore#9181)
    bool library = false;
    //! for a receiver restricted from external information: its temporary directory, folded, or empty; a path in it
    //! is the receiver's own, which the text of trusted code gives it in full, as in its own catch blocks; the
    //! receiver's, not the converting thread's (qore#9181)
    std::string own_tmp;
    //! for a receiver restricted from external information: the file-system policy that governs it, whose paths are
    //! its own, or none (qore#9181)
    QoreReceiverPolicyRef policy;

    //! Captures the view of the code running on the current thread
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL void capture();

    //! Returns the view of a receiver that is not known: no location of any code, and no host path in the text of
    //! trusted code (fails closed)
    DLLLOCAL static QoreReceiverLocationView unknownReceiver() {
        QoreReceiverLocationView rv;
        rv.restricted = true;
        rv.no_external_info = true;
        return rv;
    }

    //! true if both views see the same locations and the same text
    DLLLOCAL bool operator==(const QoreReceiverLocationView& o) const {
        return restricted == o.restricted && no_external_info == o.no_external_info
            && (!no_external_info || (library == o.library && own_tmp == o.own_tmp
                && policy.get() == o.policy.get()))
            && (!restricted || (scope_pgm_id == o.scope_pgm_id && tenant == o.tenant));
    }
};

//! Finds the Programs that compiled the code of the frames of a call stack, from the innermost frame outwards
/** A frame can have the owner of its caller's code (QoreInternalStackLocation::getCodeOwnerFrame()), which can be as
    many frames out as the stack allows: the answer is kept until the frame that names the owner has been asked for, so
    that a walk takes one step per frame.  Every frame from the first one asked for must be asked for, in order; a frame
    can be asked for again as long as no outer one has been
*/
class QoreFrameOwnerWalk {
public:
    //! Returns the Program that compiled the code of \a w, or nullptr if it is not known; \a w can be nullptr
    DLLLOCAL const QoreProgram* get(const QoreStackLocation* w);

private:
    //! the frame that names the owner
    const QoreStackLocation* owner_frame = nullptr;
    //! the owner
    const QoreProgram* owner = nullptr;
    //! true: \a owner_frame has been asked for, and the owner is that of no frame further out
    bool reached = true;
};

struct QoreRuntimeLocationPids;

//! What the calling code sees of the call-site locations of call stack frames (qore#9219, qore#9255)
/** Code with a restricted view of the process (see qore_get_thread_visibility(); also code restricted with
    PO_NO_EXTERNAL_INFO, through a lent host Program as well) sees the location of a frame only if both the recorded
    call-site Program and the Program of the next outer frame's code are visible to it: its scope Program, or a
    Program of its tenant; any other location is redacted to \c <builtin>:-1, and the frame then reports its
    \c programid only if the Program of its code is visible.  Frames are never left out, so that the offsets of the
    frames are those of an unrestricted view.  Unrestricted code sees every location.

    The rule of the caller's own thread in get_all_thread_call_stacks(), and of get_thread_call_stack(),
    get_parent_caller_location() and of the exceptions that code receives (QoreException::makeExceptionObject())
*/
class QoreCallStackLocationView {
public:
    //! The view of the code running on the current thread
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreCallStackLocationView();

    //! Selects the view that sees the locations in the code of Programs that are not restricted
    enum TrustedCodeTag { TrustedCode };

    //! The view that sees the locations in the code of Programs that are not restricted, and no other
    /** It does not depend on the code running on the current thread; a Program that is gone is not seen (fails closed)
    */
    DLLLOCAL explicit QoreCallStackLocationView(TrustedCodeTag) : restricted(true), trusted_code(true) {
    }

    //! The view of the call stack of the calling thread given by \a vis
    DLLLOCAL explicit QoreCallStackLocationView(const QoreThreadVisibility& vis);

    //! Creates the view of code that registered to receive exceptions (see QoreReceiverLocationView)
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL explicit QoreCallStackLocationView(const QoreReceiverLocationView& rv);

    QoreCallStackLocationView(const QoreCallStackLocationView&) = delete;
    QoreCallStackLocationView& operator=(const QoreCallStackLocationView&) = delete;

    //! Returns true if the view is restricted
    DLLLOCAL bool isRestricted() const {
        return restricted;
    }

    //! Returns true if the view sees the locations in the code of Programs that are not restricted only
    DLLLOCAL bool isTrustedCode() const {
        return trusted_code;
    }

    //! Returns true if the Program with ID \a pid exists and is not restricted
    /** Looks up the Program and its sandbox, so it must not be called with the thread list's lock held

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL bool pidTrusted(qore_program_id_t pid);

    //! Returns true if the Program with ID \a pid belongs to the tenant of the view
    /** Looks up the Program and its sandbox, so it must not be called with the thread list's lock held

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL bool pidInTenant(qore_program_id_t pid);

    //! Returns true if the locations in the code of the Program with ID \a pid are visible
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL bool locVisible(qore_program_id_t pid);

    //! Returns true if the call-site location of a frame with the Programs \a f is visible
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL bool keepLocation(const QoreCallStackFramePids& f);

    //! Returns true if the runtime location with the Programs \a l is visible
    /** The view of trusted code sees it only if the Program that builtin code entered, if any, is visible as well: the
        location is in that Program's code, and an exception raised there can have a text of its choice.  The view of
        restricted code does not ask for it, as the Program can be gone when the exception is caught

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL bool keepLocation(const QoreRuntimeLocationPids& l);

    //! Returns the \c programid of a frame with the Programs \a f whose location is redacted, or 0 for none
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL qore_program_id_t redactedProgramId(const QoreCallStackFramePids& f);

    //! Returns a new CallStackInfo hash for the frame \a w of the calling thread's call stack, as the view sees it
    /** \a owners is that of the walk of the stack

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreHashNode* getFrameHash(const QoreStackLocation& w, QoreFrameOwnerWalk& owners);

    //! Returns a new CallStackInfo hash for the call stack entry \a h with its location redacted, as
    //! get_all_thread_call_stacks() gives a frame: \a pid is its \c programid, if not 0
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL static QoreHashNode* getRedactedHash(const QoreHashNode& h, qore_program_id_t pid);

private:
    //! false: every location is visible
    bool restricted = false;
    //! true: the locations in the code of Programs that are not restricted are visible, and no others
    bool trusted_code = false;
    //! the tenant of the view, or empty
    std::string tenant;
    //! the scope Program of the view, or 0
    qore_program_id_t scope_pgm_id = 0;
    //! the Programs already looked up for the tenant, or for the view of trusted code
    std::unordered_map<qore_program_id_t, bool> tenant_cache;
};

//! Returns the Programs of the frame \a w that decide whether its location is visible (qore#9219, qore#9255)
DLLLOCAL QoreCallStackFramePids qore_get_call_stack_frame_pids(const QoreStackLocation* w);

//! As above, for a walk of the stack from the innermost frame outwards that asks for each frame
DLLLOCAL QoreCallStackFramePids qore_get_call_stack_frame_pids(const QoreStackLocation* w,
        QoreFrameOwnerWalk& owners);

//! Returns the Programs of the current runtime location of the thread, as those of the call-site location of a frame
//! made there (qore#9255)
/** While builtin code runs (the innermost frame is a builtin call), the runtime location is the call site of that
    frame, and the Programs are those of the frame; otherwise \c loc_caller_pid is the current Program, and
    \c loc_next_pid the Program that compiled the code of the innermost frame (or without a frame the current
    Program); \c callee_pid is 0.  If the builtin code entered another Program than that of its call site, such as
    Program::run() and Program::parse(), the location is in the code of that Program, which has no frame of its own:
    \c entered_pid is its ID
*/
DLLLOCAL QoreRuntimeLocationPids qore_get_runtime_location_pids();

//! Returns the CallStackInfo hash of the frame at \a offset of the current thread's call stack, as the calling code
//! sees it (see QoreCallStackLocationView), or nullptr if there is none (qore#9255)
/** @return the hash or nullptr; nullptr is also returned if an exception was raised in \a xsink (out of memory)
*/
DLLLOCAL QoreHashNode* qore_get_parent_caller_location_for_caller(size_t offset, ExceptionSink* xsink);

//! Sets the creator record of a thread that the calling code starts on its own behalf (qore#6750)
/** @return 0 for success, -1 if an exception was raised (out of memory)
*/
DLLLOCAL int qore_thread_creator(QoreThreadCreator& creator, ExceptionSink* xsink);

//! Sets what the calling code may see of the threads of the process (qore#6750)
/** @return 0 for success, -1 if an exception was raised (out of memory)
*/
DLLLOCAL int qore_get_thread_visibility(QoreThreadVisibility& vis, ExceptionSink* xsink);

// this structure holds all thread data that can be addressed with the qore tid
//! values of ThreadEntry::in_open
enum qore_in_open_e : unsigned char {
    //! the thread is in no open() that can be ended
    QIO_NONE = 0,
    //! every request ends the open()
    QIO_ANY = 1,
    //! only a sandbox limit ends the open() (see ThreadEntry::waiting_limits_only)
    QIO_LIMITS_ONLY = 2,
};

class ThreadEntry {
public:
    pthread_t ptid;
#ifdef __linux__
    //! the kernel thread ID of the thread, set by the thread itself when it is activated, and in a child process for
    //! the thread that called fork(); the name of another thread is read under it (qore#8692)
    pid_t os_tid = 0;
#endif
    //! true while the thread of the entry is known to be running: set by the thread itself when it is activated, if
    //! the end of the thread is watched (qore_watch_thread_end()), and cleared when the thread ends with the entry
    //! still active (a foreign thread that ends without q_deregister_foreign_thread()); then ptid, and os_tid on
    //! Linux, can name another thread, and are not used to read the name of the thread (qore#8714); also cleared when
    //! the entry is released or abandoned in a fork child, and when a reserved foreign thread leaves it; only changed
    //! under QoreThreadList::lck
    bool os_thread_live = false;
    tid_node* tidnode;
    ThreadData* thread_data;
    unsigned char status;
    bool joined; // if set to true then pthread_detach should not be called on exit

    //! the code that started the thread, for the visibility of the thread (qore#6750); only changed under
    //! thread_list.lck
    QoreThreadCreator creator;

    //! incremented each time the entry is released, so a waiter can tell a TID's reuse from the thread it waits for
    /** only changed under thread_list.lck */
    uint64_t release_count = 0;

    //! per-thread cooperative cancellation request bits (@ref QCR_THREAD_CANCEL, @ref QCR_SANDBOX_LIMIT,
    //! @ref QCR_SCOPE_CANCEL), checked at cancellation points
    /** Any set bit wakes a cancellable wait and makes the next cancellation point evaluate the request; see "Reason
        codes" in design/sandbox-resource-limits.md.
    */
    std::atomic<unsigned> cancel_requested{0};

    // pending external cancellation requests (QCR_THREAD_CANCEL), kept per requester
    /* A thread can have an unscoped request (cancel_unscoped, with the reason in cancel_reason) and one request per
        requesting Program scoped to that Program (cancel_scoped).  A repeat request from the same requester replaces
        its reason (if it gives one); a request from another requester never changes it.  @ref QCR_THREAD_CANCEL is
        set while any request is pending.  All of them are changed only under thread_list.lck.

        A scoped request is only honored if the target thread is executing in that Program or in a call that
        originated in it (see qore_check_cancel()); it is evaluated by the target thread itself, because the target's
        Program-context chain is made of stack-allocated ProgramThreadCountContextHelper objects in the target's own
        frames and therefore cannot be walked safely from another thread.
    */
    //! true if an unscoped request is pending
    /** Also read without the lock by the target thread after it has observed @ref QCR_THREAD_CANCEL: the release
        store in cancelThread() precedes the request flag
    */
    std::atomic<bool> cancel_unscoped{false};

    //! the reason of the pending unscoped request, or nullptr
    QoreStringNode* cancel_reason = nullptr;

    //! the pending scoped requests, one per requesting Program, oldest first
    scoped_cancel_requests_t cancel_scoped;

    //! the condition the thread is blocked on in a cancellable wait, or nullptr; guarded by the wait registry lock
    /** Registered by qore_cond_wait_cancellable() (QoreCondition::waitWithInterrupt(), or a wait on a
        std::condition_variable) before the thread checks for a cancellation request and blocks; cleared after it
        wakes.  The condition is woken with waiting_broadcast, so that a wait on any kind of condition variable whose
        mutex is a pthread mutex can be registered.  See "Condition waits" in design/cooperative-cancellation.md.
    */
    void* waiting_on = nullptr;
    //! wakes every waiter of waiting_on; guarded by the wait registry lock
    QoreCondBroadcastFn waiting_broadcast = nullptr;
    //! the mutex the thread waits with on waiting_on; guarded by the wait registry lock
    pthread_mutex_t* waiting_mutex = nullptr;
    //! the condition and mutex of a wakeup handed to the condition waker thread; guarded by the wait registry lock
    /** Set while wake_queued or wake_busy is set; the waiter cannot return from its wait (and so the condition and
        mutex stay alive) until both are clear.
    */
    void* wake_cond = nullptr;
    QoreCondBroadcastFn wake_broadcast = nullptr;
    pthread_mutex_t* wake_mutex = nullptr;
    //! the next entry in the condition waker's queue, or -1; guarded by the wait registry lock
    int wake_next = -1;
    //! true while the entry is in the condition waker's queue; guarded by the wait registry lock
    bool wake_queued = false;
    //! true while the condition waker is waking the entry's waiter; guarded by the wait registry lock
    bool wake_busy = false;
    //! true if the registered condition wait can only be ended by a sandbox limit; guarded by the wait registry lock
    /** Set when the wait is registered in the destructor of a trusted class, where a thread cancellation and a
        program interrupt are deferred: waking it for them would deliver nothing and only end the wait spuriously
        (restarting the timeout of a caller that waits again, or returning 0 from Condition::wait() unsignalled).
        See "Destructors" in design/cooperative-cancellation.md.
    */
    bool waiting_limits_only = false;

    //! the thread's wakeup channel (wake_fd) while it is blocked in qore_cancellable_poll(), or -1
    /** Set by the thread itself before it blocks and cleared under thread_list.lck after it wakes;
        cancelThread() / SandboxManager::requestInterrupt() signal it under thread_list.lck.  The same
        seq_cst pairing with the request flag defeats the lost-wakeup race (see
        design/cooperative-cancellation.md, "Wakeup descriptor").
    */
    std::atomic<int> waiting_fd{-1};
    //! true if the descriptor wait registered in waiting_fd can only be ended by a sandbox limit
    /** As waiting_limits_only; written by the thread before it stores waiting_fd (seq_cst), and read by a canceller
        after it has loaded waiting_fd
    */
    std::atomic<bool> waiting_fd_limits_only{false};

    //! how the thread's current open() of a file can be ended: one of the QIO_* values
    /** Set by the thread itself before the open() and cleared under thread_list.lck after it; a canceller reads it
        under the lock, after it has set the request flag, and sends the thread the signal that ends the open() (see
        qore_cancellable_openat()).  The same seq_cst pairing with the request flag as for waiting_fd defeats the race
        with a request that is made just before the open().
    */
    std::atomic<unsigned char> in_open{0};
    //! true if a canceller has sent the signal for the current open(); written under thread_list.lck
    bool open_signalled = false;

    //! the bits of the memory accounts that the thread is charged to (QoreSandboxMemoryAccount::getMask()), 0 for none
    /** Written by the thread itself without a lock; read by the threads that find a memory limit exceeded
        (QoreThreadList::requestSandboxMemoryLimit())
    */
    std::atomic<uint64_t> sandbox_accounts{0};

    //! the thread's cancellation wakeup channel, or -1 if it has not been created
    /** Created on the thread's first qore_cancellable_poll() and closed when its TID is released or the thread
        leaves a reserved TID; only changed under thread_list.lck.  The descriptor is polled for readability; how
        it is signalled depends on the platform (an EVFILT_USER kqueue on macOS, an eventfd on Linux, a pipe
        elsewhere).
    */
    int wake_fd = -1;
    //! the process that created the wakeup channel; a forked child creates its own instead of sharing it
    /** The child fork handler of the thread list sets it to 0, as a child in a PID namespace of its own can have the
        process ID of its parent.
    */
    pid_t wake_pid = 0;
    //! the nesting depth of qore_cancel_wakeup_register() registrations; only used by the thread itself
    int wake_reg_depth = 0;

    //! the lifecycle event hub of the Program of a background thread while its code runs, or nullptr
    /** Set and cleared by the thread itself under thread_list.lck (QoreThreadList::setLifecycleHub() and
        clearLifecycleHub()); the thread holds a reference to the hub while it is set, so cancelThread() can reference
        it under the lock to publish a cancellation request.  See design/program-thread-lifecycle-events.md.
    */
    ProgramThreadHub* lifecycle_hub = nullptr;
    //! the process-unique ID of the background thread in lifecycle_hub
    int64 lifecycle_thread_id = 0;
    //! the ID of the Program of the background thread in lifecycle_hub
    qore_program_id_t lifecycle_pgm_id = 0;
    //! the generation of the last cancellation request claimed for the thread's lifecycle events
    uint64_t lifecycle_cancel_gen = 0;
    //! the cancellation requests claimed for the thread's lifecycle events that their canceller has not published yet
    /** The canceller removes its claim once it has published it (QoreThreadList::releaseLifecycleCancelClaim()); the
        thread takes those left when its code ends and publishes them before its FINISHED event
    */
    lifecycle_cancel_claims_t lifecycle_cancels;

#ifdef DEBUG
    //! the number of times a cancellation request woke a wait that the thread had registered (debug builds)
    /** Counted by the wake paths (QoreThreadList::wakeCondWaiter() and QoreThreadList::signalWaitingFd()) when the
        thread has a registered condition wait or wakeup channel; see q_get_cancel_wake_count()
    */
    std::atomic<int64> dbg_cancel_wakes{0};
    //! true while the thread has a registered cancellable wait (debug builds); see q_wait_for_cancellable_wait()
    std::atomic<bool> dbg_in_wait{false};
#endif

    DLLLOCAL void cleanup();

    //! frees the entry of a thread of the parent process in a child created with fork(), where it does not exist
    DLLLOCAL void abandonAfterFork();

    //! Closes the cancellation wakeup channel, if any; must be called with thread_list.lck held
    /** The thread must not be blocked in qore_cancellable_poll(); a thread clears waiting_fd before it returns
        from the wait, so the descriptors cannot be in use by any canceller (cancellers only write while
        holding the lock).
    */
    DLLLOCAL void closeCancelWakeup();

    //! Gives the active registration of the thread a channel of its own in a child created with fork()
    /** Must be called by the thread itself with thread_list.lck held.  An inherited eventfd or pipe is shared with the
        parent, where a drain in one process loses the signal of the other, and a kqueue is not inherited.  The new
        channel takes the same descriptor number, which the caller's own loop holds, and starts signalled, so that a
        request made around the fork() is seen.  Does nothing if the channel is the process's own.

        @return 0, or -1 with errno set if the channel cannot be created: the registration is then not signalled
    */
    DLLLOCAL int renewCancelWakeup();

    //! Clears the given request bits; must be called with thread_list.lck held
    /** With @ref QCR_THREAD_CANCEL, every pending request of every requester and its reason are discarded.  The lock
        serializes the reason strings against a concurrent cancelThread() call, which would otherwise be able to
        replace (and deref) one between the read and the deref here.
    */
    DLLLOCAL void clearCancelState(unsigned bits = QCR_ALL);

    //! returns the pending request scoped to the given Program, or nullptr; must be called with thread_list.lck held
    DLLLOCAL QoreScopedCancelRequest* findScopedCancel(qore_program_id_t pgm_id) {
        for (QoreScopedCancelRequest& r : cancel_scoped) {
            if (r.pgm_id == pgm_id) {
                return &r;
            }
        }
        return nullptr;
    }

    DLLLOCAL void allocate(tid_node* tn, int stat = QTS_NA);

    DLLLOCAL void activate(int tid, pthread_t n_ptid, QoreProgram* p, bool foreign = false,
        int flags = QTF_NONE);

    DLLLOCAL bool active() const {
        return status == QTS_ACTIVE;
    }

    DLLLOCAL bool available() const {
        return status == QTS_AVAIL;
    }
};

//! Ends a child process created with fork() by a thread that is not the process's main thread, when its last thread
//! that runs Qore code has ended (qore#7613)
/** No main thread exists in such a child to end it when it returns, as the parent's does: the child ends with status 0
    as with exit() in a process whose only thread runs Qore code (qore_exit_process(): the process-end callbacks run,
    the library's helper threads (the signal thread, the reaper and others) are stopped, and the standard I/O streams
    are flushed), and these helper threads do not keep it alive
*/
DLLLOCAL void qore_fork_child_threads_ended();

//! Returns true if a child that the calling thread creates with fork() has no main thread (qore#7613)
/** The calling thread runs Qore code with a TID of its own and is not the thread that initialized the library, or the
    process itself has no main thread (a child of such a child); a thread of an embedding application (a foreign
    thread) goes on with that application's code, and the code of a signal handler (TID 0) is not a thread of its own

    @param process_without_main true if the calling process is a child without a main thread
*/
DLLLOCAL bool qore_fork_thread_is_not_main(bool process_without_main);

class QoreThreadList {
friend class QoreThreadListIterator;
friend class QoreThreadDataHelper;
friend class tid_node;
public:
    DLLLOCAL QoreThreadList() {
    }

    //! Returns the thread entry array; for the condition waker thread, which accesses the wait registry fields only
    DLLLOCAL ThreadEntry* getEntryArray() {
        return entry;
    }

    //! Returns true if \a f returns true for the data of any thread that has data, whatever its status
    /** Also the signal thread (TID 0) and threads that are being deregistered or that have ended but still have their
        data are checked.  Called with the list's lock held, which keeps the data in place (it is taken out of the list
        under the lock before it is deleted); \a f must take no lock.  Iterates only TID 0 and the active TID list
        rather than scanning all MAX_QORE_THREADS slots (qore#9410).
    */
    template <typename F>
    DLLLOCAL bool anyThreadData(F f) {
        AutoLocker al(lck);
        if (ThreadData* td = entry[0].thread_data) {
            if (f(td)) {
                return true;
            }
        }
        for (const tid_node* w = tid_head; w; w = w->next) {
            ThreadData* td = entry[w->tid].thread_data;
            if (td && f(td)) {
                return true;
            }
        }
        return false;
    }

    //! Calls \a f on the data of the thread with the given TID if it has data, under the list's lock (qore#9410)
    /** Returns false if the TID is out of range or currently has no ThreadData; \a f must take no lock
    */
    template <typename F>
    DLLLOCAL bool threadDataAt(int tid, F f) {
        if (tid < 0 || tid >= MAX_QORE_THREADS) {
            return false;
        }
        AutoLocker al(lck);
        ThreadData* td = entry[tid].thread_data;
        return td ? f(td) : false;
    }

    DLLLOCAL ThreadData* getThreadData(int tid) {
        return entry[tid].active()
            ? entry[tid].thread_data
            : nullptr;
    }

    //! Takes a TID for a new thread, or returns -1 if the list is full
    /** @param status the status of the entry
        @param reuse_last true to take the TID taken last again, if it is free
        @param creator the code that starts the thread on its own behalf (see qore_thread_creator()), taken before the
        lock, as it takes the sandbox's own locks; empty for a thread that belongs to no tenant (qore#6750)

        A thread that exit() does not count (a thread of another runtime, the signal thread) must allocate its TID
        through the exit admission gate (qore_get_admitted_tid() in thread.cpp), which refuses it once exit() has begun
        (qore#8294)
    */
    DLLLOCAL int get(int status = QTS_NA, bool reuse_last = false, QoreThreadCreator creator = QoreThreadCreator()) {
        int tid = -1;
        AutoLocker al(lck);

#ifdef DEBUG
        // test hook: the TID that the next thread takes, if it is free (see dbgSetNextTid())
        if (dbg_next_tid > 0 && dbg_next_tid < MAX_QORE_THREADS && entry[dbg_next_tid].available()) {
            tid = dbg_next_tid;
            dbg_next_tid = 0;
        } else
#endif
        if (current_tid == MAX_QORE_THREADS) {
            int i = last_tid + 1;
            while (true) {
                // never try to assign TID 0
                if (i == MAX_QORE_THREADS) {
                    if (!last_tid) {
                        break;
                    }
                    i = 1;
                }
                assert(i && i < MAX_QORE_THREADS);
                if (assignable(i)) {
                    tid = last_tid = i;
                    break;
                }
                ++i;
                if (i == last_tid) {
                    break;
                }
            }
            if (tid == -1) {
                return -1;
            }
        } else if (reuse_last && current_tid && assignable(current_tid - 1)) {
            printd(5, "QoreThreadList::get() reusing TID %d\n", current_tid - 1);
            // re-assign the last assigned TID
            tid = current_tid - 1;
        } else {
            tid = current_tid++;
        }
        assert(entry[tid].available());

        entry[tid].allocate(new tid_node(tid), status);
        entry[tid].creator = std::move(creator);
        ++num_threads;
        //printf("t%d cs=0\n", tid);

        return tid;
    }

    DLLLOCAL int getSignalThreadEntry() {
        AutoLocker al(lck);
        entry[0].allocate(0);
        return 0;
    }

    DLLLOCAL void release(int tid) {
        bool last;
        {
            AutoLocker al(lck);
            last = releaseIntern(tid);
        }
        notifyJoiners();
        if (last) {
            afterLastRelease();
        }
    }

    //! called without the lock when only service threads are left in a child without a main thread (see
    //! releaseIntern() and addServiceThreads())
    /** Such a child ends when its last thread that runs Qore code has ended (qore#7613); it is ended once, by the
        thread that left no other TID in use, also if a TID is used and released again meanwhile (a foreign thread).
        Returns only if another thread ends the process already
    */
    DLLLOCAL void afterLastRelease() {
        if (!fork_child_ending.exchange(true)) {
            qore_fork_child_threads_ended();
        }
    }

    //! Returns true in a child process that a thread other than the main thread created with fork() (qore#7613)
    /** Takes no lock: only changed by forkChild(), while the child has one thread
    */
    DLLLOCAL bool forkChildWithoutMain() const {
        return fork_child_without_main;
    }

    //! Changes the number of service threads in a child without a main thread; lck must not be held (qore#10408)
    /** A service thread is a thread of the library's asynchronous I/O that only waits for work: an I/O thread, or a
        callback worker without an item.  It has a TID, but does not keep such a child alive.  The numbers are kept in
        such a child only.

        @param delta the change

        @return true if no other thread is left: the caller then calls afterLastRelease(), holding no lock
    */
    DLLLOCAL bool addServiceThreads(int delta) {
        assert(fork_child_without_main);
        AutoLocker al(lck);
        assert(delta >= 0 || service_threads >= static_cast<unsigned>(-delta));
        service_threads += delta;
        assert(service_threads <= num_threads.load(std::memory_order_relaxed));
        return delta > 0 && num_threads.load(std::memory_order_relaxed) == service_threads;
    }

    //! wakes the threads in joinThread(); lck must not be held
    DLLLOCAL void notifyJoiners() {
        AutoLocker al(join_lck);
        join_cond.broadcast();
    }

    DLLLOCAL int releaseReserved(int tid) {
        // join_lck is held across the release and the wakeup of the joiners: the caller can be a thread that exit()
        // does not count, which then follows the whole release or counts the TID (see beginExit(); qore#8294)
        AutoLocker jl(join_lck);
        {
            AutoLocker al(lck);
            if (entry[tid].status != QTS_RESERVED) {
                return -1;
            }

            // a TID reserved for a foreign thread: the end of a foreign thread does not end the child, whose
            // application goes on with its code
#ifndef NDEBUG
            bool last =
#endif
                releaseIntern(tid, false);
            assert(!last);
        }
        join_cond.broadcast();
        return 0;
    }

    //! activates the entry of the calling thread and initializes its data
    /** The thread's data for its Program is set up after the lock has been released: it runs the Program's thread
        initialization code (user code), which must not run with the thread list locked
    */
    DLLLOCAL void activate(int tid, pthread_t ptid = pthread_self(), QoreProgram* p = nullptr, bool foreign = false,
            int flags = QTF_NONE);

    DLLLOCAL void setStatus(int tid, int status) {
        AutoLocker al(lck);
        assert(entry[tid].status != status);
        entry[tid].status = status;
    }

    //! Marks a thread as joined so cleanup() will not call pthread_detach()
    DLLLOCAL void setJoined(int tid) {
        AutoLocker al(lck);
        entry[tid].joined = true;
    }

    DLLLOCAL void deleteData(int tid);

    //! deletes the calling thread's data and releases its TID
    /** @param tid the calling thread's TID
        @param foreign true for a foreign thread, whose end does not end a child without a main thread (see
        releaseIntern())
    */
    DLLLOCAL void deleteDataRelease(int tid, bool foreign = false);

    //! waits until the thread with the given TID has left the thread list
    /** @param tid the TID of the thread to wait for
        @param timeout_ms the maximum time to wait in milliseconds; a negative value waits without a limit
        @param xsink for the exception raised when the wait is interrupted or the current thread is the one given

        @return 0 if the thread has terminated (also if no such thread is running), ETIMEDOUT if the timeout expired
        first, or -1 if an exception was raised

        The wait ends when the TID is released, i.e. when the thread is no longer in the list returned by
        thread_list() and no longer counted by num_threads(); a thread that later gets the same TID is not waited for.
    */
    //! @param vis if not nullptr, the visibility of the calling code: a thread that it may not see is not joined,
    //! decided under the same lock as the join (qore#6750)
    //! @return 0 if the thread has terminated, ETIMEDOUT, -1 for an exception, or -2 if \a vis does not show it
    DLLLOCAL int joinThread(int tid, int64 timeout_ms, ExceptionSink* xsink,
        const QoreThreadVisibility* vis = nullptr);

    //! Returns true if the TID belonged to a thread of the parent that does not exist in this child of fork()
    /** Such a TID is never given out again in the process (see forkChild()), so a TID recorded in an object's state
        (the holder of a lock) that is vanished was recorded by a thread that does not exist; see
        design/fork-handlers.md, "What the child repairs".  Takes no lock: the TIDs are only recorded by the child
        handler of fork(), while no other thread runs, and never removed.
    */
    DLLLOCAL bool vanished(int tid) const {
        return tid > 0 && tid < MAX_QORE_THREADS && ((vanished_tids[tid >> 6] >> (tid & 63)) & 1);
    }

    //! returns true if the thread that had the given release count has been released; acquires lck
    DLLLOCAL bool released(int tid, uint64_t count) {
        AutoLocker al(lck);
        return entry[tid].available() || entry[tid].release_count != count;
    }

    DLLLOCAL void deleteDataReleaseSignalThread();

    DLLLOCAL int activateReserved(int tid) {
        AutoLocker al(lck);

        if (entry[tid].status != QTS_RESERVED) {
            return -1;
        }

        entry[tid].activate(tid, pthread_self(), nullptr, true);
        return 0;
    }

#ifdef DEBUG
    //! Test hook: the next thread takes the given TID if it is free then, so that a test can make a TID be reused
    //! (qore#6750)
    DLLLOCAL void dbgSetNextTid(int tid) {
        AutoLocker al(lck);
        dbg_next_tid = tid;
    }
#endif

    DLLLOCAL unsigned getNumThreads() const {
        return num_threads.load(std::memory_order_relaxed);
    }

    //! Marks the process as exiting (qore_exiting) and returns the number of threads, under the locks (qore#8294)
    /** exit() decides with the count whether it may call libc exit(), which runs the static destructors.  It closes
        the exit admission gate first (thread.cpp), under whose lock a thread that is not counted allocates its TID, so
        every such TID is allocated, and counted here, or refused by the gate.

        join_lck is taken too (before lck, in the lock order): a foreign thread releases its TID and wakes the joiners
        with join_lck held (deleteDataRelease(), releaseReserved()), so a release that is not counted here has also
        ended its use of join_lck and join_cond, which are static objects that libc exit() destroys.
    */
    DLLLOCAL unsigned beginExit();

    //! Posts a cross-thread release of a scoped thread value to the owning thread \a tid if still active
    DLLLOCAL void postCrossThreadScopedValueRelease(int tid, int64_t token);

    //! acquires the lock before fork() (see QoreForkHandlers.h)
    DLLLOCAL void forkPrepare() {
        lck.lock();
        // decided in the forking thread before fork(): its child has no main thread if it is not the main thread, or if
        // this process has none
        fork_thread_not_main = qore_fork_thread_is_not_main(fork_child_without_main);
    }

    //! releases the lock in the parent after fork()
    DLLLOCAL void forkParent() {
        lck.unlock();
    }

    //! leaves only the forking thread's entry in a child created with fork(), and initializes the lock again
    /** @param tid the forking thread's TID, or a negative value if it has none
    */
    DLLLOCAL void forkChild(int tid);

    //! Returns the call stacks of the threads visible with \a vis (qore#6750)
    DLLLOCAL QoreHashNode* getAllCallStacks(const QoreThreadVisibility& vis);

    //! Returns true if the thread with the TID is visible with \a vis; call with lck held (qore#6750)
    /** @param tid a TID in use
        @param vis the visibility of the calling code
        @param by_frame if not nullptr, set to true if the thread is visible only because it runs code of the scope
        Program, whose call stack is then cut below that code
    */
    DLLLOCAL bool visibleLocked(int tid, const QoreThreadVisibility& vis, bool* by_frame = nullptr) const;

    //! Returns true if code with \a vis sees a thread that the given code started (the creator rule; qore#6750)
    DLLLOCAL static bool creatorVisible(const QoreThreadCreator& creator, const QoreThreadVisibility& vis);

    //! Returns the visibility of every thread of the list with \a vis, indexed by TID; call with lck held (qore#6750)
    /** The call stacks of the threads that are visible only if they run code of the scope Program are walked
        together, with one memory barrier for all of them (see stackRunsProgram()), so that a call costs the caller
        no more than one walk of the stacks, and the threads that it walks no more than a pop that waits for it

        @param vis the visibility of the calling code
        @param by_frame set, for each TID, to true if the thread is visible only because it runs code of the scope
        Program
        @return the visible TIDs, in the order of the list
    */
    DLLLOCAL std::vector<int> visibleTids(const QoreThreadVisibility& vis, std::vector<bool>& by_frame) const;

    //! Build the callstack-element hash for a frame
    DLLLOCAL static QoreHashNode* getCallStackHash(const QoreStackLocation& loc);

    DLLLOCAL static QoreHashNode* getCallStackHash(qore_call_t type, const std::string& code,
        const QoreProgramLocation& loc);

    //! Returns the call stack from the given location outward
    /** @param stack_location the innermost location
        @param cut_pgm_id if not 0, only the frames of code of the Program with this ID are given, none if no frame is
        (qore#6750)
    */
    DLLLOCAL QoreListNode* getCallStack(const QoreStackLocation* stack_location,
        qore_program_id_t cut_pgm_id = 0) const;

    //! Returns the call stack of another thread, or nullptr if it is empty
    /** @param td the thread's data, which the caller keeps in place by holding lck

        Each thread publishes its own stack without any lock; this makes the thread wait at its next pop until the
        walk has finished, so that no location the walk can reach is destroyed underneath it.  Only that thread
        waits, and only if it pops during the walk.  If both are needed, lck is acquired before the thread's
        stack_walk_lck, as here.
    */
    DLLLOCAL QoreListNode* walkCallStack(ThreadData* td, qore_program_id_t cut_pgm_id = 0) const;

    //! Returns true if a frame of the call stack of another thread is code of the Program with the ID (qore#6750)
    /** @param td the thread's data, which the caller keeps in place by holding lck; walked as in walkCallStack()
        @param pgm_id the ID of the Program
    */
    DLLLOCAL bool stackRunsProgram(ThreadData* td, qore_program_id_t pgm_id) const;

    DLLLOCAL QoreHashNode* getParentCallerLocation(const QoreStackLocation* stack_location, size_t offset) const;

    //! Check if the given thread has cancellation requested (lock-free, atomic read)
    /** seq_cst pairs with seq_cst on the cancel side and is required for the Dekker-style
        lost-wakeup race in qore_cancellable_poll() (where the waiter's store of waiting_fd and load of
        cancel_requested must be in the same total order as the canceller's store of cancel_requested and load of
        waiting_fd).  On x86 this is free; on weak-memory architectures it adds a fence per check, which is
        negligible at the rate cancellation points are traversed.
    */
    DLLLOCAL bool isCancelRequested(int tid) const {
        return getCancelBits(tid);
    }

    //! Returns the pending cancellation request bits of the given thread (lock-free); see isCancelRequested()
    DLLLOCAL unsigned getCancelBits(int tid) const {
        return (tid >= 0 && tid < MAX_QORE_THREADS) ? entry[tid].cancel_requested.load(std::memory_order_seq_cst)
            : 0;
    }

    //! Returns the word of the cancellation request bits of the given thread that getCancelBits() reads, or nullptr
    //! for an invalid TID
    /** For the inline cancellation poll of native code (see QoreCancelPollWords); the entry is never freed, so the
        address is always valid, and it is the thread's own while the thread has the TID
    */
    DLLLOCAL const std::atomic<unsigned>* getCancelWord(int tid) const {
        return (tid >= 0 && tid < MAX_QORE_THREADS) ? &entry[tid].cancel_requested : nullptr;
    }

    //! Sets the sandbox limit bit of the given threads and wakes them if they are blocked; acquires lck
    /** Called by the sandbox watchdog when a call budget expires (see design/sandbox-resource-limits.md); a TID
        whose thread has meanwhile left the call (or ended) gets a spurious bit, which the thread clears at its next
        cancellation point (see clearSandboxLimit())
    */
    DLLLOCAL void requestSandboxLimit(const std::vector<int>& tids);

    //! Sets the sandbox limit bit of one thread and wakes it if it is blocked; acquires lck; never throws
    DLLLOCAL void requestSandboxLimit(int tid);

    //! Sets the sandbox limit bit of the current thread without a lock and wakes its own descriptor wait; never throws
    /** For a limit that the thread itself crosses while it runs, as a memory charge, which an allocation makes
        wherever it happens, also while lck is held (as the reason of a cancellation request in cancelThread()), so
        taking lck here would deadlock (qore#9440).  Its entry cannot be released while it runs, and it clears the bit
        itself, under lck (clearSandboxLimit()), so the atomic store needs no lock.

        The thread can still be about to block: a module that registered its wakeup descriptor for its own event loop
        (qore_cancel_wakeup_register()) and charges memory before it polls must be woken, as a request of another
        thread would wake it (requestSandboxLimit()).  The descriptor is signalled here without lck: the thread
        itself is the only one that sets or clears its waiting descriptor and closes its wakeup channel, and the
        signal is a write that allocates nothing.  A condition wait is not woken here (wakeCondWaiter() takes the
        condition waker's lock, and its queue allocates); the only point where the thread can charge memory between
        its last check for a request and its condition wait, the caller's \c before_block function, is followed by a
        check of its own in qore_cond_wait_cancellable_intern().

        @param tid the current thread's TID
    */
    DLLLOCAL void requestSandboxLimitSelf(int tid) {
        assert(tid > 0 && tid < MAX_QORE_THREADS);
        // seq_cst pairs with the waiter side exactly as in cancelThread()
        entry[tid].cancel_requested.fetch_or(QCR_SANDBOX_LIMIT, std::memory_order_seq_cst);
        closeStackGuard(tid);
        // a wait registered before the request must see it: either its check after the registration sees the bit,
        // or this signal wakes the poll
        signalWaitingFd(tid, true);
    }

    //! Sets the sandbox limit bit of every thread that is charged to one of the given memory accounts; acquires lck
    /** Each of them looks for the limit at its next cancellation point, and clears the bit if none of its own is
        exceeded.  Waits are not woken: a thread that waits uses no memory, and the memory can be freed before the wait
        ends.  Never throws

        @param mask the bits of the accounts (QoreSandboxMemoryAccount::getMask())
    */
    DLLLOCAL void requestSandboxMemoryLimit(uint64_t mask);

    //! Records the memory accounts that the current thread is charged to; takes no lock
    /** A thread looks at its limits after this when it continues a call (QoreSandboxBudgetStack::flagOverLimit()), so
        that either it sees the exceeded limit, or the thread that found it sees the accounts
    */
    DLLLOCAL void setSandboxAccounts(int tid, uint64_t mask) {
        assert(tid >= 0 && tid < MAX_QORE_THREADS);
        entry[tid].sandbox_accounts.store(mask, std::memory_order_seq_cst);
    }

    //! Makes the next stack check of the thread look for a sandbox limit or an interrupt (ThreadData::stack_guard)
    /** Called after the request was made, with lck held or for the current thread; takes no lock
    */
    DLLLOCAL void closeStackGuard(int tid);

    //! Clears the current thread's sandbox limit bit unless one of its budgets has expired; acquires lck
    /** The budgets are checked under lck: the watchdog sets a budget's expired flag before it takes lck to set the
        bits, so a budget expiring concurrently is either seen here or sets the bit again afterwards.

        @param tid the current thread's TID
        @param budgets the current thread's call budgets

        @return true if the bit was cleared, false if it stays set
    */
    DLLLOCAL bool clearSandboxLimit(int tid, const QoreSandboxBudgetStack& budgets);

    //! Sets the cancellation scope bit of a thread and wakes it if it is blocked; acquires lck; never throws
    /** Called by the requester of a scope once its state is REQUESTED.

        @param tid the scope owner's TID
        @param serial the release count of the TID when the scope was created: a thread that has the TID since then is
        not the owner, and gets no bit

        @return 0 if the bit was set, -1 if the owner no longer runs
    */
    DLLLOCAL int requestScopeCancel(int tid, uint64_t serial);

    //! Makes and publishes the request of a cancellation scope of a thread that the calling code sees; acquires lck
    /** The visibility is decided under the lock with which the request is made, as in cancelThread() (qore#10133,
        qore#6750): the thread cannot leave the code that makes it visible in between, nor can its TID be reused.
        Never throws.

        @param scope the scope; the calling thread is not its owner
        @param reason the reason of the request (the reference is taken), or nullptr for the scope's own reason
        @param vis what the calling code sees

        @return 1 if this call made the request, 0 if the scope had been requested or released or its owner no longer
        runs, -1 if the calling code does not see the owner: then nothing is changed
    */
    DLLLOCAL int requestVisibleScopeCancel(qore_cancel_scope& scope, QoreStringNode* reason,
            const QoreThreadVisibility& vis);

    //! Clears the current thread's cancellation scope bit unless one of its linked scopes is requested; acquires lck
    /** The scopes are checked under lck: a requester sets the state of a scope to REQUESTED before it takes lck to set
        the bit, so a request made concurrently is either seen here or sets the bit again afterwards.

        @param tid the current thread's TID
        @param td the current thread's data

        @return true if the bit was cleared, false if it stays set
    */
    DLLLOCAL bool clearScopeCancel(int tid, const ThreadData* td);

    //! Sets the cancellation scope bit of a thread that runs and wakes it; lck must be held
    DLLLOCAL void setScopeCancelLocked(int tid);

    //! Registers the condition and mutex the current thread is about to block on in a cancellable wait
    /** The caller holds \a m and must check for a cancellation request after this returns and before it blocks,
        with \a m still held.

        @return 0 for success, -1 if the condition waker thread could not be started (errno is set)
    */
    /** @param limits_only true if only a sandbox limit is to wake the wait (see ThreadEntry::waiting_limits_only)
    */
    /** @param cond the condition, woken with \a broadcast
        @param broadcast wakes every waiter of \a cond; called with no lock held, after \a m has been held
    */
    DLLLOCAL int registerCondWait(int tid, void* cond, QoreCondBroadcastFn broadcast, pthread_mutex_t* m,
            bool limits_only = false);

    //! Clears the current thread's registration after its wait has ended; the caller holds \a m
    /** If a wakeup for the thread is still with the condition waker thread, \a m is released while it completes and
        then reacquired, so that the condition and mutex are no longer used by any other thread when this returns.
    */
    DLLLOCAL void unregisterCondWait(int tid, pthread_mutex_t* m);

    //! Wakes the thread if it is blocked, or about to block, in a cancellable condition wait
    /** Called after the request flag has been set.  If the thread's mutex can be taken at once, the thread is not
        between its check for the request and its wait, so a broadcast cannot be lost; otherwise the condition waker
        thread acquires the mutex (which the waiter releases when it blocks) and then broadcasts.  Never blocks.
    */
    /** @param limit true for a sandbox limit, which also wakes a wait registered with \a limits_only
    */
    DLLLOCAL void wakeCondWaiter(int tid, bool limit = false);

    //! Wakes every thread blocked in a cancellable wait (condition or descriptor)
    /** Used by SandboxManager::requestInterrupt().  Spurious wakeups for threads in other programs are harmless
        (they re-check their own program's interrupt state and resume waiting).
    */
    DLLLOCAL void wakeAllWaiters();

    //! Returns the current thread's cancellation wakeup channel, creating it if necessary
    /** @param tid the current thread's TID

        @return the descriptor to poll for readability, or -1 if the channel could not be created (errno is set)

        A channel inherited from the parent process over fork() is abandoned and replaced, so that a child never
        shares its wakeup channel with its parent.  The descriptor is close-on-exec.
    */
    DLLLOCAL int getCancelWakeupFd(int tid);

    //! Calls ThreadEntry::renewCancelWakeup() for the current thread with lck held
    DLLLOCAL int renewCancelWakeupFd(int tid);

    //! Signals the wakeup channel of a thread blocked in qore_cancellable_poll(), if any
    /** lck must be held for another thread; the current thread may signal its own channel without it
        (requestSandboxLimitSelf()), as only the thread itself changes its waiting descriptor and wakeup channel

        @param limit true for a sandbox limit, which also wakes a wait registered with \a limits_only
    */
    DLLLOCAL void signalWaitingFd(int tid, bool limit = false);

    //! Records that the current thread is about to open a file with qore_cancellable_openat()
    /** seq_cst as in setCurrentWaitingFd(): the thread checks for a request after this store and before the open()

        @param limits_only true if only a sandbox limit is to end the open()
    */
    DLLLOCAL void setCurrentOpen(int tid, bool limits_only) {
        assert(tid >= 0 && tid < MAX_QORE_THREADS);
        assert(!entry[tid].open_signalled);
        entry[tid].in_open.store(limits_only ? QIO_LIMITS_ONLY : QIO_ANY, std::memory_order_seq_cst);
#ifdef DEBUG
        dbgNoteWait(tid, true);
#endif
    }

    //! Ends the record made with setCurrentOpen(); no canceller signals the thread for it after this has returned
    /** @return true if a canceller has sent the signal; it can still be on its way to the thread
    */
    DLLLOCAL bool clearCurrentOpen(int tid);

    //! Registers the current thread's wakeup channel before it blocks in a poll
    /** seq_cst pairs with the seq_cst store of the cancellation flag on the cancel side; the waiter must check
        for cancellation after this store and before it blocks.
    */
    DLLLOCAL void setCurrentWaitingFd(int tid, int fd, bool limits_only = false) {
        assert(tid >= 0 && tid < MAX_QORE_THREADS);
        assert(fd == entry[tid].wake_fd);
        // published by the seq_cst store below
        entry[tid].waiting_fd_limits_only.store(limits_only, std::memory_order_relaxed);
        entry[tid].waiting_fd.store(fd, std::memory_order_seq_cst);
#ifdef DEBUG
        dbgNoteWait(tid, true);
#endif
    }

#ifdef DEBUG
    //! Records that a thread has registered or released a cancellable wait, and wakes threads waiting for that
    DLLLOCAL void dbgNoteWait(int tid, bool in_wait);

    //! Waits until the given thread has a registered cancellable wait; returns false on timeout
    DLLLOCAL bool dbgWaitForWait(int tid, int64 timeout_ms);

    //! Returns the lock of dbgNoteWait(), for dbg_fork_while_thread_wait_lock_held() (debug builds)
    DLLLOCAL QoreThreadLock& dbgGetWaitLock() {
        return dbg_wait_lck;
    }

    //! Requests the cancellation of the given thread while it is blocked in a registered cancellable wait
    /** Returns false if the thread has no registered wait in \a timeout_ms or the request cannot be made
    */
    DLLLOCAL bool dbgCancelInWait(int tid, const char* reason, int64 timeout_ms);

    //! Returns the number of times cancellation requests woke waits of the given thread
    DLLLOCAL int64 dbgGetCancelWakes(int tid) const {
        assert(tid >= 0 && tid < MAX_QORE_THREADS);
        return entry[tid].dbg_cancel_wakes.load();
    }

    //! Waits for the application thread count and native thread joins in debug teardown tests
    DLLLOCAL bool dbgWaitForIdleThreads(int64 max_threads, int64 timeout_ms, ExceptionSink* xsink);

#endif

    //! Clears the current thread's registered wakeup descriptor under lck
    /** After this returns, no canceller can write to the channel any more, so draining it afterwards leaves it
        empty for the next wait.
    */
    DLLLOCAL void clearCurrentWaitingFd(int tid);

    //! Returns the thread's entry; for the thread's own wakeup registration state
    DLLLOCAL ThreadEntry& getEntry(int tid) {
        assert(tid >= 0 && tid < MAX_QORE_THREADS);
        return entry[tid];
    }

    //! Returns true if the given thread has a pending unscoped cancellation request; does not take the lock
    /** Only meaningful after @ref QCR_THREAD_CANCEL has been observed: acquire pairs with the release store in
        cancelThread(), which records the request before it sets the flag.
    */
    DLLLOCAL bool hasUnscopedCancelRequest(int tid) const {
        return tid >= 0 && tid < MAX_QORE_THREADS && entry[tid].cancel_unscoped.load(std::memory_order_acquire);
    }

    //! the function with which takeCancelRequest() asks the target thread whether a request scoped to a Program
    //! applies to it
    typedef bool (*cancel_scope_applies_t)(const ThreadData* td, qore_program_id_t scope_pgm_id);

    //! Selects the pending cancellation request to deliver to the calling thread; acquires the lock internally
    /** Must be called by the target thread itself.  The unscoped request applies if it is pending; otherwise every
        scoped request is evaluated with \a applies, and the oldest that applies is selected.  The scoped requests
        that do not apply are dropped, whatever the order of the requests; those that apply are left pending, as are
        requests made after the lock was released.  @ref QCR_THREAD_CANCEL is cleared if no request is pending any more.

        @param tid the calling thread's TID
        @param td the calling thread's data, passed to \a applies
        @param applies tells whether a request scoped to a Program applies to the calling thread
        @param reason if not nullptr, set to a reference to the reason of the request selected (nullptr if it has
        none); the caller owns it

        @return true if a request applies to the calling thread

        Does not throw.
    */
    DLLLOCAL bool takeCancelRequest(int tid, const ThreadData* td, cancel_scope_applies_t applies,
            QoreStringNode** reason);

    //! Mark a thread entry so that pthread_detach() is not called on exit
    /** Used for the main (initial) thread which is not created by pthread_create()
        and therefore should not be detached — doing so causes ASAN failures on macOS.
    */
    DLLLOCAL void markNoDetach(int tid) {
        AutoLocker al(lck);
        entry[tid].joined = true;
    }

    //! Request cancellation of a thread; acquires lock internally
    /** @param tid the thread to cancel
        @param reason optional reason string included in the \c THREAD-CANCELLED exception
        @param scope_pgm_id the program ID scoping the request, or 0 for an unscoped request

        @return 0 if the request was delivered, -1 if the thread is not active
    */
    //! @param vis if not nullptr, the visibility of the calling code: a thread that it may not see is not found,
    //! decided under the same lock as the request (qore#6750)
    DLLLOCAL int cancelThread(int tid, const char* reason, qore_program_id_t scope_pgm_id,
        const QoreThreadVisibility* vis = nullptr);

    //! Sets the lifecycle event hub of the calling background thread, so that cancellation requests are published
    /** @param tid the calling thread's TID
        @param hub the hub of the thread's Program; the thread holds a reference until it calls clearLifecycleHub()
        @param thread_id the thread's process-unique ID
        @param pgm_id the ID of the thread's Program
        @param claims set to the claim of a request already pending: it was made before the hub was set, so its
        canceller did not claim it, and the thread publishes it
    */
    DLLLOCAL void setLifecycleHub(int tid, ProgramThreadHub* hub, int64 thread_id, qore_program_id_t pgm_id,
            lifecycle_cancel_claims_t& claims);

    //! Clears the lifecycle event hub of the calling background thread once its code has ended
    /** @param tid the calling thread's TID
        @param claims set to every cancellation request claimed for the thread, which it publishes before FINISHED
    */
    DLLLOCAL void clearLifecycleHub(int tid, lifecycle_cancel_claims_t& claims);

    //! removes a published cancellation claim from the thread, if it still has it; returns true if it was removed
    /** Called by the canceller after it has published the claim, so that the claims of a thread that is cancelled
        many times (with cancellation deferred or cleared) do not accumulate

        @param tid the thread's TID
        @param thread_id the thread's lifecycle thread ID when the claim was made; a TID reused since then is left
        alone
        @param gen the generation of the claim
    */
    DLLLOCAL bool releaseLifecycleCancelClaim(int tid, int64 thread_id, uint64_t gen);

#ifdef DEBUG
    //! returns the number of cancellation claims of the thread not published by their canceller yet (debug builds)
    DLLLOCAL size_t getLifecycleCancelClaimCount(int tid);
#endif

    //! Clear cancellation for the given thread; acquires lock internally
    /** @param tid the thread
        @param scope_pgm_id 0 to discard every pending request, otherwise only the request scoped to this Program is
        discarded (a clear made by code with a sandbox scope): the unscoped request and the requests of other Programs
        stay pending
    */
    DLLLOCAL void clearCancel(int tid, qore_program_id_t scope_pgm_id = 0);

    //! Gets the name of the active thread with the given ID; returns -1 if there is no such thread; acquires lck
    /** Only defined on platforms with thread names (QORE_HAVE_THREAD_NAME)
    */
    //! @param vis if not nullptr, the visibility of the calling code: a thread that it may not see is not found,
    //! decided under the same lock as the read (qore#6750)
    DLLLOCAL int getThreadName(int tid, QoreString& str, const QoreThreadVisibility* vis = nullptr);

    //! Records that the calling thread has ended, if the entry with the given TID is still active for it; acquires
    //! lck (qore#8714)
    /** Called from the destructor of the thread end key (see qore_watch_thread_end()) of a thread that ends; uses
        only the lock and the entry, not the thread's data or any other thread-local storage, whose destructors can
        have run already

        @param tid the TID that the thread was activated with (the value of its thread end key)
        @param self the thread, which is running: no other running thread has the same \c pthread_t
    */
    DLLLOCAL void threadEnded(int tid, pthread_t self) noexcept;

#ifdef DEBUG
    //! Test hook: true if the thread with the TID is active and its end is watched (qore#8714); acquires lck
    DLLLOCAL bool dbgEndWatched(int tid);

    //! Test hook: gives the IDs saved in the active entry of the TID (its pthread_t, and its kernel thread ID on Linux)
    //! to the calling thread, as when the system gives the IDs of a thread that has ended to a new thread (qore#8714);
    //! returns false if the entry is not active; acquires lck
    DLLLOCAL bool dbgReuseThreadIds(int tid);
#endif

protected:
    //! Clears all cancellation state for the given thread; lck must be held
    DLLLOCAL void clearCancelIntern(int tid) {
        entry[tid].clearCancelState(QCR_THREAD_CANCEL);
    }

    // lock for reading the thread list
    mutable QoreThreadLock lck;
#ifdef DEBUG
    //! the TID that the next thread takes (see dbgSetNextTid()); guarded by lck
    int dbg_next_tid = 0;
#endif

    //! guards join_cond; see joinThread()
    /** cannot be lck: a cancellable wait takes lck (qore_check_cancel()) while it holds the mutex it waits with.
        Lock order: join_lck, then lck.  lck must never be held when join_lck is taken.
    */
    QoreThreadLock join_lck;
    //! broadcast with join_lck held, after lck has been released, each time a TID is released; see joinThread()
    QoreCondition join_cond;
    //! changed under the lock, read by getNumThreads() from any thread
    std::atomic<unsigned> num_threads {0};
    ThreadEntry entry[MAX_QORE_THREADS];

    tid_node* tid_head = nullptr,
        * tid_tail = nullptr;

    // current TID to be issued next
    int current_tid = 1;

    // last TID issued to avoid reusing the same TID over and over again
    int last_tid = 0;
    //! the TIDs of the threads of the parents of this process that do not exist in it; see vanished()
    uint64_t vanished_tids[(MAX_QORE_THREADS + 63) / 64] = {};

    //! returns true if the TID can be given to a new thread: it is free and is not vanished(); called with lck held
    DLLLOCAL bool assignable(int tid) const {
        return entry[tid].available() && !vanished(tid);
    }
    //! set by forkPrepare(): the thread that calls fork() is not the process's main thread (qore#7613)
    bool fork_thread_not_main = false;
    //! true in a child process that a thread other than the main thread created with fork() (qore#7613)
    bool fork_child_without_main = false;
    //! the number of threads in use that are service threads, in such a child only (see addServiceThreads())
    unsigned service_threads = 0;
    //! set when such a child ends (see afterLastRelease())
    std::atomic<bool> fork_child_ending{false};

#ifdef DEBUG
    //! guards waits for a thread's registered cancellable wait (debug builds; see dbgWaitForWait())
    QoreThreadLock dbg_wait_lck;
    //! signalled when a thread registers a cancellable wait (debug builds)
    QoreCondition dbg_wait_cond;
#endif

    //! releases the TID; returns true if it was the last TID in use in a child without a main thread (qore#7613), apart
    //! from those of service threads (qore#10408)
    /** Decided with the lock held, so that only the thread whose release left no other TID in use ends the child (see
        afterLastRelease()); a service thread stops being one before it releases its TID

        @param tid the TID to release
        @param may_end false for the TID of a foreign thread: its end does not end the child, whose application goes
        on with its code (the thread can end in that application's own cleanup)
    */
    DLLLOCAL bool releaseIntern(int tid, bool may_end = true) {
        // NOTE: cannot safely call printd here, because normally the thread_data has been deleted
        //printf("DEBUG: ThreadList.releaseIntern() TID %d terminated\n", tid);
        entry[tid].cleanup();
        ++entry[tid].release_count;
        if (tid) {
            // no thread is a service thread in any other process
            return --num_threads == service_threads && fork_child_without_main && may_end;
        }
        return false;
    }
};

DLLLOCAL extern QoreThreadList& thread_list;

//! Iterates the TIDs in use, which are the TIDs that QoreThreadList::getNumThreads() counts, with the list locked
/** Every TID that is not available is given, except TID 0 (the signal thread): an active thread, a thread that has been
    started but has not registered yet (the TID returned by background or q_start_thread()), a thread that is being
    deregistered, and a TID reserved for a foreign thread (qore#6469); only an active thread has data
    (QoreThreadList::getThreadData())
*/
class QoreThreadListIterator : public AutoLocker {
public:
    DLLLOCAL QoreThreadListIterator() : AutoLocker(thread_list.lck) {
    }

    DLLLOCAL bool next() {
        do {
            w = w ? w->next : thread_list.tid_head;
        } while (w && (!w->tid || thread_list.entry[w->tid].available()));

        return (bool)w;
    }

    DLLLOCAL unsigned operator*() const {
        assert(w);
        return w->tid;
    }

protected:
    tid_node* w = nullptr;
};

class QoreThreadDataHelper : public AutoLocker {
public:
    DLLLOCAL QoreThreadDataHelper(int tid) : AutoLocker(thread_list.lck), tid(tid) {
    }

    DLLLOCAL ThreadData* get() {
        if (tid >= 0 && tid < MAX_QORE_THREADS) {
            return thread_list.getThreadData(tid);
        }
        return nullptr;
    }

private:
    int tid;
};
#endif
