/* -*- indent-tabs-mode: nil -*- */
/*
    AsyncIoControllerPriv.cpp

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

#include <qore/Qore.h>
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreQueueIntern.h"
#include <qore/QoreSocketObject.h>
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/Http2Session.h"
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include <qore/SocketPollOperation.h>
#include "qore/intern/QoreLastAttemptPollOperation.h"
// QC_SocketPollOperation.h no longer needed — controller_notifier plumbing removed
#include "qore/intern/QC_Http2PollOperationBase.h"
#include "qore/intern/QC_Http2ClientPollOperationBase.h"
#include "qore/intern/QC_Http3ClientPollOperationBase.h"
#include "qore/intern/QC_Http3ServerPollOperation.h"
#include "qore/intern/QC_DelegatingPollOperation.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreObjectIntern.h"
// the debug-build counters of the synchronous releases (qore_dbg_sync_release_taken/refused)
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreDiagnosticOutput.h"
#include "qore/intern/qore_list_private.h"

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <fcntl.h>
#if defined(__linux__)
#include <sched.h>
#endif
#include <limits>
#include <memory>
#include <unistd.h>

//! the deadline of an operation's timeout; saturated, as the timeout can be up to the largest int (qore#6212)
static inline int64 qore_io_timeout_date_us(int64 now_us, int64 timeout_us) {
    int64 rv;
    if (__builtin_expect(__builtin_add_overflow(now_us, timeout_us, &rv), 0)) {
        return timeout_us > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
    }
    return rv;
}

extern qore_classid_t CID_QUEUE;
extern QoreClass* QC_QUEUE;

extern qore_classid_t CID_ASYNCIOCONTROLLER;
extern QoreClass* QC_ASYNCIOCONTROLLER;

static const QoreTypeInfo* async_io_get_socket_poll_result_queue_type_info() {
    type_vec_t args;
    args.push_back(hashdeclSocketPollResultInfo->getTypeInfo(false));
    return QC_QUEUE->getTypeInfo(args, false);
}

static QoreObject* async_io_new_socket_poll_result_queue_object(Queue* queue) {
    QoreObject* obj = new QoreObject(QC_QUEUE, getProgram(), queue);
    obj->setInstantiatedTypeInfo(async_io_get_socket_poll_result_queue_type_info());
    return obj;
}

static int qore_socket_poll_events_from_controller_events(int events) {
    int rv = 0;
    if (events & QORE_EV_READ) {
        rv |= SOCK_POLLIN;
    }
    if (events & QORE_EV_WRITE) {
        rv |= SOCK_POLLOUT;
    }
    if (events & QORE_EV_ERROR) {
        rv |= SOCK_POLLERR;
    }
    return rv;
}

int qore_async_io_deadline_to_poll_timeout_ms(int64 deadline_us, int64 now_us) {
    if (deadline_us <= now_us) {
        return 0;
    }

    // Unsigned subtraction avoids signed overflow for the full int64 input
    // range while preserving the mathematical difference after deadline > now.
    uint64_t remaining_us = static_cast<uint64_t>(deadline_us) - static_cast<uint64_t>(now_us);
    uint64_t timeout_ms = remaining_us / 1000 + (remaining_us % 1000 != 0);
    return timeout_ms > static_cast<uint64_t>(std::numeric_limits<int>::max())
        ? std::numeric_limits<int>::max()
        : static_cast<int>(timeout_ms);
}

// --- Global singleton state ---
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> aio_singleton_lock_storage;
static QoreThreadLock& aio_singleton_lock = aio_singleton_lock_storage.value;
static AsyncIoControllerPriv* aio_singleton = nullptr;
static QoreObject* aio_singleton_obj = nullptr;

namespace {
//! the fork handler of the default controller (see QoreForkHandlers.h)
/** The controller's I/O threads and workers do not exist in a child created with fork(), and on Linux its descriptors
    are shared with the parent: the child abandons it (see AsyncIoControllerPriv::forked()) and creates a new one when
    it is first needed.  Objects that keep the parent's controller fail with ASYNC-IO-ERROR in the child.
*/
class AsyncIoSingletonForkHandler : public QoreForkHandler {
public:
    AsyncIoSingletonForkHandler() : QoreForkHandler(QFLR_ASYNC_IO_SINGLETON, "async_io_singleton") {
    }

    void prepare() noexcept override {
        aio_singleton_lock.lock();
    }

    void parent() noexcept override {
        aio_singleton_lock.unlock();
    }

    void child() noexcept override {
        // not freed: the controller of the parent cannot be stopped or destroyed in the child
        aio_singleton = nullptr;
        aio_singleton_obj = nullptr;
        // held by this thread since prepare(): released (issue #6817)
        aio_singleton_lock.unlock();
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<AsyncIoSingletonForkHandler> aio_singleton_fork_handler;
}

//! Program cleanup callback: cancel all async I/O operations belonging to the program being destroyed
/** Called from qore_program_private::waitForTerminationAndClear() BEFORE clearNamespaceData(),
    so type info is still valid and callbacks can execute safely.
*/
static void aio_program_cleanup(QoreProgram* pgm) {
    AsyncIoControllerPriv* ctrl;
    {
        AutoLocker al(aio_singleton_lock);
        ctrl = aio_singleton;
        if (ctrl) {
            ctrl->ref();
        }
    }
    if (ctrl) {
        ExceptionSink xsink;
        ctrl->cancelByProgram(pgm, &xsink);
        ctrl->deref(&xsink);
    }
}

AsyncIoControllerPriv* qore_get_async_io_controller_if_exists() {
    AutoLocker al(aio_singleton_lock);
    if (aio_singleton) {
        aio_singleton->ref();
    }
    return aio_singleton;
}

QoreObject* qore_get_async_io_controller_obj(ExceptionSink* xsink) {
    {
        AutoLocker al(aio_singleton_lock);
        if (aio_singleton_obj) {
            aio_singleton_obj->ref();
            return aio_singleton_obj;
        }
    }
    // Lazy-create singleton with autostop=True; it is created without the lock, as its constructor reads the
    // environment and creates descriptors, and published below unless another thread published one meanwhile
    ReferenceHolder<AsyncIoControllerPriv> holder(new AsyncIoControllerPriv(true, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    holder->setExternalLifecycleThreads();
    AutoLocker al(aio_singleton_lock);
    if (aio_singleton_obj) {
        // the controller created here is freed by the holder after the lock has been released
        aio_singleton_obj->ref();
        return aio_singleton_obj;
    }
    aio_singleton = *holder;
    QoreObject* obj = new QoreObject(QC_ASYNCIOCONTROLLER, nullptr, holder.release());
    // the singleton is shared by every Program: no code can change its members (qore#6749)
    qore_object_mark_process_constant(obj);
    aio_singleton_obj = obj;
    // Register cleanup callback to cancel operations when QorePrograms are destroyed
    qore_register_program_cleanup_callback(aio_program_cleanup);
    // Return an extra ref for the caller
    obj->ref();
    return obj;
}

void qore_async_io_controller_pre_cleanup() {
    // Early shutdown: drop any cross-module QoreObject references held by the
    // singleton before QMM.delUser() runs. Without this, user-module classes
    // (e.g., Logger-module LoggerWrapper, or a user-supplied timer callback
    // target) stay pinned by the singleton's state through module teardown
    // and their parse trees leak.
    //
    // The singleton itself is NOT stopped here — it must remain alive during
    // user-module teardown so per-program aio_program_cleanup callbacks can
    // still call cancelByProgram() on it. Full stop happens later, in
    // qore_async_io_controller_cleanup(), after all modules are torn down.
    AsyncIoControllerPriv* priv;
    {
        AutoLocker al(aio_singleton_lock);
        priv = aio_singleton;
        if (priv) {
            priv->ref();
        }
    }
    if (!priv) {
        return;
    }
    ExceptionSink xsink;
    // Drop logger QoreObject (may be a user-module LoggerWrapper/StdoutAppender etc.)
    priv->setLogger(nullptr, &xsink);
    // Drop timer callback + any timer user data (values may hold QoreObject refs)
    priv->clearCrossModuleRefs(&xsink);
    priv->deref(&xsink);
    if (xsink) {
        xsink.clear();
    }
}

void qore_async_io_controller_cleanup() {
    QoreObject* obj;
    AsyncIoControllerPriv* priv;
    {
        AutoLocker al(aio_singleton_lock);
        obj = aio_singleton_obj;
        priv = aio_singleton;
        aio_singleton_obj = nullptr;
        aio_singleton = nullptr;
    }
    if (priv) {
        ExceptionSink xsink;
        priv->stopClear(&xsink);
    }
    if (obj) {
        ExceptionSink xsink;
        obj->deref(&xsink);
    }
}

//! Thread-local flag: true when running on the async I/O thread.
//! Used to detect re-entrant calls from Qore object destructors triggered during
//! callback cleanup on the I/O thread.  Synchronous waits (waitCancel, cancelByOwner)
//! must be avoided on the I/O thread to prevent deadlock.
static thread_local bool on_async_io_thread = false;

//! Thread-local index of the current I/O thread into AsyncIoControllerPriv::io_threads.
//! -1 when not on an I/O thread.  Used by cancelByOwner/cancelByProgram to access
//! the current thread's own cache directly (safe — I/O-thread-local invariant) while
//! dispatching to other threads' caches via cmdq (avoids cross-thread cache races).
static thread_local int current_io_thread_idx = -1;

//! True while an I/O thread processes a command created by the module cleanup or by work that it handed over
/** See AsyncIoControllerPriv::Command::module_cleanup_delegate and AsyncIoControllerPriv::doCancelIntern()
*/
static thread_local bool io_command_module_cleanup_delegate = false;

// true while the current thread runs the work of an operation that the module cleanup canceled (its abort(), its
// onComplete(), the release of its references), or cancels such operations for the cleanup: such work cannot start
// new asynchronous work (see AsyncIoControllerPriv::checkModuleCleanupNewWork(), qore#7027)
static thread_local bool module_cleanup_async_callback = false;

namespace {
//! sets module_cleanup_async_callback for the processing of one work item
class ModuleCleanupAsyncCallbackHelper {
public:
    ModuleCleanupAsyncCallbackHelper(bool set) : prev(module_cleanup_async_callback) {
        module_cleanup_async_callback = prev || set;
    }

    ~ModuleCleanupAsyncCallbackHelper() {
        module_cleanup_async_callback = prev;
    }

private:
    bool prev;
};
}

namespace {
//! Sets io_command_module_cleanup_delegate for the processing of one command
class IoCommandModuleCleanupDelegateHelper {
public:
    IoCommandModuleCleanupDelegateHelper(bool delegate) : prev(io_command_module_cleanup_delegate) {
        io_command_module_cleanup_delegate = delegate;
    }

    ~IoCommandModuleCleanupDelegateHelper() {
        io_command_module_cleanup_delegate = prev;
    }

    IoCommandModuleCleanupDelegateHelper(const IoCommandModuleCleanupDelegateHelper&) = delete;
    IoCommandModuleCleanupDelegateHelper& operator=(const IoCommandModuleCleanupDelegateHelper&) = delete;

private:
    bool prev;
};
}

//! true while the current thread creates the context of an I/O thread, whose command queue keeps a placeholder
//! command (MpscQueue's sentinel node) for as long as it exists: it is not work of the module cleanup, which would
//! wait for it forever when it creates the controller itself (a destructor that submits the first operation of the
//! process at its end) or sets the number of I/O threads
static thread_local bool io_command_placeholder = false;

#ifdef DEBUG
thread_local constinit bool AsyncIoControllerPriv::AsyncOpCompletion::dbg_fail_alloc = false;
#endif

namespace {
//! sets io_command_placeholder while the context of an I/O thread is created
class IoCommandPlaceholderHelper {
public:
    IoCommandPlaceholderHelper() : prev(io_command_placeholder) {
        io_command_placeholder = true;
    }

    ~IoCommandPlaceholderHelper() {
        io_command_placeholder = prev;
    }

private:
    bool prev;
};
}

bool AsyncIoControllerPriv::commandModuleCleanupDelegation() {
    // also a command that an I/O thread creates while it processes a command of the cleanup (qore#6928); not the
    // placeholder of a command queue (see io_command_placeholder)
    return !io_command_placeholder && (io_command_module_cleanup_delegate || qore_module_cleanup_delegation());
}

//! Thread-local pointer to the controller that owns the current I/O thread; nullptr when not on an I/O thread.
/** @ref current_io_thread_idx is an index into this controller's I/O threads only, so code that acts on the calling
    thread's own cache must also check that the thread belongs to the controller it is acting on (see
    AsyncIoControllerPriv::ownIoThreadIndex()).
*/
static thread_local const AsyncIoControllerPriv* current_io_controller = nullptr;

//! True for the duration of the Phase 2 batch loop in ioThread() — i.e., while
//! any op's continuePoll() is being driven from the @c ops_to_poll snapshot.
//! The batch snapshot holds raw @c spop_base / @c spop_obj pointers captured
//! from the cache before the loop, so cache mutation during the loop (direct
//! erase + PollInfo::cleanup) produces dangling pointers for the remaining
//! iterations → use-after-free at @c spop_base->needsWorkerDispatch() on the
//! next entry.  @ref cancelByKey's I/O-thread direct path checks this flag and
//! defers via cmdq when set so the erase+cleanup runs safely after the batch
//! has been discarded.  This makes cancel-from-within-continuePoll safe for any
//! caller.
static thread_local bool inside_continue_poll_batch = false;

namespace {
//! Sets the operation that the async I/O thread works for while it runs C++ code of the operation
/** No sandbox context is applied there, as no Qore code runs.  The exceptions are raised for the submitter of the
    operation (qore#7232), the accesses refused to it count for the submitter (qore#10461), and what the code gives up
    is released for the submitter: see getContext().
*/
class AsyncIoWorkScope {
public:
    /** @param ctx the context of the operation's submitter; it is kept, as the code can end its own operation
        @param access_refusals where the refused accesses are counted for the submitting thread if \a ctx does not say
        it (qore#10461); can be empty
    */
    AsyncIoWorkScope(const AsyncIoSandboxContext& ctx,
            const std::shared_ptr<QoreAccessRefusalCounts>& access_refusals)
            : ctx(ctx), submitter(ctx, access_refusals), previous(current) {
        current = this;
    }

    ~AsyncIoWorkScope() {
        current = previous;
    }

    AsyncIoWorkScope(const AsyncIoWorkScope&) = delete;
    AsyncIoWorkScope& operator=(const AsyncIoWorkScope&) = delete;

    //! Returns the context that a reference is released with that the running code gives up
    /** On an async I/O thread that of the submitter of the operation that it works for, else that of the code that runs

        @throw std::bad_alloc no memory for the context of the running code
    */
    static AsyncIoSandboxContext getContext() {
        return on_async_io_thread && current ? current->ctx : capture_async_io_sandbox_context();
    }

private:
    const AsyncIoSandboxContext ctx;
    QoreSubmitterScope submitter;
    const AsyncIoWorkScope* previous;

    static thread_local constinit const AsyncIoWorkScope* current;
};

thread_local constinit const AsyncIoWorkScope* AsyncIoWorkScope::current = nullptr;
}

//! Owner of the poll op whose continuePoll() is currently executing on this
//! (worker) thread, or empty when not inside a dispatched continuePoll().
//! submit() captures this into the new op's inherited_owner so that
//! cancelByOwner() of the parent op also cancels async work the
//! continuePoll() spawned (e.g. a nested blocking waitForNotifier()),
//! making such operations promptly interruptible on cancel/shutdown.
static thread_local std::string current_continue_poll_owner;

//! True while a dispatcher worker is executing a Qore poll operation's continuePoll().
/** Sync socket APIs are illegal here as well as on the I/O thread: they can
    create nested controller waits on the same fd and corrupt/delay the parent
    poll registration.
*/
static thread_local bool in_async_continue_poll_worker = false;

//! The controller for which this (worker) thread runs a Qore poll operation's continuePoll(), or null
/** The thread holds that controller's qore_continue_poll_lock then, so no other Qore poll operation of the controller
    can make progress until the call returns; only compared, never dereferenced (see
    AsyncIoControllerPriv::onOwnIoExecutionPath())
*/
static thread_local const AsyncIoControllerPriv* current_continue_poll_controller = nullptr;

//! True on a callback worker thread of the dispatcher (set by workerLoop())
/** Read by waitForOwnerIdle(), so that a re-entrant flushCallbacksByOwner(), reached from a destructor that runs inside
    a callback or inside a deref's destructor chain when it drops an object's last reference, returns immediately
    instead of blocking.  A callback worker can NEVER safely block in waitForOwnerIdle(): it would wait for its own
    still-counted item, and/or for sibling callbacks for the same owner that are blocked on a lock held by this worker's
    own call chain.  Also returned by AsyncIoController::onCallbackWorker().
*/
static thread_local bool on_callback_worker = false;

//! The place of the timer whose callback this thread runs among the timers of its sandbox, or nullptr
/** Kept until the callback has returned, unless a timer that the callback adds takes it over: a timer that is set again
    in its callback, as most of them are, is never refused, also if the sandbox has reached its limit
*/
static thread_local constinit QoreAsyncQueueSlotPtr* running_timer_slot = nullptr;

//! A cancelByProgram() call in progress on this thread (see AsyncIoControllerPriv::stop())
/** An abort() that cancelByProgram() runs can call stop(), which must not wait for the calls that it runs in
*/
struct AsyncIoProgramCancelFrame {
    const AsyncIoControllerPriv* ctrl;
    const AsyncIoProgramCancelFrame* prev;
};
//! The innermost cancelByProgram() call in progress on this thread
static thread_local const AsyncIoProgramCancelFrame* program_cancel_top = nullptr;

//! Returns the number of cancelByProgram() calls of the controller in progress on this thread
static int qore_async_io_own_program_cancels(const AsyncIoControllerPriv* ctrl) {
    int count = 0;
    for (const AsyncIoProgramCancelFrame* frame = program_cancel_top; frame; frame = frame->prev) {
        if (frame->ctrl == ctrl) {
            ++count;
        }
    }
    return count;
}

//! The dispatcher lane whose active_processing count, as a callback that waitForIdle() waits for (not a continuePoll()
//! dispatch), includes the item that this worker thread processes; null when the thread processes no such item
/** Read by QoreCallDispatcher::waitForIdle(), which does not wait for the calling worker's own callback: it ends only
    when the wait has returned (qore#6508).  Set and cleared under the lane's lock with the count.
*/
static thread_local QoreCallDispatchLane* counted_callback_lane = nullptr;

//! The owner for which the callback counts that counts for counted_callback_lane, or null; set and cleared with it
/** Points to the key of the owner's entry in active_per_owner, which stays while the callback is counted in it: until
    the references of the item have been released, as counted_callback_lane; read by
    AsyncIoControllerPriv::waitOutsideCallback() for the flushes that wait for the callbacks of an owner (qore#8182)
*/
static thread_local const std::string* counted_callback_owner = nullptr;

//! True as long as the item of that callback counts in the items of the owner too
/** The worker takes the item out of that count before it releases the item's references (see
    QoreCallDispatchTypes::OutsideWait::item_counted)
*/
static thread_local bool counted_callback_item = false;

//! The waits outside the flushes of one thread that the callback of this (worker) thread has registered, innermost
//! last (see AsyncIoControllerPriv::waitOutsideCallback(), qore#8182); each names another flushing thread
static thread_local std::vector<QoreCallDispatchTypes::OutsideWaitIterator> outside_wait_stack;

bool qore_on_async_io_thread() {
    return on_async_io_thread;
}

AsyncIoControllerPriv* qore_current_async_io_controller() {
    return const_cast<AsyncIoControllerPriv*>(current_io_controller);
}

int AsyncIoControllerPriv::ownIoThreadIndex() const {
    return current_io_controller == this ? current_io_thread_idx : -1;
}

bool qore_in_async_io_continue_poll_worker() {
    return in_async_continue_poll_worker;
}

bool AsyncIoControllerPriv::onOwnIoExecutionPath() const {
    return current_io_controller == this || current_continue_poll_controller == this;
}

#ifdef DEBUG
bool qore_set_async_io_thread_for_test(bool value) {
    bool old = on_async_io_thread;
    on_async_io_thread = value;
    return old;
}
#endif

//! Returns a monotonic-clock timestamp in microseconds (for internal deadline arithmetic).
/** All controller-internal deadlines (PollInfo::timeout_date_us, poll_timeout_deadline_us,
    autostop_idle_since, timeout_heap entries, EINTR-retry remaining_us) are set and compared
    via this function, so the clock must be consistent across all such uses but does NOT need
    to match wall-clock time.  CLOCK_MONOTONIC is used so deadlines are not skewed by realtime
    clock adjustments (NTP slewing, VM time sync) - without this, a backward realtime jump
    can collapse a timed wait to a fraction of the intended duration (observed as a CI flake
    in waitForNotifierExplicitSafetyTimeoutTest on Alpine arm64).

    NOTE: this is distinct from `Cmd::timer_deadline_us` (AddTimer), which is a wall-clock
    absolute deadline produced from `DateTime::getEpochMicrosecondsUTC()` for addTimer() - that flow uses
    realtime semantics and is compared via `QoreEventLoop::q_epoch_us_fast()`, not this - or, for addTimerDelay()
    (`Cmd::timer_monotonic`), a deadline on the monotonic clock (q_get_monotonic_us()).
*/
static int64 get_epoch_us() {
    return q_get_monotonic_us();
}

static int start_socket_async_io_owner(AbstractPollableIoObjectBase* sock, ExceptionSink* xsink) {
    QoreSocketObject* socket = dynamic_cast<QoreSocketObject*>(sock);
    if (!socket) {
        return 0;
    }

    my_socket_priv* sp = my_socket_priv::getPriv(*socket);
    AutoLocker al(sp->m);
    return sp->startAsyncIo(xsink);
}

#ifdef DEBUG
//! Debug-only: counts an operation of a Socket that enters (+1) or leaves (-1) the cache of its I/O thread; see
//! my_socket_priv::dbgWaitForControllerOp()
/** @param sock the operation's pollable object
    @param counted the operation's flag (PollInfo::dbg_counted), which makes each operation count once
    @param dt +1 when the operation enters the cache, -1 when it leaves it (PollInfo::cleanup())
*/
static void dbg_note_socket_controller_op(AbstractPollableIoObjectBase* sock, bool& counted, int dt) {
    if ((dt > 0) == counted) {
        return;
    }
    QoreSocketObject* socket = dynamic_cast<QoreSocketObject*>(sock);
    if (!socket) {
        return;
    }
    counted = dt > 0;
    my_socket_priv::getPriv(*socket)->dbgNoteControllerOp(dt);
}
#endif

static void clear_socket_async_io_owner(AbstractPollableIoObjectBase* sock, ExceptionSink* xsink) {
    QoreSocketObject* socket = dynamic_cast<QoreSocketObject*>(sock);
    if (!socket) {
        return;
    }

    my_socket_priv* sp = my_socket_priv::getPriv(*socket);
    AutoLocker al(sp->m);
    sp->clearAsyncIo();
}

// --- SocketPollOperationBase::wakeIoThread ---

namespace {
//! the locks that serialize the controller back-reference of a C++ poll operation (io_controller) between the I/O
//! threads that hold the operation and the deletion of its Qore object; see AsyncIoControllerPriv::opObjectDeleted()
constexpr size_t QoreSpopLockCount = 64;

//! one stripe of the locks, with the attachments of the operations that it covers
struct QoreSpopStripe {
    QoreThreadLock lock;
    //! the ID of the attachment (see AsyncIoControllerPriv::attachOp()) of each attached operation
    /** Only the cache entry that made the current attachment detaches the operation: an older entry of the same
        operation (a retired one whose cancellation waits for a step on a worker) must not clear a newer one's
    */
    std::unordered_map<const SocketPollOperationBase*, uint64_t> attachments;
};

// never destroyed: poll operations can be released in the exit of the process
QoreNeverDestroyed<QoreSpopStripe[QoreSpopLockCount]> qore_spop_stripes;

QoreSpopStripe& qore_spop_stripe(const SocketPollOperationBase* op) {
    uintptr_t a = reinterpret_cast<uintptr_t>(op);
    return qore_spop_stripes.value[((a >> 4) ^ (a >> 10)) % QoreSpopLockCount];
}

QoreThreadLock& qore_spop_lock(const SocketPollOperationBase* op) {
    return qore_spop_stripe(op).lock;
}

//! the source of the attachment IDs; 0 is no attachment
std::atomic<uint64_t> qore_spop_attach_seq{0};

//! the address that marks the controller back-reference of a poll operation whose Qore object was deleted
char qore_spop_deleted_mark;
AsyncIoControllerPriv* const qore_spop_deleted = reinterpret_cast<AsyncIoControllerPriv*>(&qore_spop_deleted_mark);
}

void SocketPollOperationBase::wakeIoThread(ExceptionSink*) {
    AsyncIoControllerPriv::wakeOpIoThread(this);
}

void AsyncIoControllerPriv::wakeOpIoThread(SocketPollOperationBase* op) {
    // the controller and the socket object are taken under the operation's lock, which keeps them (the cache entry
    // that attached the operation references both), and used after it: the wake takes locks of the controller and
    // can release references, whose release must not run under the operation's lock (a cascade into the deletion of
    // another operation's object can need the same lock)
    AsyncIoControllerPriv* ctrl;
    QoreObject* sock_obj;
    {
        AutoLocker al(qore_spop_lock(op));
        ctrl = __atomic_load_n(&op->io_controller, __ATOMIC_RELAXED);
        sock_obj = op->io_sock_obj;
        // a controller whose last reference is being released is not taken
        if (!ctrl || ctrl == qore_spop_deleted || !sock_obj || !ctrl->optRef()) {
            return;
        }
        sock_obj->ref();
    }
    // an error of the wake, such as a socket object without private data any more, is not raised to the caller, which
    // can be a step of an operation; an operation that waits for no event runs again only for a wake, which is kept
    // if its step runs on a worker meanwhile (see PollInfo::woken_in_flight)
    ExceptionSink wake_xsink;
    ctrl->wakeSocketByObject(sock_obj, &wake_xsink);
    wake_xsink.clear();
    // the cache entry can have released the socket object meanwhile: the last reference is not released on an I/O
    // thread
    AsyncIoDeferredRelease refs;
    refs.sock_obj = sock_obj;
    ctrl->releaseOffIoThread(refs, &wake_xsink);
    // the controller's reference is the last one only if the controller was released meanwhile (its object, and the
    // reference that each of its I/O threads holds): not on its own I/O thread then, and elsewhere its release is
    // that of any holder of a reference, as for a worker that releases the controller reference of a step item
    // (releaseWorkItem())
    ctrl->deref(&wake_xsink);
}

void AsyncIoControllerPriv::opObjectDeleted(SocketPollOperationBase* op) {
    AutoLocker al(qore_spop_lock(op));
    AsyncIoControllerPriv* ctrl = __atomic_load_n(&op->io_controller, __ATOMIC_RELAXED);
    if (ctrl == qore_spop_deleted) {
        return;
    }
    if (ctrl) {
        // the controller cannot go away while the lock is held: it is released only after its I/O threads have
        // detached each operation of their caches, which takes the lock
        ctrl->postDeletedOpCancel(op);
    }
    // a step that an I/O thread runs from now on sees the mark (see isOpDeleted()); the commands sent above precede it
    __atomic_store_n(&op->io_controller, qore_spop_deleted, __ATOMIC_RELEASE);
}

bool AsyncIoControllerPriv::isOpDeleted(const SocketPollOperationBase* op) {
    return __atomic_load_n(&op->io_controller, __ATOMIC_ACQUIRE) == qore_spop_deleted;
}

bool AsyncIoControllerPriv::attachOp(SocketPollOperationBase* op, QoreObject* sock_obj, uint64_t& attach_id) {
    QoreSpopStripe& stripe = qore_spop_stripe(op);
    AutoLocker al(stripe.lock);
    if (__atomic_load_n(&op->io_controller, __ATOMIC_RELAXED) == qore_spop_deleted) {
        return true;
    }
    uint64_t id = qore_spop_attach_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    try {
        stripe.attachments[op] = id;
    } catch (std::bad_alloc&) {
        // no exception can leave an I/O thread here: the operation stays unattached (no wake, and a deletion is
        // seen only by a step), and it runs and is canceled as before
        return false;
    }
    // set only once recorded, so that the entry's ID always matches the record
    attach_id = id;
    __atomic_store_n(&op->io_controller, this, __ATOMIC_RELEASE);
    op->io_sock_obj = sock_obj;
    return false;
}

void AsyncIoControllerPriv::detachOp(SocketPollOperationBase* op, uint64_t attach_id) {
    QoreSpopStripe& stripe = qore_spop_stripe(op);
    AutoLocker al(stripe.lock);
    // only the current attachment is detached
    auto i = stripe.attachments.find(op);
    if (i == stripe.attachments.end() || i->second != attach_id) {
        return;
    }
    stripe.attachments.erase(i);
    // the mark of a deleted object stays
    if (__atomic_load_n(&op->io_controller, __ATOMIC_RELAXED) != qore_spop_deleted) {
        __atomic_store_n(&op->io_controller, nullptr, __ATOMIC_RELEASE);
    }
    op->io_sock_obj = nullptr;
}

namespace {
//! a submitted poll operation without a C++ poll operation, by its Qore object (qore#6531) and a generation
//! (qore#7168)
struct QoreQopEntry {
    //! the controller that the operation was submitted to
    AsyncIoControllerPriv* ctrl = nullptr;
    //! the generation: no other entry has it
    uint64_t gen = 0;
    //! the number of registrations (submissions whose cache entry or command exists)
    unsigned count = 0;
    //! the object was deleted
    bool deleted = false;
};

//! one stripe of the registry of the operations without a C++ poll operation
/** The entries of an address are the generations of the objects that were registered at it, newest last.  Only the
    newest can belong to an object that exists: the deletion of an object marks its entry (qoreOpObjectDeleted()), and
    a deleted object submitted again shares its deleted entry (registerQoreOp()); an older entry is one that a
    registration of a deleted object left (a
    registration that is not ended, as in qore#7167), which can never apply to a later object at the address
    (qore#7168)
*/
struct QoreQopStripe {
    QoreThreadLock lock;
    std::unordered_map<const QoreObject*, std::vector<QoreQopEntry>> entries;
};

//! the number of entries in the registry: the deletion of a poll operation's object takes no lock while it is 0, as
//! for the operations that are not submitted, and those of the C++ poll operations, which are never registered
std::atomic<size_t> qore_qop_count{0};

//! the last generation of an entry of the registry
std::atomic<uint64_t> qore_qop_gen{0};

//! returns the entry of the given generation, or nullptr
QoreQopEntry* qore_qop_find(std::vector<QoreQopEntry>& v, uint64_t gen) {
    for (QoreQopEntry& e : v) {
        if (e.gen == gen) {
            return &e;
        }
    }
    return nullptr;
}

//! ends a registration of the entry of the given generation of an address; must be called with the stripe locked
void qore_qop_unregister_locked(QoreQopStripe& stripe, const QoreObject* obj, uint64_t gen) {
    auto i = stripe.entries.find(obj);
    if (i == stripe.entries.end()) {
        return;
    }
    std::vector<QoreQopEntry>& v = i->second;
    for (auto ei = v.begin(), e = v.end(); ei != e; ++ei) {
        if (ei->gen == gen) {
            if (!--ei->count) {
                v.erase(ei);
                qore_qop_count.fetch_sub(1, std::memory_order_release);
                if (v.empty()) {
                    stripe.entries.erase(i);
                }
            }
            return;
        }
    }
}

// never destroyed: poll operations can be released in the exit of the process
QoreNeverDestroyed<QoreQopStripe[QoreSpopLockCount]> qore_qop_stripes;

//! returns the stripe of the given index
QoreQopStripe& qore_qop_stripe_at(unsigned i) {
    return qore_qop_stripes.value[i];
}

//! the fork handler of the stripes of the poll operations, of both kinds (see QoreForkHandlers.h)
/** A child process created with fork() submits, wakes and deletes poll operations of its own, whose stripes a thread of
    the parent can have held at that moment.  What the stripes record of the parent's operations stays: it names the
    parent's controller, which the child does not use (see AsyncIoControllerPriv::forked())
*/
class PollOpStripesForkHandler : public QoreForkHandler {
public:
    PollOpStripesForkHandler() : QoreForkHandler(QFLR_POLL_OP_STRIPES, "poll_op_stripes") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (QoreSpopStripe& s : qore_spop_stripes.value) {
                s.lock.lock();
            }
            for (QoreQopStripe& s : qore_qop_stripes.value) {
                s.lock.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (QoreQopStripe& s : qore_qop_stripes.value) {
                s.lock.unlock();
            }
            for (QoreSpopStripe& s : qore_spop_stripes.value) {
                s.lock.unlock();
            }
        }
    }

    void child() noexcept override {
        for (QoreSpopStripe& s : qore_spop_stripes.value) {
            new (&s.lock) QoreThreadLock;
        }
        for (QoreQopStripe& s : qore_qop_stripes.value) {
            new (&s.lock) QoreThreadLock;
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<PollOpStripesForkHandler> poll_op_stripes_fork_handler;

QoreQopStripe& qore_qop_stripe(const QoreObject* obj) {
    uintptr_t a = reinterpret_cast<uintptr_t>(obj);
    return qore_qop_stripe_at(((a >> 4) ^ (a >> 10)) % QoreSpopLockCount);
}
}

#ifdef DEBUG
size_t qore_dbg_registered_qore_ops() {
    return qore_qop_count.load(std::memory_order_acquire);
}
#endif

uint64_t AsyncIoControllerPriv::registerQoreOp(const QoreObject* obj) {
    QoreQopStripe& stripe = qore_qop_stripe(obj);
    AutoLocker al(stripe.lock);
    std::vector<QoreQopEntry>& v = stripe.entries[obj];
    // a deleted newest entry is that of an earlier object at the address, which a registration left (qore#7168),
    // unless the object itself has been deleted and is submitted again: an object that exists gets an entry of its
    // own, and a deleted object shares its deleted entry, so that its operation is canceled
    bool current = obj->isCurrent();
    if (v.empty() || (v.back().deleted && current)) {
        v.emplace_back();
        v.back().gen = qore_qop_gen.fetch_add(1, std::memory_order_relaxed) + 1;
        // the status of an object leaves OS_OK before its deletion hook runs, which then finds the entry deleted
        v.back().deleted = !current;
        qore_qop_count.fetch_add(1, std::memory_order_release);
    }
    QoreQopEntry& e = v.back();
    e.ctrl = this;
    ++e.count;
    return e.gen;
}

void AsyncIoControllerPriv::unregisterQoreOp(const QoreObject* obj, uint64_t gen) {
    QoreQopStripe& stripe = qore_qop_stripe(obj);
    AutoLocker al(stripe.lock);
    qore_qop_unregister_locked(stripe, obj, gen);
}

#ifdef DEBUG
size_t AsyncIoControllerPriv::dbgQoreOpRegisteredCount() {
    return qore_qop_count.load(std::memory_order_acquire);
}
#endif

#ifdef DEBUG
uint64_t AsyncIoControllerPriv::dbgQoreOpInjectStale(const QoreObject* obj) {
    QoreQopStripe& stripe = qore_qop_stripe(obj);
    AutoLocker al(stripe.lock);
    // the entry of an earlier object at the address, deleted, whose registration was not ended: it is the oldest
    std::vector<QoreQopEntry>& v = stripe.entries[obj];
    QoreQopEntry stale;
    stale.gen = qore_qop_gen.fetch_add(1, std::memory_order_relaxed) + 1;
    stale.count = 1;
    stale.deleted = true;
    v.insert(v.begin(), stale);
    qore_qop_count.fetch_add(1, std::memory_order_release);
    return stale.gen;
}

void AsyncIoControllerPriv::dbgQoreOpReleaseStale(uint64_t gen) {
    // found by its generation: the object at the address can have been deleted
    for (unsigned si = 0; si < QoreSpopLockCount; ++si) {
        QoreQopStripe& stripe = qore_qop_stripe_at(si);
        AutoLocker al(stripe.lock);
        for (auto& i : stripe.entries) {
            if (qore_qop_find(i.second, gen)) {
                qore_qop_unregister_locked(stripe, i.first, gen);
                return;
            }
        }
    }
}
#endif

bool AsyncIoControllerPriv::isQoreOpDeleted(const QoreObject* obj, uint64_t gen) {
    if (!qore_qop_count.load(std::memory_order_acquire)) {
        return false;
    }
    QoreQopStripe& stripe = qore_qop_stripe(obj);
    AutoLocker al(stripe.lock);
    auto i = stripe.entries.find(obj);
    if (i == stripe.entries.end()) {
        return false;
    }
    QoreQopEntry* e = qore_qop_find(i->second, gen);
    return e && e->deleted;
}

void AsyncIoControllerPriv::qoreOpObjectDeleted(const QoreObject* obj) {
    // the common case: no operation without a C++ poll operation is submitted
    if (!qore_qop_count.load(std::memory_order_acquire)) {
        return;
    }
    QoreQopStripe& stripe = qore_qop_stripe(obj);
    AutoLocker al(stripe.lock);
    auto i = stripe.entries.find(obj);
    // only the newest entry of the address can be the object's (qore#7168)
    if (i == stripe.entries.end() || i->second.empty() || i->second.back().deleted) {
        return;
    }
    QoreQopEntry& e = i->second.back();
    e.deleted = true;
    // the controller cannot go away while the operation is registered: its cache entries, and its commands, end the
    // registration before it is released
    e.ctrl->postDeletedObjCancel(obj);
}

void AsyncIoControllerPriv::postDeletedObjCancel(const QoreObject* obj, int only_idx) {
    if (forked()) {
        return;
    }
    AutoLocker al(m);
    if (!anyThreadRunning()) {
        return;
    }
    for (size_t i = 0; i < io_threads.size(); ++i) {
        if (only_idx >= 0 && static_cast<int>(i) != only_idx) {
            continue;
        }
        IoThreadContext& tp = *io_threads[i];
        if (!readsCommands(tp)) {
            continue;
        }
        Command cmd;
        cmd.cmd = IoCommand::CancelDeletedObj;
        cmd.deleted_spop_obj = const_cast<QoreObject*>(obj);
        tp.cmdq.push(std::move(cmd));
        // the command's reference, which keeps the address from being reused for another object
        const_cast<QoreObject*>(obj)->ref();
        ++submit_seq;
        ++tp.submit_seq;
        notifyIoThreadLocked(tp);
    }
}

void qore_poll_op_qore_object_deleted(const QoreObject* obj) {
    AsyncIoControllerPriv::qoreOpObjectDeleted(obj);
}

void AsyncIoControllerPriv::postDeletedOpCancel(SocketPollOperationBase* op, int only_idx) {
    if (forked()) {
        return;
    }
    AutoLocker al(m);
    if (!anyThreadRunning()) {
        return;
    }
    for (size_t i = 0; i < io_threads.size(); ++i) {
        if (only_idx >= 0 && static_cast<int>(i) != only_idx) {
            continue;
        }
        IoThreadContext& tp = *io_threads[i];
        if (!readsCommands(tp)) {
            continue;
        }
        Command cmd;
        cmd.cmd = IoCommand::CancelDeletedOp;
        cmd.cancel_spop_base = op;
        tp.cmdq.push(std::move(cmd));
        // the command's reference; taken once the command is queued, which the I/O thread cannot take before m is
        // released
        op->ref();
        ++submit_seq;
        ++tp.submit_seq;
        // notify() does not block; notifying under m keeps the context alive until it returns
        notifyIoThreadLocked(tp);
    }
}

void AsyncIoControllerPriv::dispatchDeferredRelease(AsyncIoDeferredRelease* refs) {
    std::unique_ptr<AsyncIoDeferredRelease> holder(refs);
    ensureCallDispatcher();
    call_dispatcher.load(std::memory_order_acquire)->dispatchReleaseAsync(holder.release());
}

//! Releases the given (last) reference of an operation or an action on a callback worker of the global controller
/** See AsyncIoControllerPriv::releaseOpOnWorker()
*/
template <typename T>
static void async_io_release_on_worker(T* op, T* AsyncIoDeferredRelease::* member) {
    // the global controller's workers release it; the controller is not created here (a new controller in a child
    // created with fork(), or one after the library's cleanup, or the creation of objects and threads in a scan of the
    // garbage collector).  The operation's own controller does not hold it any more: an attached operation is
    // referenced by the controller, so a reference that is the last one is not
    AsyncIoControllerPriv* ctrl = qore_get_async_io_controller_if_exists();
    if (ctrl) {
        ExceptionSink xsink;
        if (!ctrl->forked()) {
            // the release runs in the Program of the operation's object; see AsyncIoDeferredRelease::getProgram()
            std::unique_ptr<AsyncIoDeferredRelease> refs(new AsyncIoDeferredRelease);
            refs.get()->*member = op;
            // no context of the operation is at hand here: that of the code that drops the last reference
            refs->setSubmitter(AsyncIoWorkScope::getContext());
            ctrl->dispatchDeferredRelease(refs.release());
            op = nullptr;
        }
        // the global controller is referenced by its object until the library's cleanup
        ctrl->deref(&xsink);
        if (!op) {
            return;
        }
    }
    // no controller exists in a child process created with fork() (which runs only the thread that forked) and after
    // the library's cleanup (which follows the destruction of all Programs): the reference is released here, and an
    // exception that the operation's cleanup raises is reported by the sink, as there is no caller to take it
    ExceptionSink xsink;
    op->deref(&xsink);
}

void AsyncIoControllerPriv::releaseOpOnWorker(SocketPollOperationBase* op) {
    async_io_release_on_worker(op, &AsyncIoDeferredRelease::spop_base);
}

void AsyncIoControllerPriv::releaseActionOnWorker(AbstractAsyncAction* action) {
    async_io_release_on_worker(action, &AsyncIoDeferredRelease::action);
}

void qore_async_action_deref_off_thread(AbstractAsyncAction* action) {
    if (!action->ROdereference()) {
        return;
    }
    // the last reference, as in qore_socket_poll_op_deref_off_thread(): it is taken again here and handed over
    action->ROreference();
    AsyncIoControllerPriv::releaseActionOnWorker(action);
}

void qore_socket_poll_op_deref_off_thread(SocketPollOperationBase* op) {
    if (!op->ROdereference()) {
        return;
    }
    // the last reference: no other holder can take a new one, so it is taken again here and handed over to a callback
    // worker, whose release runs the operation's cleanup() (see the deref() of the operation classes)
    op->ROreference();
    AsyncIoControllerPriv::releaseOpOnWorker(op);
}

void qore_socket_poll_op_object_deleted(SocketPollOperationBase* op) {
    AsyncIoControllerPriv::opObjectDeleted(op);
}

// --- SocketPollInfoLender / SocketPollOperationBase::getSocketPollInfoHash ---

//! The poll info hash lent to the C++ continuePoll() call the calling I/O thread is making, if any
// raises SOCKET-POLL-ERROR for an extra pollable object that the I/O thread cannot read; defined with the code that
// reads the extra_fds of a poll info
static int qore_extra_poll_entries_check(const QoreHashNode* poll_info, ExceptionSink* xsink);
// replaces a poll info by a private copy with the targets of its weak references; defined there too
static void qore_poll_info_take(QoreHashNode*& poll_info, ExceptionSink* xsink);

static thread_local QoreHashNode* lent_poll_info = nullptr;

SocketPollInfoLender::SocketPollInfoLender(QoreHashNode*& poll_info, ExceptionSink* xsink)
        : prev(lent_poll_info), xsink(xsink) {
    // a hash that something else references could be seen changing, and only a SocketPollInfo hash has the members
    // of the result
    if (poll_info && poll_info->is_unique() && poll_info->getHashDecl() == hashdeclSocketPollInfo) {
        lent = poll_info;
        poll_info = nullptr;
    }
    // an enclosing lender's hash is not for this call
    lent_poll_info = lent;
}

SocketPollInfoLender::~SocketPollInfoLender() {
    if (lent && lent_poll_info == lent) {
        // not taken: released as the operation's previous poll info would have been
        lent->deref(xsink);
    }
    lent_poll_info = prev;
}

QoreHashNode* SocketPollInfoLender::take() {
    QoreHashNode* h = lent_poll_info;
    lent_poll_info = nullptr;
    return h;
}

//! Sets the members of a SocketPollInfo hash taken from take_lent_poll_info() to those of a new hash
/** A new hash has the given events and socket, no poll timeout, and the given extra fds, if any.

    @param info the hash; its only reference is the caller's
    @param events the poll events
    @param sock the socket object; the reference is taken over
    @param extra_fds the extra fds list or nullptr; the reference is taken over
*/
static void reset_socket_poll_info(QoreHashNode* info, int events, QoreObject* sock, QoreListNode* extra_fds,
        ExceptionSink* xsink) {
    assert(info->is_unique());
    bool events_set = false;
    bool socket_set = false;
    bool extra_fds_set = false;
    HashIterator hi(info);
    while (hi.next()) {
        const char* key = hi.getKey();
        if (!strcmp(key, "events")) {
            // the events are mostly the same as for the previous wait; an assignment checks the member's type
            QoreValue cur = hi.get();
            if (cur.getType() != NT_INT || cur.getAsBigInt() != events) {
                hi.assign(events, xsink);
            }
            events_set = true;
        } else if (!strcmp(key, "socket")) {
            if (hi.get().getInternalNode() == sock) {
                // the same socket: drop the extra reference
                if (sock) {
                    sock->deref(xsink);
                }
                sock = nullptr;
                socket_set = true;
            } else if (!sock) {
                hi.assign(sock, xsink);
                socket_set = true;
            }
            // a socket is set below as it is, without a check of its state, which another thread can change
        } else if (!strcmp(key, "extra_fds")) {
            if (extra_fds || !hi.get().isNothing()) {
                hi.assign(extra_fds, xsink);
            }
            extra_fds = nullptr;
            extra_fds_set = true;
        } else if (!hi.get().isNothing()) {
            // poll_timeout_ms
            hi.assign(QoreValue(), xsink);
        }
    }
    // all members of a SocketPollInfo hash are normally present; set any that are not
    if (!events_set) {
        info->setKeyValue("events", events, xsink);
    }
    if (!socket_set) {
        // a socket deleted while it is polled is kept as it is: the operation sees it closed, as a closed socket
        // (qore#7779)
        qore_hash_private::setKeyValueAsStored(*info, "socket", sock, xsink);
    }
    if (!extra_fds_set && extra_fds) {
        info->setKeyValue("extra_fds", extra_fds, xsink);
    }
}

QoreHashNode* SocketPollOperationBase::getSocketPollInfoHash(ExceptionSink* xsink, int events) const {
    // no hash is returned with an exception (the socket member of an operation whose object was deleted, for
    // example): a caller that returns nothing on an exception would leak it
    ExceptionSink sock_xsink;
    ReferenceHolder<QoreObject> sock(getReferencedSocketObject(&sock_xsink), xsink);
    if (sock_xsink) {
        xsink->assimilate(sock_xsink);
        return nullptr;
    }
    QoreHashNode* info = SocketPollInfoLender::take();
    if (info) {
        reset_socket_poll_info(info, events, sock.release(), nullptr, xsink);
        return info;
    }
    ReferenceHolder<QoreHashNode> new_info(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
    // no hash is returned with an exception; see above
    if (*xsink) {
        return nullptr;
    }
    new_info->setKeyValue("events", events, xsink);
    // a socket deleted while it is polled is kept as it is: the operation sees it closed (qore#7779)
    qore_hash_private::setKeyValueAsStored(**new_info, "socket", sock.release(), xsink);
    return new_info.release();
}

QoreHashNode* SocketPollOperationBase::getSocketPollInfoHash(ExceptionSink* xsink, int events,
        const std::vector<std::pair<int, int>>& extra_fds) const {
    ReferenceHolder<QoreListNode> list(xsink);
    if (!extra_fds.empty()) {
        list = new QoreListNode(hashdeclExtraPollFdInfo->getTypeInfo());
        for (auto& [fd, ev] : extra_fds) {
            ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclExtraPollFdInfo, xsink), xsink);
            if (*xsink) {
                return nullptr;
            }
            h->setKeyValue("fd", fd, xsink);
            h->setKeyValue("events", ev, xsink);
            list->push(h.release(), xsink);
        }
    }
    // no hash is returned with an exception; see above
    ExceptionSink sock_xsink;
    ReferenceHolder<QoreObject> sock(getReferencedSocketObject(&sock_xsink), xsink);
    if (sock_xsink) {
        xsink->assimilate(sock_xsink);
        return nullptr;
    }
    QoreHashNode* info = SocketPollInfoLender::take();
    if (info) {
        reset_socket_poll_info(info, events, sock.release(), list.release(), xsink);
        return info;
    }
    ReferenceHolder<QoreHashNode> new_info(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
    // no hash is returned with an exception; see above
    if (*xsink) {
        return nullptr;
    }
    new_info->setKeyValue("events", events, xsink);
    // a socket deleted while it is polled is kept as it is: the operation sees it closed (qore#7779)
    qore_hash_private::setKeyValueAsStored(**new_info, "socket", sock.release(), xsink);
    if (list) {
        new_info->setKeyValue("extra_fds", list.release(), xsink);
    }
    return new_info.release();
}

// --- PollInfo implementation ---

bool AsyncIoControllerPriv::PollInfo::hasDataReadyStreams() {
    if (data_ready_streams < 0) {
        assert(spop_obj);
        // with no class context, as the worker calls it
        data_ready_streams = qore_class_private::runtimeHasCallableMethod(*spop_obj->getClass(),
            "getAndClearDataReadyStreams") ? 1 : 0;
    }
    return data_ready_streams;
}

void AsyncIoControllerPriv::PollInfo::cleanup(ExceptionSink* xsink) {
#ifdef DEBUG
    dbg_note_socket_controller_op(sock, dbg_counted, -1);
#endif
    // the last state event precedes any result, including the backstop completion below; on the paths that deliver
    // a result before cleanup() (doCancelIntern()), it has been pushed already
    if (controller && state_queue && !state_end_delivered) {
        controller->deliverStateEnd(*this);
    }
    // Deliver-exactly-once backstop: if this op owns a result queue but no
    // terminal completion was ever committed, synthesize and deliver a
    // canceled completion now — before the queue ref is dropped below — so a
    // waiting Queue::get() can never block forever on a lost completion.
    // Runs first, while no controller mutex is held.
    if (controller && queue && !completion_delivered) {
        controller->deliverBackstopCompletionIfUndelivered(*this, xsink);
    }
    // Clear controller back-reference before dereffing; only an entry that attached the operation detaches it
    if (spop_base && spop_attach_id) {
        AsyncIoControllerPriv::detachOp(spop_base, spop_attach_id);
        spop_attach_id = 0;
    }
    // the registration of an operation without a C++ poll operation by its object (qore#6531)
    if (qop_registered) {
        AsyncIoControllerPriv::unregisterQoreOp(spop_obj, qop_gen);
        qop_registered = false;
    }
    if (controller && submit_route_thread_idx >= 0 && !submit_route_sock_hash.empty()) {
        controller->clearProvisionalSocketRoute(submit_route_sock_hash, sock_obj,
            submit_route_thread_idx);
        submit_route_thread_idx = -1;
        submit_route_sock_hash.clear();
    }
    // Erase the submit-time obj_to_sock_hash entry while sock_obj is still
    // a valid pointer.  Phase 3's updateEventLoopRegistration path already
    // erases entries when socket_refcounts[hash] drops to 0, but when an op
    // completes on its first continuePoll (goal=1 before Phase 3 registers),
    // updateEventLoopRegistration never runs and the entry we added in
    // submit() would otherwise become dangling once sock_obj is freed.
    //
    // Erasing here is safe for the multi-op-on-one-socket case: the fallback
    // in wakeSocketByObject recomputes the hash from the socket's private
    // data, so an erased-then-needed entry just pays a lookup.
    if (controller && sock_obj) {
        AutoLocker al(controller->sock_route_lock);
        controller->obj_to_sock_hash.erase(sock_obj);
    }
    if (socket_async_io) {
        clear_socket_async_io_owner(sock, xsink);
        socket_async_io = false;
    }
    // the controller's references may be the last ones to the poll operation and everything it holds, and
    // releasing them can run Qore destructors, which must not run on the I/O thread
    AsyncIoDeferredRelease refs;
    refs.sock_obj = sock_obj;
    refs.sock = sock;
    refs.spop_obj = spop_obj;
    refs.poll_info = poll_info;
    refs.other = other;
    refs.queue = queue;
    refs.queue_obj = queue_obj;
    refs.state_queue = state_queue;
    refs.state_queue_obj = state_queue_obj;
    refs.spop_base = spop_base;
    // taken before the context is released below
    refs.setContext(sandbox_ctx);
    sock_obj = nullptr;
    sock = nullptr;
    spop_obj = nullptr;
    poll_info = nullptr;
    other = nullptr;
    queue = nullptr;
    queue_obj = nullptr;
    state_queue = nullptr;
    state_queue_obj = nullptr;
    spop_base = nullptr;
    // releasing the context runs no Qore code (it only holds sandbox manager references)
    sandbox_ctx.reset();
    if (controller) {
        // the references of an operation that a synchronous call waits for go to that caller; see
        // AsyncIoSyncRelease
        controller->releaseOffIoThread(refs, xsink, sync_release.get());
        sync_release.reset();
    } else {
        refs.release(xsink);
    }
}

QoreProgram* AsyncIoDeferredRelease::getProgram() const {
    if (spop_obj) {
        return spop_obj->getProgram();
    }
    if (sock_obj) {
        return sock_obj->getProgram();
    }
    // a C++ poll operation released without its object (the reference of a CancelDeletedOp command, or the one taken
    // for the release of a step's result) can run its cleanup with the release: it runs in the Program of the
    // operation's object, which the operation references weakly (the object references its Program)
    if (spop_base && *spop_base->self) {
        return (*spop_base->self)->getProgram();
    }
    // the exception of an operation kept for its onComplete() is released in the Program of the operation's object
    // (qore#9181)
    if (op_ex) {
        return op_ex->getProgram();
    }
    // the poll info of a step whose operation is gone: the Program of the object that it waits for
    if (poll_info) {
        QoreValue v = poll_info->getKeyValue("socket");
        if (v.getType() == NT_OBJECT) {
            return v.get<const QoreObject>()->getProgram();
        }
    }
    return nullptr;
}

QoreProgram* AsyncIoDeferredRelease::getUdataProgram() const {
    switch (udata.getType()) {
        case NT_RUNTIME_CLOSURE:
        case NT_FUNCREF:
            return udata.get<const ResolvedCallReferenceNode>()->getProgram();
        case NT_OBJECT:
            return udata.get<const QoreObject>()->getProgram();
        default:
            return nullptr;
    }
}

void AsyncIoDeferredRelease::setContext(const std::shared_ptr<const QoreSandboxContext>& ctx) {
    module_cleanup_delegate = async_io_module_cleanup_delegate(ctx);
    module_cleanup_canceled = async_io_module_cleanup_canceled(ctx);
    setSubmitter(ctx);
}

void AsyncIoDeferredRelease::setSubmitter(const std::shared_ptr<const QoreSandboxContext>& ctx) {
    caller_restrictions = async_io_caller_restrictions(ctx);
    lent_to_restrictions = async_io_lent_to_restrictions(ctx);
    if (ctx && (ctx->manager || ctx->policy_manager || ctx->isolation)) {
        sandbox_ctx = ctx;
    }
}

bool AsyncIoDeferredRelease::isGoverned() const {
    return sandbox_ctx && sandbox_ctx->manager;
}

void AsyncIoDeferredRelease::release(ExceptionSink* xsink) {
    // the destructors of the work that the module cleanup handed over can enter the Programs of the modules
    QoreModuleCleanupDelegateHelper delegate(module_cleanup_delegate);
    // those of an operation that the cleanup canceled cannot start new asynchronous work (qore#7027)
    ModuleCleanupAsyncCallbackHelper canceled_work(module_cleanup_canceled);
    // the release is work that the cleanup counts: its destructors can hand work over to another thread
    // (AsyncIoController::holdModuleCleanupWork(), qore#7239)
    QoreModuleCleanupCountedWorkScope counted_scope(static_cast<bool>(module_cleanup_delegate), nullptr);
    // the release runs for the code that submitted the work, wherever it runs (the I/O thread's dispatcher, the thread
    // of other code that drains or cancels it, the stop of the dispatcher, a release without a controller): its
    // restrictions, and those that a lent object's method does not lend, are added to the thread's (qore#6844)
    QoreSubmitterRestrictionsHelper submitter_restrictions(caller_restrictions, lent_to_restrictions);
    // and in its sandbox, as the arguments of a timer are released (aio_release_item_args()): the destructors count
    // against its limits, and what they start belongs to it.  Declared before the guards, which use it
    const AsyncIoSandboxContext ctx = std::move(sandbox_ctx);
    sandbox_ctx.reset();
    std::optional<QoreSandboxContextHelper> sandbox_guard;
    std::optional<QoreWorkGenerationHelper> work_gen_guard;
    if (ctx) {
        sandbox_guard.emplace(*ctx);
        work_gen_guard.emplace(ctx->work_gen);
    }
    if (sock_obj) {
        sock_obj->deref(xsink);
        sock_obj = nullptr;
    }
    if (sock) {
        sock->deref(xsink);
        sock = nullptr;
    }
    if (spop_obj) {
        spop_obj->deref(xsink);
        spop_obj = nullptr;
    }
    if (poll_info) {
        poll_info->deref(xsink);
        poll_info = nullptr;
    }
    if (other) {
        other->deref(xsink);
        other = nullptr;
    }
    if (queue) {
        queue->deref(xsink);
        queue = nullptr;
    }
    if (queue_obj) {
        queue_obj->deref(xsink);
        queue_obj = nullptr;
    }
    if (state_queue) {
        state_queue->deref(xsink);
        state_queue = nullptr;
    }
    if (state_queue_obj) {
        state_queue_obj->deref(xsink);
        state_queue_obj = nullptr;
    }
    if (spop_base) {
        spop_base->deref(xsink);
        spop_base = nullptr;
    }
    if (action) {
        action->deref(xsink);
        action = nullptr;
    }
    udata.discard(xsink);
    udata = QoreValue();
    // the values of the exception kept for onComplete() can have destructors (see AsyncIoHeldException)
    async_io_release_exception(op_ex, xsink);
#ifdef DEBUG
    // the references that a synchronous caller refused have been released: the controller is done with them
    dbg_sync_pending.reset();
    dbg_pending.reset();
#endif
}

#ifdef DEBUG
// the sets of references handed to callback workers that are not released yet; see
// AsyncIoControllerPriv::dbgWaitReleases()
namespace {
struct AsyncIoDebugPendingReleases {
    QoreThreadLock lock;
    //! signalled when no set is left, when a thread starts to wait, and when a set is handed over while one waits
    QoreCondition cond;
    //! the sets that are not released yet
    int64 pending = 0;
    //! the sets handed over since the process started
    int64 made = 0;
    //! the threads that wait for sets that are not released yet
    unsigned waiting = 0;

    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkThreadLock fork_handler{lock, QFLR_LEAF, "dbg_async_io_pending_releases", QFLM_ACQUIRE, false, {&cond}};

    //! Returns the state, which is never destroyed (see AsyncIoDebugSyncReleases::get())
    static AsyncIoDebugPendingReleases& get() {
        return state.value;
    }

private:
    static QoreNeverDestroyed<AsyncIoDebugPendingReleases> state;
};

QoreNeverDestroyed<AsyncIoDebugPendingReleases> AsyncIoDebugPendingReleases::state;
}

void AsyncIoDeferredRelease::dbgSetPending() {
    if (dbg_pending) {
        return;
    }
    AsyncIoDebugPendingReleases& state = AsyncIoDebugPendingReleases::get();
    {
        AutoLocker al(state.lock);
        ++state.pending;
        ++state.made;
        if (state.waiting) {
            // for dbgWaitReleaseWaiter()
            state.cond.broadcast();
        }
    }
    // the deleter runs once the references are released, on any thread, and also when the shared pointer cannot
    // allocate its control block; it takes no lock but the leaf lock of the state
    dbg_pending = std::shared_ptr<void>(static_cast<void*>(&state), [](void*) noexcept {
        AsyncIoDebugPendingReleases& state = AsyncIoDebugPendingReleases::get();
        AutoLocker al(state.lock);
        assert(state.pending > 0);
        if (!--state.pending) {
            state.cond.broadcast();
        }
    });
}

// the synchronous operations that the controller is not done with, by the thread that made them, for
// dbg_async_io_wait_sync_releases(); see qore_dbg_sync_release_controller_handle()
namespace {
struct AsyncIoDebugSyncReleases {
    QoreThreadLock lock;
    //! signalled when the controller is done with an operation
    QoreCondition cond;
    //! the operations that the controller is not done with, by the thread that made them
    std::map<std::thread::id, int64> pending;

    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkThreadLock fork_handler{lock, QFLR_LEAF, "dbg_async_io_sync_releases", QFLM_ACQUIRE, false, {&cond}};

    //! Returns the state, which is never destroyed: an I/O thread or a callback worker can still drop a handle at
    //! process exit
    /** No visibility attribute: the type has internal linkage (gcc ignores the attribute with a warning)
    */
    static AsyncIoDebugSyncReleases& get() {
        return state.value;
    }

private:
    static QoreNeverDestroyed<AsyncIoDebugSyncReleases> state;
};

QoreNeverDestroyed<AsyncIoDebugSyncReleases> AsyncIoDebugSyncReleases::state;
}

std::shared_ptr<AsyncIoSyncRelease> qore_dbg_sync_release_controller_handle(
        const std::shared_ptr<AsyncIoSyncRelease>& sync_release) {
    AsyncIoDebugSyncReleases& state = AsyncIoDebugSyncReleases::get();
    std::thread::id tid = std::this_thread::get_id();
    {
        AutoLocker al(state.lock);
        ++state.pending[tid];
    }
    // the deleter runs when the last copy is dropped, on any thread, and also when the handle cannot be made (the
    // shared pointer calls it when it cannot allocate its control block); it takes no lock but the leaf lock of the
    // state, and keeps the caller's object alive until then.  The deleter itself is destroyed with the control block,
    // once no weak pointer refers to it either: the caller's object drops its weak pointer to the handle here, so
    // that the reference to the object that the deleter holds is released then (no copy of the handle exists any
    // more, so no thread reads the weak pointer)
    std::shared_ptr<AsyncIoSyncRelease> rv(sync_release.get(),
        [keep = sync_release, tid](AsyncIoSyncRelease*) noexcept {
            keep->dbg_controller_handle.reset();
            AsyncIoDebugSyncReleases& state = AsyncIoDebugSyncReleases::get();
            AutoLocker al(state.lock);
            auto i = state.pending.find(tid);
            assert(i != state.pending.end() && i->second > 0);
            if (!--i->second) {
                state.pending.erase(i);
            }
            state.cond.broadcast();
        });
    sync_release->dbg_controller_handle = rv;
    return rv;
}

int64 qore_dbg_wait_sync_releases(int64 timeout_ms, ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    if (timeout_ms < 0) {
        timeout_ms = 30000;
    }
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AsyncIoDebugSyncReleases& state = AsyncIoDebugSyncReleases::get();
    std::thread::id tid = std::this_thread::get_id();
    AutoLocker al(state.lock);
    auto i = state.pending.find(tid);
    int64 rv = i == state.pending.end() ? 0 : i->second;
    // the controller drops each handle once it has handed over or released the references of the operation, which
    // follows the delivery of its result: a deadline raises an error instead of hanging if an operation is leaked
    while ((i = state.pending.find(tid)) != state.pending.end()) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            if (xsink) {
                xsink->raiseException("ASYNC-IO-SYNC-RELEASE-TIMEOUT",
                    "timed out after " QLLD " ms waiting for " QLLD " synchronous async I/O "
                    "operation(s) of the calling thread to release their controller references",
                    timeout_ms, i->second);
            }
            return -1;
        }
        int wait_ms = static_cast<int>((remaining_us + 999) / 1000);
        state.cond.wait(state.lock, wait_ms);
    }
    return rv;
}

// the references held by the dbg_async_io_hold_releases() test hook; see dbgHoldOffIoThreadReleases()
namespace {
struct AsyncIoDebugHeldReleases {
    //! True while the references are held; checked without the lock first, so a release takes no lock otherwise
    std::atomic<bool> hold{false};
    QoreThreadLock lock;
    //! signalled when references are held; see dbgDispatchHeldOffIoThreadReleases()
    QoreCondition cond;
    std::vector<std::unique_ptr<AsyncIoDeferredRelease>> held;

    //! Returns the state, which is never destroyed: an I/O thread can still release references at process exit
    /** No visibility attribute: the type has internal linkage (gcc ignores the attribute with a warning)
    */
    static AsyncIoDebugHeldReleases& get() {
        static AsyncIoDebugHeldReleases* state = new AsyncIoDebugHeldReleases;
        return *state;
    }
};
}

// the timer callbacks held by the dbg_async_io_hold_timer_callbacks() test hook; see dbgHoldTimerCallbacks()
namespace {
struct AsyncIoDebugHeldTimers {
    //! True while fired timer callbacks are held; checked without the lock first
    std::atomic<bool> hold{false};
    //! True to make the next hold fail as if the memory for it could not be allocated (see dbgFailNextTimerHold())
    bool fail_next = false;
    QoreThreadLock lock;
    QoreCondition cond;
    struct Held {
        AsyncIoControllerPriv* ctrl;
        ResolvedCallReferenceNode* code;
        std::string owner;
        AsyncIoSandboxContext sandbox_ctx;
        AsyncIoRuntimeOptions runtime_po;
        qore_program_id_t cb_app_id = 0;
        int64_t timer_id = 0;
    };
    std::vector<Held> held;

    //! Returns the state, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugHeldTimers& get() {
        static AsyncIoDebugHeldTimers* state = new AsyncIoDebugHeldTimers;
        return *state;
    }
};

//! One-shot fault injection for QoreCallDispatcher::dispatchAsync() (see dbgFailNextTimerDispatch(), qore#8925)
static std::atomic<bool> dbg_fail_next_timer_dispatch{false};

//! True while dbgAddTimerNoMemory() adds a timer on this thread
static thread_local bool dbg_fail_timer_add = false;
}

void AsyncIoControllerPriv::dbgHoldTimerCallbacks(bool hold) {
    AsyncIoDebugHeldTimers& state = AsyncIoDebugHeldTimers::get();
    AutoLocker al(state.lock);
    state.hold.store(hold, std::memory_order_release);
}

void AsyncIoControllerPriv::dbgFailNextTimerHold() {
    AsyncIoDebugHeldTimers& state = AsyncIoDebugHeldTimers::get();
    AutoLocker al(state.lock);
    state.fail_next = true;
}

void AsyncIoControllerPriv::dbgFailNextTimerDispatch(bool fail) {
    dbg_fail_next_timer_dispatch.store(fail, std::memory_order_release);
}

bool AsyncIoControllerPriv::dbgAddTimerNoMemory(QoreValue udata, ExceptionSink* xsink) {
    dbg_fail_timer_add = true;
    ON_BLOCK_EXIT([] () { dbg_fail_timer_add = false; });
    try {
        addTimerDelay(0, udata, xsink);
    } catch (std::bad_alloc&) {
        AutoLocker al(m);
        // the entry of the timer would have the last ID
        return !timer_info_map.count(next_ctrl_timer_id.load() - 1);
    }
    return false;
}

bool AsyncIoControllerPriv::dbgWaitHeldTimerCallbacks(size_t count, int64_t timeout_ms) {
    AsyncIoDebugHeldTimers& state = AsyncIoDebugHeldTimers::get();
    // on the monotonic clock, so that a test that steps the system clock (dbg_set_realtime_offset()) does not change
    // the wait
    int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (state.held.size() < count) {
        int64_t remaining = deadline - get_epoch_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(remaining));
    }
    return true;
}

size_t AsyncIoControllerPriv::dbgReleaseHeldTimerCallbacks(ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    AsyncIoDebugHeldTimers& state = AsyncIoDebugHeldTimers::get();
    std::vector<AsyncIoDebugHeldTimers::Held> held;
    {
        AutoLocker al(state.lock);
        held.swap(state.held);
    }
    size_t dispatched = 0;
    bool in_dispatch = false;
    try {
        for (; dispatched < held.size(); ++dispatched) {
            auto& h = held[dispatched];
            h.ctrl->ensureCallDispatcher();
            in_dispatch = true;
            h.ctrl->call_dispatcher.load(std::memory_order_acquire)->dispatchAsync(h.code, nullptr, h.owner,
                std::move(h.sandbox_ctx), std::move(h.runtime_po), h.cb_app_id, AsyncIoSandboxContext(), h.timer_id);
            in_dispatch = false;
        }
    } catch (...) {
        // If dispatchAsync() threw (in_dispatch == true), entry `dispatched` threw before enqueue() took ownership
        // of h.code (after async_queue.push_back() in enqueue(), worker-start registration is noexcept and logging
        // routes Qore exceptions via ExceptionSink) and dispatchAsync()'s catch block is responsible for claiming
        // entry `dispatched`'s timer_id; if ensureCallDispatcher() threw (in_dispatch == false), claim entry
        // `dispatched`'s timer_id here too.
        // Release h.code for `dispatched` and any un-dispatched entries, claim un-dispatched entries' timer_ids,
        // and flush/deref every h.ctrl using a per-item local sink so caller `xsink` stays clean for rethrow.
        for (size_t i = 0; i < held.size(); ++i) {
            auto& h = held[i];
            ExceptionSink cleanup_xsink;
            if (i >= dispatched) {
                if ((i > dispatched || !in_dispatch) && h.timer_id > 0) {
                    h.ctrl->claimDispatchedTimer(h.timer_id);
                }
                if (h.code) {
                    h.code->deref(&cleanup_xsink);
                    cleanup_xsink.clear();
                }
            } else {
                h.ctrl->flushCallbacks();
            }
            h.ctrl->deref(&cleanup_xsink);
            cleanup_xsink.clear();
        }
        throw;
    }
    // the callbacks have run when this returns
    for (auto& h : held) {
        h.ctrl->flushCallbacks();
        h.ctrl->deref(xsink);
    }
    return held.size();
}

bool AsyncIoControllerPriv::dbgHoldTimerCallback(ResolvedCallReferenceNode* code, const std::string& owner,
        AsyncIoSandboxContext& sandbox_ctx, AsyncIoRuntimeOptions& runtime_po,
        qore_program_id_t cb_app_id, int64_t timer_id) {
    AsyncIoDebugHeldTimers& state = AsyncIoDebugHeldTimers::get();
    if (!state.hold.load(std::memory_order_acquire)) {
        return false;
    }
    AutoLocker al(state.lock);
    if (!state.hold.load(std::memory_order_relaxed)) {
        return false;
    }
    // a callback that cannot be held is dispatched as usual by the caller, with its context and options: the room is
    // made and the owner copied first, and the context and options are moved (after the owner, in the order of the
    // members) and the controller referenced only once nothing can throw any more; moving the entry into the room
    // made for it does not throw
    try {
        if (state.fail_next) {
            state.fail_next = false;
            throw std::bad_alloc();
        }
        if (state.held.size() == state.held.capacity()) {
            state.held.reserve(state.held.empty() ? 8 : state.held.size() * 2);
        }
        AsyncIoDebugHeldTimers::Held h{this, code, owner, std::move(sandbox_ctx), std::move(runtime_po),
            cb_app_id, timer_id};
        ref();
        state.held.push_back(std::move(h));
    } catch (std::bad_alloc&) {
        return false;
    }
    state.cond.broadcast();
    return true;
}

// the step results held by the dbg_async_io_hold_step_results() test hook; see dbgHoldStepResults()
namespace {
struct AsyncIoDebugHeldStepResults {
    //! True while step results are held; checked without the lock first
    std::atomic<bool> hold{false};
    QoreThreadLock lock;
    QoreCondition cond;
    struct Held {
        AsyncIoControllerPriv* ctrl;
        std::string key;
        uint64_t op_id;
        int thread_idx;
        QoreHashNode* new_poll_info;
        QoreHashNode* ex_hash;
        AsyncIoStepEnd end;
        bool has_state;
        std::string state;
        bool module_cleanup_delegate;
        AsyncIoExceptionRef op_ex;
        AsyncIoSandboxContext ctx;
    };
    std::vector<Held> held;

    //! Returns the state, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugHeldStepResults& get() {
        static AsyncIoDebugHeldStepResults* state = new AsyncIoDebugHeldStepResults;
        return *state;
    }
};
}

void AsyncIoControllerPriv::dbgHoldStepResults(bool hold) {
    AsyncIoDebugHeldStepResults& state = AsyncIoDebugHeldStepResults::get();
    AutoLocker al(state.lock);
    state.hold.store(hold, std::memory_order_release);
}

bool AsyncIoControllerPriv::dbgWaitHeldStepResults(size_t count, int64_t timeout_ms) {
    AsyncIoDebugHeldStepResults& state = AsyncIoDebugHeldStepResults::get();
    // on the monotonic clock (see dbgWaitHeldTimerCallbacks())
    int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (state.held.size() < count) {
        int64_t remaining = deadline - get_epoch_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(remaining));
    }
    return true;
}

size_t AsyncIoControllerPriv::dbgReleaseHeldStepResults(ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    AsyncIoDebugHeldStepResults& state = AsyncIoDebugHeldStepResults::get();
    std::vector<AsyncIoDebugHeldStepResults::Held> held;
    {
        AutoLocker al(state.lock);
        held.swap(state.held);
    }
    for (auto& h : held) {
        // the hashes are taken over by the call; cancelByProgram() can be waiting for this result or a later one, so
        // a failure to queue it or to release the controller ends the process
        [&]() noexcept {
            h.ctrl->enqueueContinuePollResultIntern(h.key, h.op_id, h.thread_idx, h.new_poll_info, h.ex_hash,
                h.end, h.has_state ? &h.state : nullptr, h.module_cleanup_delegate, std::move(h.op_ex), h.ctx);
            h.new_poll_info = nullptr;
            h.ex_hash = nullptr;
            AsyncIoControllerPriv* ctrl = h.ctrl;
            h.ctrl = nullptr;
            ctrl->deref(xsink);
        }();
    }
    return held.size();
}

// the onComplete() work items of the module cleanup held by the dbg_async_io_hold_module_cleanup_work() test hook
// (qore#6928); see dbgHoldModuleCleanupWork()
namespace {
struct AsyncIoDebugHeldModuleCleanupWork {
    //! True while such items are held; checked without the lock first
    std::atomic<bool> hold{false};
    //! True if the stream data and poll-complete notifications of such operations are held too
    std::atomic<bool> hold_stream_data{false};
    QoreThreadLock lock;
    //! the items held, with the dispatcher lane that they were queued to
    std::vector<std::pair<QoreCallDispatchLane*, QoreCallDispatchLane::AsyncWorkItem>> held;
    //! signaled when an item is held (dbgWaitHeldModuleCleanupWork())
    QoreCondition held_cond;
    //! the tasks held (qore_dbg_hold_module_cleanup_task()), signaled when one is released
    QoreCondition task_cond;
    //! the number of tasks held that the module cleanup counts, and of those that it does not
    int held_counted_tasks = 0;
    int held_uncounted_tasks = 0;
    //! incremented when the counted tasks held are released, and when the hold ends
    uint64_t counted_task_release_gen = 0;
    uint64_t task_hold_end_gen = 0;

    //! Returns the state, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugHeldModuleCleanupWork& get() {
        static AsyncIoDebugHeldModuleCleanupWork* state = new AsyncIoDebugHeldModuleCleanupWork;
        return *state;
    }
};
}

void AsyncIoControllerPriv::dbgHoldModuleCleanupWork(bool hold, bool stream_data) {
    AsyncIoDebugHeldModuleCleanupWork& state = AsyncIoDebugHeldModuleCleanupWork::get();
    AutoLocker al(state.lock);
    state.hold_stream_data.store(hold && stream_data, std::memory_order_release);
    state.hold.store(hold, std::memory_order_release);
    if (!hold && (state.held_counted_tasks || state.held_uncounted_tasks)) {
        // the tasks held run now
        ++state.counted_task_release_gen;
        ++state.task_hold_end_gen;
        state.held_counted_tasks = state.held_uncounted_tasks = 0;
        state.task_cond.broadcast();
    }
}

//! Holds @a item if it is an onComplete() that the module cleanup hands over while the test hook holds them
/** Takes over the item and returns true if it is held
*/
//! true while the current thread re-queues the items held, which are not held again
static thread_local bool dbg_requeue_held_module_cleanup_work = false;

bool QoreCallDispatchLane::dbgHoldModuleCleanupWorkItem(AsyncWorkItem& item) {
    AsyncIoDebugHeldModuleCleanupWork& state = AsyncIoDebugHeldModuleCleanupWork::get();
    if (dbg_requeue_held_module_cleanup_work || !state.hold.load(std::memory_order_acquire)
            || (item.type != DT_ON_COMPLETE && item.type != DT_CALLBACK
                && !(state.hold_stream_data.load(std::memory_order_acquire)
                    && (item.type == DT_STREAM_DATA_NOTIFY || item.type == DT_POLL_COMPLETE_NOTIFY)))
            || !async_io_module_cleanup_delegate(item.sandbox_ctx)) {
        return false;
    }
    {
        AutoLocker al(state.lock);
        if (!state.hold.load(std::memory_order_relaxed)) {
            return false;
        }
        state.held.emplace_back(this, std::move(item));
        item.timer_id = 0;
        state.held_cond.broadcast();
    }
    // the module cleanup releases it when it waits for its work
    qore_dbg_module_cleanup_work_held();
    return true;
}

//! the releases of held test-hook work that the module cleanup's drain makes (QDMCDP_* flags)
static std::atomic<int> dbg_module_cleanup_drain_releases{0};

//! releases the held timer callbacks when the Program of a module that is deleted releases the first of its classes
/** See qore_class_private::dbg_class_release: the classes have not been released, and no lock is held
*/
static void dbg_module_class_release(const qore_class_private* cls, const QoreProgram* pgm) {
    // the Programs of the modules are deleted by the thread of the module cleanup
    if (qore_program_has_module_lifetime(pgm)) {
        qore_dbg_module_cleanup_drain_point(QDMCDP_MODULE_CLASS_RELEASE);
    }
}

void AsyncIoControllerPriv::dbgModuleCleanupDrainReleases(int flags) {
    dbg_module_cleanup_drain_releases.store(flags, std::memory_order_release);
    if (flags & QDMCDP_MODULE_CLASS_RELEASE) {
        qore_class_private::dbg_class_release.store(dbg_module_class_release);
    }
}

void qore_dbg_module_cleanup_drain_point(int point) {
    if (!(dbg_module_cleanup_drain_releases.load(std::memory_order_acquire) & point)) {
        return;
    }
    ExceptionSink xsink;
    if (point == QDMCDP_AFTER_TIMER_SCAN) {
        AsyncIoControllerPriv::dbgReleaseHeldTimerCallbacks(&xsink);
    } else if (point == QDMCDP_MODULE_CLASS_RELEASE || point == QDMCDP_USER_MODULES_DELETED) {
        // the workers have released the callbacks when the call returns
        if (size_t count = AsyncIoControllerPriv::dbgReleaseHeldTimerCallbacks(&xsink)) {
            fprintf(stderr, "held timer callbacks: %zu released (%s)\n", count, point == QDMCDP_MODULE_CLASS_RELEASE
                ? "the Program of a module releases its classes" : "the user modules have been deleted");
            fflush(stderr);
        }
    } else {
        AsyncIoControllerPriv::dbgReleaseHeldStepResults(&xsink);
    }
}

bool AsyncIoControllerPriv::dbgWaitHeldModuleCleanupWork(size_t count, const char* class_part, int64 timeout_ms) {
    AsyncIoDebugHeldModuleCleanupWork& state = AsyncIoDebugHeldModuleCleanupWork::get();
    int64 deadline_us = q_clock_getmicros_monotonic() + timeout_ms * 1000;
    AutoLocker al(state.lock);
    while (true) {
        size_t n = 0;
        for (auto& i : state.held) {
            if (!class_part || (i.second.spop_obj && strstr(i.second.spop_obj->getClassName(), class_part))) {
                ++n;
            }
        }
        if (n >= count) {
            return true;
        }
        int64 remaining_us = deadline_us - q_clock_getmicros_monotonic();
        if (remaining_us <= 0) {
            return false;
        }
        state.held_cond.wait2(state.lock, (remaining_us + 999) / 1000);
    }
}

void qore_dbg_hold_module_cleanup_task(bool counted) {
    AsyncIoDebugHeldModuleCleanupWork& state = AsyncIoDebugHeldModuleCleanupWork::get();
    if (!state.hold.load(std::memory_order_acquire)) {
        return;
    }
    SafeLocker sl(state.lock);
    if (!state.hold.load(std::memory_order_relaxed)) {
        return;
    }
    uint64_t release_gen = state.counted_task_release_gen;
    uint64_t end_gen = state.task_hold_end_gen;
    ++(counted ? state.held_counted_tasks : state.held_uncounted_tasks);
    sl.unlock();
    // the module cleanup releases it when it waits for its work, if it counts it, and else when the hold ends
    qore_dbg_module_cleanup_work_held();
    sl.lock();
    while (end_gen == state.task_hold_end_gen && (!counted || release_gen == state.counted_task_release_gen)) {
        state.task_cond.wait(state.lock);
    }
}

void qore_dbg_release_held_module_cleanup_work(const char* by, bool end_hold) {
    AsyncIoDebugHeldModuleCleanupWork& state = AsyncIoDebugHeldModuleCleanupWork::get();
    std::vector<std::pair<QoreCallDispatchLane*, QoreCallDispatchLane::AsyncWorkItem>> held;
    bool hold_ended = false;
    int tasks = 0;
    {
        AutoLocker al(state.lock);
        // the tasks held: those that the cleanup counts when it waits for its work, all when the hold ends
        tasks = state.held_counted_tasks + (end_hold ? state.held_uncounted_tasks : 0);
        if (end_hold && state.hold.load(std::memory_order_relaxed)) {
            // the work that the cleanup hands over from now on is queued
            state.hold.store(false, std::memory_order_release);
            hold_ended = true;
        }
        // printed before the tasks are released, under the lock that they wait with: a task released prints its own
        // output only after these lines, whose order a test checks
        if (hold_ended) {
            fprintf(stderr, "held module cleanup work: the hold ends (%s)\n", by);
            fflush(stderr);
        }
        if (tasks) {
            fprintf(stderr, "held module cleanup work: %d task%s released (%s)\n", tasks, tasks == 1 ? "" : "s",
                by);
            fflush(stderr);
            ++state.counted_task_release_gen;
            state.held_counted_tasks = 0;
            if (end_hold) {
                ++state.task_hold_end_gen;
                state.held_uncounted_tasks = 0;
            }
            state.task_cond.broadcast();
        }
        if (end_hold) {
            held.swap(state.held);
        } else {
            // the cleanup waits only for the work that it counts: work whose context is delegated but not counted
            // (an operation that work of the cleanup submitted) stays held until the hold ends (qore#7027)
            // the stream data and poll-complete notifications held only after its deadline, as the test hook holds
            // them to make the frames that they bring be processed in the work of the cleanup after its deadline
            const bool deadline_passed = qore_module_cleanup_deadline_passed();
            auto it = state.held.begin();
            while (it != state.held.end()) {
                if (((it->second.sandbox_ctx && it->second.sandbox_ctx->module_cleanup_work)
                        || it->second.module_cleanup_work)
                    && (deadline_passed || (it->second.type != QoreCallDispatcher::DT_STREAM_DATA_NOTIFY
                        && it->second.type != QoreCallDispatcher::DT_POLL_COMPLETE_NOTIFY))) {
                    held.push_back(std::move(*it));
                    it = state.held.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    if (held.empty()) {
        return;
    }
    fprintf(stderr, "held module cleanup work: %zu released (%s)\n", held.size(), by);
    fflush(stderr);
    // the items are queued, not held again, also if one of the calls throws
    struct RequeueHelper {
        RequeueHelper() {
            dbg_requeue_held_module_cleanup_work = true;
        }
        ~RequeueHelper() {
            dbg_requeue_held_module_cleanup_work = false;
        }
    } requeue_helper;
    for (auto& i : held) {
        i.second.dbg_held_module_cleanup_work = true;
        i.first->enqueue(std::move(i.second));
    }
}

bool AsyncIoControllerPriv::dbgHoldStepResult(const std::string& key, uint64_t op_id, int thread_idx,
        QoreHashNode* new_poll_info, QoreHashNode* ex_hash, AsyncIoStepEnd end, const std::string* state,
        const AsyncIoExceptionRef& op_ex, const AsyncIoSandboxContext& ctx) {
    AsyncIoDebugHeldStepResults& hstate = AsyncIoDebugHeldStepResults::get();
    if (!hstate.hold.load(std::memory_order_acquire)) {
        return false;
    }
    // taken before the lock, as the worker would send it
    bool delegate = commandModuleCleanupDelegation();
    AutoLocker al(hstate.lock);
    if (!hstate.hold.load(std::memory_order_relaxed)) {
        return false;
    }
    // a result that cannot be held is sent as usual
    try {
        hstate.held.push_back({this, key, op_id, thread_idx, new_poll_info, ex_hash, end, state != nullptr,
            state ? *state : std::string(), delegate, op_ex, ctx});
    } catch (std::bad_alloc&) {
        return false;
    }
    ref();
    hstate.cond.broadcast();
    return true;
}

int64_t AsyncIoControllerPriv::dbgDispatchHeldOffIoThreadReleases(size_t count, int64_t timeout_ms,
        ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    AsyncIoDebugHeldReleases& state = AsyncIoDebugHeldReleases::get();
    std::vector<std::unique_ptr<AsyncIoDeferredRelease>> held;
    {
        // on the monotonic clock (see dbgWaitHeldTimerCallbacks())
        int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
        AutoLocker al(state.lock);
        while (state.held.size() < count) {
            int64_t remaining = deadline - get_epoch_us() / 1000;
            if (remaining <= 0) {
                return -1;
            }
            state.cond.wait(state.lock, static_cast<int>(remaining));
        }
        state.hold.store(false, std::memory_order_release);
        held.swap(state.held);
    }
    AsyncIoControllerPriv* ctrl;
    {
        AutoLocker al(aio_singleton_lock);
        ctrl = aio_singleton;
        if (ctrl) {
            ctrl->ref();
        }
    }
    if (!ctrl) {
        // no controller to dispatch them to: they are released here
        for (auto& refs : held) {
            refs->release(xsink);
        }
        return held.size();
    }
    int64_t rv = held.size();
    ctrl->ensureCallDispatcher();
    QoreCallDispatcher* cd = ctrl->call_dispatcher.load(std::memory_order_acquire);
    for (auto& refs : held) {
        cd->dispatchReleaseAsync(refs.release());
    }
    // the releases have run when this returns
    ctrl->flushCallbacks();
    ctrl->deref(xsink);
    return rv;
}

int64 AsyncIoControllerPriv::dbgWaitReleases(int64 timeout_ms, ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    if (timeout_ms < 0) {
        timeout_ms = 30000;
    }
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AsyncIoDebugPendingReleases& state = AsyncIoDebugPendingReleases::get();
    int64 rv = -1;
    while (true) {
        if (qore_check_cancel(xsink, "waiting for async I/O releases")) {
            return -1;
        }
        int64 made;
        // true if no set waits for its release at the start of this pass
        bool idle;
        {
            AutoLocker al(state.lock);
            made = state.made;
            idle = !state.pending;
            if (rv < 0) {
                rv = state.pending;
            }
        }
        AsyncIoControllerPriv* ctrl;
        {
            AutoLocker al(aio_singleton_lock);
            ctrl = aio_singleton;
            if (ctrl) {
                ctrl->ref();
            }
        }
        int64_t cb_before = ctrl ? ctrl->dbgCallbackCount() : 0;
        bool cb_quiescent = true;
        if (ctrl) {
            ON_BLOCK_EXIT([ctrl, xsink]() {
                ctrl->deref(xsink);
            });
            // a cancellation with a key that no operation has does nothing but wait until each I/O thread has
            // processed its command.  A thread hands over the references of an operation before it processes its next
            // command, so those of every operation that it had ended before this pass are counted then
            if (!ctrl->forked()) {
                ctrl->cancelByKeyOnAllThreads("dbg-wait-releases", xsink);
                if (*xsink) {
                    return -1;
                }
                // Wait for all non-continuePoll callback workers to finish their derefs and
                // clear_all_program_thread_local_data() (timed, cancellable, and skipping the calling worker's own
                // callback if called from a callback worker).
                if (!ctrl->dbgWaitForCallbacksIdle(deadline_us, timeout_ms, xsink)) {
                    return -1;
                }
            }
            cb_quiescent = (ctrl->dbgCallbackCount() == cb_before);
        }
        if (*xsink) {
            return -1;
        }
        AutoLocker al(state.lock);
        ++state.waiting;
        ON_BLOCK_EXIT([&state] () { --state.waiting; });
        // for dbgWaitReleaseWaiter()
        state.cond.broadcast();
        while (state.pending) {
            int64 remaining_us = deadline_us - q_get_monotonic_us();
            if (remaining_us <= 0) {
                xsink->raiseException("ASYNC-IO-RELEASE-TIMEOUT", "timed out after " QLLD " ms waiting for the "
                    "release of " QLLD " set(s) of references that the async I/O threads handed over", timeout_ms,
                    state.pending);
                return -1;
            }
            int rc = state.cond.waitWithInterrupt(state.lock, (remaining_us + 999) / 1000, xsink);
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                return -1;
            }
            if (rc == QORE_COND_RESULT_TIMEOUT) {
                xsink->raiseException("ASYNC-IO-RELEASE-TIMEOUT", "timed out after " QLLD " ms waiting for the "
                    "release of " QLLD " set(s) of references that the async I/O threads handed over", timeout_ms,
                    state.pending);
                return -1;
            }
        }
        // the destructors and callbacks that ran can have ended other operations or submitted new callbacks: the wait
        // ends with a pass in which nothing was pending and no new releases or callbacks were queued
        if (idle && state.made == made && cb_quiescent) {
            return rv;
        }
        if (q_get_monotonic_us() >= deadline_us) {
            xsink->raiseException("ASYNC-IO-RELEASE-TIMEOUT", "timed out after " QLLD " ms: the async I/O threads "
                "or callbacks hand over more work all the time", timeout_ms);
            return -1;
        }
    }
}

int64_t AsyncIoControllerPriv::dbgCallbackCount() {
    QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
    return cd ? cd->dbgCallbackCount() : 0;
}

bool AsyncIoControllerPriv::dbgWaitForCallbacksIdle(int64 deadline_us, int64 timeout_ms, ExceptionSink* xsink) {
    if (forked()) {
        return true;
    }
    QoreCallDispatcher* cd = nullptr;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (!cd) {
        return true;
    }
    return cd->dbgWaitForIdleTimed(deadline_us, timeout_ms, xsink);
}

bool AsyncIoControllerPriv::dbgWaitReleaseWaiter(int64 timeout_ms) {
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AsyncIoDebugPendingReleases& state = AsyncIoDebugPendingReleases::get();
    AutoLocker al(state.lock);
    while (!state.waiting || !state.pending) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>((remaining_us + 999) / 1000));
    }
    return true;
}

namespace {
struct AsyncIoDebugBeforeClearTldHold {
    QoreThreadLock lock;
    QoreCondition cond;
    std::atomic<bool> armed{false};
    int held = 0;

    static AsyncIoDebugBeforeClearTldHold& get() {
        static AsyncIoDebugBeforeClearTldHold* state = new AsyncIoDebugBeforeClearTldHold;
        return *state;
    }
};
}

void AsyncIoControllerPriv::dbgHoldBeforeClearTld(bool hold) {
    AsyncIoDebugBeforeClearTldHold& state = AsyncIoDebugBeforeClearTldHold::get();
    AutoLocker al(state.lock);
    state.armed.store(hold, std::memory_order_release);
    if (!hold) {
        state.cond.broadcast();
    }
}

bool AsyncIoControllerPriv::dbgWaitBeforeClearTldHeld(int64 timeout_ms) {
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AsyncIoDebugBeforeClearTldHold& state = AsyncIoDebugBeforeClearTldHold::get();
    AutoLocker al(state.lock);
    while (!state.held) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>((remaining_us + 999) / 1000));
    }
    return true;
}

void AsyncIoControllerPriv::dbgMaybeHoldBeforeClearTld() {
    AsyncIoDebugBeforeClearTldHold& state = AsyncIoDebugBeforeClearTldHold::get();
    if (!state.armed.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(state.lock);
    if (!state.armed.load(std::memory_order_acquire)) {
        return;
    }
    ++state.held;
    state.cond.broadcast();
    while (state.armed.load(std::memory_order_acquire)) {
        state.cond.wait(state.lock);
    }
    --state.held;
    state.cond.broadcast();
}

void AsyncIoControllerPriv::dbgHoldOffIoThreadReleases(bool hold, ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    AsyncIoDebugHeldReleases& state = AsyncIoDebugHeldReleases::get();
    std::vector<std::unique_ptr<AsyncIoDeferredRelease>> held;
    {
        AutoLocker al(state.lock);
        state.hold.store(hold, std::memory_order_release);
        if (!hold) {
            held.swap(state.held);
        }
    }
    for (auto& refs : held) {
        refs->release(xsink);
    }
}

// the pauses after a delivery requested by the dbg_async_io_pause_after_delivery() and
// dbg_async_io_pause_after_step_result() test hooks; see dbgPauseAfterDelivery()
namespace {
struct AsyncIoDebugDeliveryPause {
    //! True while a pause is requested and not taken yet; checked without the lock first
    std::atomic<bool> requested{false};
    QoreThreadLock lock;
    QoreCondition cond;
    //! True from the time a delivery takes the pause until it is ended
    bool paused = false;
    //! True if a delivery took the pause since it was requested
    bool taken = false;

    //! Returns the state of the given pause point, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugDeliveryPause& get(AsyncIoControllerPriv::DbgPausePoint point) {
        static AsyncIoDebugDeliveryPause* delivery = new AsyncIoDebugDeliveryPause;
        static AsyncIoDebugDeliveryPause* step_result = new AsyncIoDebugDeliveryPause;
        return point == AsyncIoControllerPriv::DBG_PAUSE_STEP_RESULT ? *step_result : *delivery;
    }
};
}

bool AsyncIoControllerPriv::dbgPauseAfterDelivery(DbgPausePoint point, bool pause) {
    assert(!on_async_io_thread);
    AsyncIoDebugDeliveryPause& state = AsyncIoDebugDeliveryPause::get(point);
    AutoLocker al(state.lock);
    bool rv = state.taken;
    state.taken = false;
    state.paused = false;
    state.requested.store(pause, std::memory_order_release);
    state.cond.broadcast();
    return rv;
}

bool AsyncIoControllerPriv::dbgTakeDeliveryPause(DbgPausePoint point) {
    AsyncIoDebugDeliveryPause& state = AsyncIoDebugDeliveryPause::get(point);
    // only an I/O thread (a callback worker for a step's result) pauses: another thread that delivers a result can
    // be the one that waits for it
    bool on_point_thread = point == DBG_PAUSE_STEP_RESULT ? on_callback_worker : on_async_io_thread;
    if (!on_point_thread || !state.requested.load(std::memory_order_acquire)) {
        return false;
    }
    AutoLocker al(state.lock);
    if (!state.requested.load(std::memory_order_relaxed)) {
        return false;
    }
    state.requested.store(false, std::memory_order_relaxed);
    state.paused = true;
    state.taken = true;
    return true;
}

void AsyncIoControllerPriv::dbgWaitAfterDelivery(DbgPausePoint point) {
    AsyncIoDebugDeliveryPause& state = AsyncIoDebugDeliveryPause::get(point);
    AutoLocker al(state.lock);
    while (state.paused) {
        state.cond.wait(state.lock);
    }
}

// the timing of the completions of the operations, by owner, for dbg_get_async_io_completion_timing() (qore#7694): the
// armed deadline of an operation's timeout and the time of the push of its completion; the table keeps the last
// 4096 owners that armed a deadline
namespace {
struct AsyncIoDebugCompletionTimings {
    struct Entry {
        int64 armed_deadline_us = 0;
        int64 enqueued_us = 0;
    };

    static constexpr size_t MaxEntries = 4096;

    QoreThreadLock lock;
    std::unordered_map<std::string, Entry> entries;
    //! the owners in the order in which they were first recorded, to drop the oldest
    std::deque<std::string> order;

    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkThreadLock fork_handler{lock, QFLR_LEAF, "dbg_async_io_completion_timings"};

    static AsyncIoDebugCompletionTimings& get() {
        return state.value;
    }

private:
    static QoreNeverDestroyed<AsyncIoDebugCompletionTimings> state;
};

QoreNeverDestroyed<AsyncIoDebugCompletionTimings> AsyncIoDebugCompletionTimings::state;
}

void AsyncIoControllerPriv::dbgNoteArmedDeadline(const std::string& owner, int64 deadline_us) {
    AsyncIoDebugCompletionTimings& t = AsyncIoDebugCompletionTimings::get();
    AutoLocker al(t.lock);
    auto it = t.entries.find(owner);
    if (it == t.entries.end()) {
        if (t.order.size() >= AsyncIoDebugCompletionTimings::MaxEntries) {
            t.entries.erase(t.order.front());
            t.order.pop_front();
        }
        t.order.push_back(owner);
        it = t.entries.emplace(owner, AsyncIoDebugCompletionTimings::Entry()).first;
    }
    // a new operation of the same owner replaces the timing of the earlier one
    it->second.armed_deadline_us = deadline_us;
    it->second.enqueued_us = 0;
}

void AsyncIoControllerPriv::dbgNoteCompletionEnqueued(const std::string& owner) {
    AsyncIoDebugCompletionTimings& t = AsyncIoDebugCompletionTimings::get();
    // taken before the lock, so that the time is not the time that the lock was held up
    int64 now_us = q_get_monotonic_us();
    AutoLocker al(t.lock);
    auto it = t.entries.find(owner);
    if (it != t.entries.end() && !it->second.enqueued_us) {
        it->second.enqueued_us = now_us;
    }
}

bool AsyncIoControllerPriv::dbgGetCompletionTiming(const std::string& owner, int64& armed_deadline_us,
        int64& enqueued_us) {
    AsyncIoDebugCompletionTimings& t = AsyncIoDebugCompletionTimings::get();
    AutoLocker al(t.lock);
    auto it = t.entries.find(owner);
    if (it == t.entries.end()) {
        return false;
    }
    armed_deadline_us = it->second.armed_deadline_us;
    enqueued_us = it->second.enqueued_us;
    return true;
}

// the pauses of the cancellation of a Program's operations requested by the dbg_async_io_pause_cancel_point() test
// hook; see dbgPauseCancelPoint()
namespace {
struct AsyncIoDebugCancelPause {
    //! True while a pause is requested and not taken yet; checked without the lock first
    std::atomic<bool> requested{false};
    QoreThreadLock lock;
    QoreCondition cond;
    //! True from the time a thread takes the pause until it is ended
    bool paused = false;
    //! True if a thread took the pause since it was requested
    bool taken = false;

    //! Returns the state of the given point, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugCancelPause& get(int point) {
        static AsyncIoDebugCancelPause* states = new AsyncIoDebugCancelPause[AsyncIoControllerPriv::DBG_CANCEL_POINT_COUNT];
        return states[point];
    }
};
}

bool AsyncIoControllerPriv::dbgPauseCancelPoint(int point, bool pause) {
    AsyncIoDebugCancelPause& state = AsyncIoDebugCancelPause::get(point);
    AutoLocker al(state.lock);
    bool rv = state.taken;
    state.taken = false;
    state.paused = false;
    state.requested.store(pause, std::memory_order_release);
    state.cond.broadcast();
    return rv;
}

bool AsyncIoControllerPriv::dbgWaitCancelPointTaken(int point, int timeout_ms) {
    AsyncIoDebugCancelPause& state = AsyncIoDebugCancelPause::get(point);
    // on the monotonic clock (see dbgWaitHeldTimerCallbacks())
    int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (!state.taken) {
        int64_t remaining = deadline - get_epoch_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(remaining));
    }
    return true;
}

bool AsyncIoControllerPriv::dbgCancelPauseArmed(int point) {
    return AsyncIoDebugCancelPause::get(point).requested.load(std::memory_order_acquire);
}

void AsyncIoControllerPriv::dbgTakeCancelPause(int point) {
    AsyncIoDebugCancelPause& state = AsyncIoDebugCancelPause::get(point);
    if (!state.requested.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(state.lock);
    if (!state.requested.load(std::memory_order_relaxed)) {
        return;
    }
    state.requested.store(false, std::memory_order_relaxed);
    state.paused = true;
    state.taken = true;
    state.cond.broadcast();
    while (state.paused) {
        state.cond.wait(state.lock);
    }
}

void AsyncIoControllerPriv::dbgNoteCancelPoint(int point) {
    AsyncIoDebugCancelPause& state = AsyncIoDebugCancelPause::get(point);
    if (!state.requested.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(state.lock);
    if (state.requested.load(std::memory_order_relaxed)) {
        state.requested.store(false, std::memory_order_relaxed);
        state.taken = true;
        state.cond.broadcast();
    }
}

// the pause before the registration of an operation's wait requested by the dbg_async_io_pause_wait_registration()
// test hook; see dbgPauseWaitRegistration() (qore#8092)
namespace {
struct AsyncIoDebugWaitRegistrationPause {
    //! True while a pause is requested and not taken yet; checked without the lock first
    std::atomic<bool> requested{false};
    QoreThreadLock lock;
    QoreCondition cond;
    //! The part of the key of the operation whose registration pauses
    std::string key_part;
    //! The I/O thread that took the pause
    int thread_idx = -1;
    //! True from the time a thread takes the pause until it is ended
    bool paused = false;
    //! True if a thread took the pause since it was requested
    bool taken = false;
    //! True once a close of a socket waits for an I/O thread while the pause is taken
    bool close_waits = false;

    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkThreadLock fork_handler{lock, QFLR_LEAF, "dbg_async_io_wait_registration_pause", QFLM_ACQUIRE, false,
        {&cond}};

    //! Returns the state, which is never destroyed (see AsyncIoDebugHeldReleases::get())
    static AsyncIoDebugWaitRegistrationPause& get() {
        return state.value;
    }

private:
    static QoreNeverDestroyed<AsyncIoDebugWaitRegistrationPause> state;
};

QoreNeverDestroyed<AsyncIoDebugWaitRegistrationPause> AsyncIoDebugWaitRegistrationPause::state;
}

bool AsyncIoControllerPriv::dbgPauseWaitRegistration(const char* key_part) {
    AsyncIoDebugWaitRegistrationPause& state = AsyncIoDebugWaitRegistrationPause::get();
    AutoLocker al(state.lock);
    bool rv = state.taken;
    state.taken = false;
    state.paused = false;
    state.close_waits = false;
    state.thread_idx = -1;
    state.key_part = key_part ? key_part : "";
    state.requested.store(key_part != nullptr, std::memory_order_release);
    state.cond.broadcast();
    return rv;
}

bool AsyncIoControllerPriv::dbgWaitWaitRegistrationPaused(int timeout_ms) {
    AsyncIoDebugWaitRegistrationPause& state = AsyncIoDebugWaitRegistrationPause::get();
    // on the monotonic clock (see dbgWaitHeldTimerCallbacks())
    int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (!state.taken) {
        int64_t remaining = deadline - get_epoch_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(remaining));
    }
    return true;
}

bool AsyncIoControllerPriv::dbgWaitWaitRegistrationCloseWaits(int timeout_ms) {
    AsyncIoDebugWaitRegistrationPause& state = AsyncIoDebugWaitRegistrationPause::get();
    // on the monotonic clock (see dbgWaitHeldTimerCallbacks())
    int64_t deadline = get_epoch_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (!state.close_waits) {
        int64_t remaining = deadline - get_epoch_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(remaining));
    }
    return true;
}

void AsyncIoControllerPriv::dbgNoteCloseWaitsForIoThread(int thread_idx) {
    AsyncIoDebugWaitRegistrationPause& state = AsyncIoDebugWaitRegistrationPause::get();
    AutoLocker al(state.lock);
    if (state.paused && state.thread_idx == thread_idx) {
        state.close_waits = true;
        state.cond.broadcast();
    }
}

void AsyncIoControllerPriv::dbgTakeWaitRegistrationPause(const std::string& key, int thread_idx) {
    AsyncIoDebugWaitRegistrationPause& state = AsyncIoDebugWaitRegistrationPause::get();
    if (!state.requested.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(state.lock);
    if (!state.requested.load(std::memory_order_relaxed) || key.find(state.key_part) == std::string::npos) {
        return;
    }
    state.requested.store(false, std::memory_order_relaxed);
    state.paused = true;
    state.taken = true;
    state.thread_idx = thread_idx;
    state.cond.broadcast();
    while (state.paused) {
        state.cond.wait(state.lock);
    }
}

//! the calls of callAbort() in this process; see dbgAbortCalls()
static std::atomic<int64> dbg_abort_calls{0};
//! the idle period before an I/O thread stops; see dbgSetAutostopGrace()
static std::atomic<int64> dbg_autostop_grace_us{-1};
//! see dbgQuitBatchAttaches()
static std::atomic<int64> dbg_quit_batch_attaches{0};
//! see dbgStopDetachedDuringCancel()
static std::atomic<int64> dbg_stop_detached_during_cancel{0};

//! see dbgDropSocketInStep(): the operation, which gives the values below to its step, the socket, and if it is closed
static std::atomic<const SocketPollOperationBase*> dbg_step_drop_op{nullptr};
static QoreSocketObject* dbg_step_drop_sock = nullptr;
static bool dbg_step_drop_close = false;

bool AsyncIoControllerPriv::dbgDropSocketInStep(const SocketPollOperationBase* op, QoreSocketObject* sock, bool close) {
    if (dbg_step_drop_op.load(std::memory_order_acquire)) {
        return false;
    }
    dbg_step_drop_sock = sock;
    dbg_step_drop_close = close;
    dbg_step_drop_op.store(op, std::memory_order_release);
    return true;
}

void AsyncIoControllerPriv::dbgRunStepSocketDrop(const SocketPollOperationBase* op) {
    if (dbg_step_drop_op.load(std::memory_order_acquire) != op) {
        return;
    }
    QoreSocketObject* sock = dbg_step_drop_sock;
    ExceptionSink xsink;
    if (dbg_step_drop_close) {
        closeSocketOnController(sock, sock->getIoIdentityHash(), &xsink);
    }
    releasePollable(sock, &xsink);
    dbg_step_drop_op.store(nullptr, std::memory_order_release);
}

//! see dbgWatchReleases(): the object, and the counts of the releases of references to it
static std::atomic<const AbstractPollableIoObjectBase*> dbg_watched_pollable{nullptr};
static std::atomic<int64> dbg_watched_releases{0};
static std::atomic<int64> dbg_watched_releases_sandboxed{0};

void AsyncIoControllerPriv::dbgWatchReleases(const AbstractPollableIoObjectBase* sock) {
    dbg_watched_pollable.store(nullptr, std::memory_order_seq_cst);
    dbg_watched_releases.store(0, std::memory_order_seq_cst);
    dbg_watched_releases_sandboxed.store(0, std::memory_order_seq_cst);
    dbg_watched_pollable.store(sock, std::memory_order_seq_cst);
}

void AsyncIoControllerPriv::dbgGetWatchedReleases(int64& all, int64& sandboxed) {
    // a release is counted as one of a sandbox first
    all = dbg_watched_releases.load(std::memory_order_seq_cst);
    sandboxed = dbg_watched_releases_sandboxed.load(std::memory_order_seq_cst);
}

void AsyncIoControllerPriv::dbgNoteWatchedRelease(const AbstractPollableIoObjectBase* sock,
        const AsyncIoSandboxContext* ctx) {
    if (dbg_watched_pollable.load(std::memory_order_acquire) != sock) {
        return;
    }
    const AsyncIoSandboxContext c = ctx ? *ctx : AsyncIoWorkScope::getContext();
    if (c && c->origin_sandboxed) {
        dbg_watched_releases_sandboxed.fetch_add(1, std::memory_order_seq_cst);
    }
    dbg_watched_releases.fetch_add(1, std::memory_order_seq_cst);
}

int64 AsyncIoControllerPriv::dbgStopDetachedDuringCancel() {
    return dbg_stop_detached_during_cancel.load(std::memory_order_acquire);
}

void AsyncIoControllerPriv::dbgSetAutostopGrace(int64 us) {
    dbg_autostop_grace_us.store(us, std::memory_order_release);
}

int64 AsyncIoControllerPriv::dbgQuitBatchAttaches() {
    return dbg_quit_batch_attaches.load(std::memory_order_acquire);
}

int64 AsyncIoControllerPriv::dbgAbortCalls() {
    return dbg_abort_calls.load(std::memory_order_acquire);
}

void AsyncIoControllerPriv::dbgEndCancelPause(int point) {
    AsyncIoDebugCancelPause& state = AsyncIoDebugCancelPause::get(point);
    AutoLocker al(state.lock);
    if (state.paused) {
        state.paused = false;
        state.cond.broadcast();
    }
}
#endif

int64 AsyncIoControllerPriv::autostopGraceUs() {
#ifdef DEBUG
    int64 us = dbg_autostop_grace_us.load(std::memory_order_acquire);
    if (us >= 0) {
        return us;
    }
#endif
    return AUTOSTOP_GRACE_US;
}

void AsyncIoControllerPriv::releaseOffIoThread(AsyncIoDeferredRelease& refs, ExceptionSink* xsink) {
    if (refs.empty()) {
        return;
    }
    if (!on_async_io_thread) {
        refs.release(xsink);
        return;
    }
    ensureCallDispatcher();
    std::unique_ptr<AsyncIoDeferredRelease> deferred(new AsyncIoDeferredRelease(refs));
    refs = AsyncIoDeferredRelease();
#ifdef DEBUG
    deferred->dbgSetPending();
    {
        AsyncIoDebugHeldReleases& state = AsyncIoDebugHeldReleases::get();
        if (state.hold.load(std::memory_order_acquire)) {
            AutoLocker al(state.lock);
            if (state.hold.load(std::memory_order_relaxed)) {
                state.held.push_back(std::move(deferred));
                state.cond.broadcast();
                return;
            }
        }
    }
#endif
    call_dispatcher.load(std::memory_order_acquire)->dispatchReleaseAsync(deferred.release());
}

void AsyncIoControllerPriv::releaseOffIoThread(AsyncIoDeferredRelease& refs, ExceptionSink* xsink,
        AsyncIoSyncRelease* sync_release) {
    if (sync_release && on_async_io_thread && !refs.empty()) {
#ifdef DEBUG
        // a test that holds the releases (dbg_async_io_hold_releases()) holds those of synchronous operations as well;
        // keep dbg_sync_pending attached so qore_dbg_wait_sync_releases() waits until the held references are released
        if (AsyncIoDebugHeldReleases::get().hold.load(std::memory_order_acquire)) {
            refs.dbg_sync_pending = sync_release->dbg_controller_handle.lock();
            releaseOffIoThread(refs, xsink);
            return;
        }
#endif
        if (sync_release->add(refs)) {
#ifdef DEBUG
            qore_dbg_sync_release_taken.fetch_add(1, std::memory_order_relaxed);
#endif
            return;
        }
#ifdef DEBUG
        qore_dbg_sync_release_refused.fetch_add(1, std::memory_order_relaxed);
        // the operation counts for its caller's thread until these references have been released (see
        // qore_dbg_wait_sync_releases()); the controller still holds a copy of the handle, as the caller of this
        // function holds the pointer
        refs.dbg_sync_pending = sync_release->dbg_controller_handle.lock();
#endif
    }
    releaseOffIoThread(refs, xsink);
}

void AsyncIoControllerPriv::releaseObject(QoreObject* obj, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    if (!obj) {
        return;
    }
    if (on_async_io_thread && qore_object_private::get(*obj)->tryDerefNotLast()) {
        return;
    }
    AsyncIoDeferredRelease refs;
    refs.sock_obj = obj;
    refs.setContext(ctx);
    try {
        releaseOffIoThread(refs, xsink);
    } catch (const std::bad_alloc&) {
        // it cannot be handed to another thread, and must not be released on the I/O thread: it is left unreleased
    }
}

namespace {
//! Gives access to the reference count of private data
struct AsyncIoRefCount : public QoreReferenceCounter {
    //! Releases a reference if it is not the last one; returns true if it was released
    static bool derefNotLast(QoreReferenceCounter& o) {
        std::atomic_int& refs = o.*(&AsyncIoRefCount::references);
        int r = refs.load(std::memory_order_relaxed);
        while (r > 1) {
            if (refs.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }
};
}

void AsyncIoControllerPriv::releasePollable(AbstractPollableIoObjectBase* sock, ExceptionSink* xsink,
        const AsyncIoSandboxContext* ctx) {
    if (!on_async_io_thread) {
        sock->deref(xsink);
        return;
    }
#ifdef DEBUG
    dbgNoteWatchedRelease(sock, ctx);
#endif
    if (AsyncIoRefCount::derefNotLast(*sock)) {
        return;
    }
    AsyncIoDeferredRelease refs;
    refs.sock = sock;
    releasePrivateData(refs, xsink, ctx);
}

void AsyncIoControllerPriv::releasePollOperation(SocketPollOperationBase* spop, ExceptionSink* xsink,
        const AsyncIoSandboxContext& ctx) {
    if (!on_async_io_thread) {
        spop->deref(xsink);
        return;
    }
    if (AsyncIoRefCount::derefNotLast(*spop)) {
        return;
    }
    AsyncIoDeferredRelease refs;
    refs.spop_base = spop;
    releasePrivateData(refs, xsink, &ctx);
}

void AsyncIoControllerPriv::releasePrivateData(AsyncIoDeferredRelease& refs, ExceptionSink* xsink,
        const AsyncIoSandboxContext* ctx) {
    // the controller lives as long as its thread runs
    AsyncIoControllerPriv* ctrl = const_cast<AsyncIoControllerPriv*>(current_io_controller);
    assert(ctrl);
    try {
        // the submitter of the operation whose step drops the last reference, or whose step queued the command that
        // does, governs the release
        refs.setSubmitter(ctx ? *ctx : AsyncIoWorkScope::getContext());
        ctrl->releaseOffIoThread(refs, xsink);
    } catch (const std::bad_alloc&) {
        // as in releaseObject()
    }
}

void AsyncIoControllerPriv::releaseStepResult(QoreHashNode*& poll_info, QoreHashNode*& ex_hash,
        const AsyncIoSandboxContext& ctx, ExceptionSink* xsink, bool module_cleanup_delegate) {
    if (!poll_info && !ex_hash) {
        return;
    }
    AsyncIoDeferredRelease refs;
    refs.poll_info = poll_info;
    refs.other = ex_hash;
    poll_info = nullptr;
    ex_hash = nullptr;
    refs.setContext(ctx);
    if (module_cleanup_delegate) {
        refs.module_cleanup_delegate = true;
    }
    try {
        releaseOffIoThread(refs, xsink);
    } catch (const std::bad_alloc&) {
        // as in releaseObject()
    }
}

AsyncIoSandboxContext AsyncIoControllerPriv::getOperationContext(IoThreadContext& t, uint64_t op_id) {
    const OpCache::node_t* node = t.cache.findId(op_id);
    return node ? node->second.sandbox_ctx : AsyncIoSandboxContext();
}

void AsyncIoControllerPriv::releaseOpPollInfo(PollInfo& pinfo, ExceptionSink* xsink) {
    if (!pinfo.poll_info) {
        return;
    }
    AsyncIoDeferredRelease refs;
    refs.poll_info = pinfo.poll_info;
    pinfo.poll_info = nullptr;
    // with a reference to the operation, whose Program the release runs in
    if (pinfo.spop_base) {
        pinfo.spop_base->ref();
        refs.spop_base = pinfo.spop_base;
    } else if (pinfo.spop_obj) {
        pinfo.spop_obj->ref();
        refs.spop_obj = pinfo.spop_obj;
    }
    refs.setContext(pinfo.sandbox_ctx);
    releaseOffIoThread(refs, xsink, pinfo.sync_release.get());
}

void AsyncIoControllerPriv::releaseHeldException(AsyncIoExceptionRef& op_ex, const AsyncIoSandboxContext& ctx,
        ExceptionSink* xsink, bool module_cleanup_delegate) {
    if (!op_ex) {
        return;
    }
    // the context of the submitter kept with the exception where the caller has none (an operation that is gone, an
    // abandoned command)
    const AsyncIoSandboxContext& rel_ctx = ctx ? ctx : op_ex->getSandboxContext();
    AsyncIoDeferredRelease refs;
    refs.op_ex = std::move(op_ex);
    refs.setContext(rel_ctx);
    if (module_cleanup_delegate) {
        refs.module_cleanup_delegate = true;
    }
    try {
        releaseOffIoThread(refs, xsink);
    } catch (const std::bad_alloc&) {
        // it cannot be handed to another thread, and must not be released on the I/O thread: its values are left
        // unreleased (qore#9181)
        if (refs.op_ex) {
            refs.op_ex->abandon();
            refs.op_ex.reset();
        }
    }
}

void AsyncIoControllerPriv::dispatchNativeTask(AsyncIoNativeTask* task, AsyncIoSandboxContext sandbox_ctx) {
    std::unique_ptr<AsyncIoNativeTask> holder(task);
    ensureCallDispatcher();
    call_dispatcher.load(std::memory_order_acquire)->dispatchNativeTaskAsync(holder.release(),
        std::move(sandbox_ctx));
}

void AsyncIoControllerPriv::snapshotSocketWaitGeneration(PollInfo& pinfo, QoreHashNode* poll_info) {
    pinfo.socket_wait_generation_valid = false;
    pinfo.socket_wait_fd = -1;
    pinfo.socket_wait_fd_generation = 0;
    if (!poll_info) {
        return;
    }

    QoreValue v = poll_info->getKeyValue("socket");
    QoreObject* obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!obj) {
        return;
    }

    // A socket object that no longer provides socket private data (deleted, or torn down by an abrupt transport
    // drop while registered) leaves the wait generation invalid, as reset above; do not query it with
    // getReferencedPrivateData(), which raises and builds a backtrace.  See design/async-io-deleted-socket.md.
    ExceptionSink xsink;
    QoreSocketObject* sock = static_cast<QoreSocketObject*>(obj->getReferencedPrivateDataIfExists(CID_SOCKET));
    if (!sock) {
        return;
    }

    {
        AutoLocker al(sock->priv->m);
        qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
        if (sp->sock != QORE_INVALID_SOCKET) {
            pinfo.socket_wait_fd = sp->sock;
            pinfo.socket_wait_fd_generation = sp->fd_generation;
            pinfo.socket_wait_generation_valid = true;
#ifdef DEBUG
            // Simulate an fd swap inside the controller wait window.
            if (sp->debug_force_fd_swap_next_wait) {
                sp->debug_force_fd_swap_next_wait = false;
                ++sp->fd_generation;
            }
#endif
        }
    }

    releasePollable(sock, &xsink, &pinfo.sandbox_ctx);
    if (xsink) {
        xsink.clear();
    }
}

//! Returns true if an object that provides no pollable private data is gone, rather than not pollable
/** The private data of a builtin class is freed by the class's destructor, which runs after the object is marked as
    being deleted: an object that is current (isCurrent() is false for a deleted object and for one whose destructor
    is running, qore#8116) and is no Socket (whose socket an abrupt drop can tear down while the object lives) never
    had pollable private data, and is not pollable
*/
static bool is_pollable_object_gone(const QoreObject* obj) {
    return !obj->isCurrent() || obj->validInstanceOf(CID_SOCKET);
}

// Builds the terminal SOCKET-CLOSED exception hash delivered when the socket object backing a registered
// operation has been deleted (or, in a DEBUG build, simulated deleted by the test hook); the operation then ends
// through the normal completion-and-eviction path.  See design/async-io-deleted-socket.md.
static QoreHashNode* makeSocketObjectDeletedException(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> ex(new QoreHashNode(hashdeclExceptionInfo, xsink), xsink);
    if (!*xsink) {
        ex->setKeyValue("err", new QoreStringNode("SOCKET-CLOSED"), xsink);
        ex->setKeyValue("desc",
            new QoreStringNode("the underlying socket object was deleted or torn down while Socket async I/O was "
                "waiting for I/O readiness"), xsink);
        ex->setKeyValue("type", new QoreStringNode("User"), xsink);
    }
    return *xsink ? nullptr : ex.release();
}

QoreHashNode* AsyncIoControllerPriv::makeSocketWaitGenerationException(PollInfo& pinfo, ExceptionSink* xsink) {
    if (!pinfo.poll_info) {
        return nullptr;
    }

    QoreValue v = pinfo.poll_info->getKeyValue("socket");
    QoreObject* obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!obj) {
        return nullptr;
    }

    // Terminal: a Socket object backing this operation no longer provides socket private data, so the operation
    // can never make progress.  Two teardowns reach this: a clean close derefs the connection object and the
    // socket object is deleted (status OS_DELETED); an abrupt transport drop (a client that dropped the TCP
    // connection without a WebSocket close frame) releases the socket's private data while the object itself stays
    // live and registered.  getReferencedPrivateDataIfExists() reports both as nullptr without raising;
    // getReferencedPrivateData() would instead raise (OBJECT-ALREADY-DELETED for the deleted object, or an
    // incompatible-class error once the private data is gone) and build a full backtrace, re-run on every I/O loop
    // iteration - a 100% CPU spin that stops the process from serving or shutting down.  Ending it here routes the
    // operation through the normal completion-and-eviction path with a SOCKET-CLOSED error its waiter understands.
    //
    // A pollable that is NOT a Socket at all (for example an EventNotifier used as a poll target) also returns
    // nullptr here; that is normal and must NOT be treated as terminal - it has no wait generation to check, so we
    // return nullptr as before.  validInstanceOf(CID_SOCKET) tells a torn-down Socket (its class is still Socket)
    // from a non-Socket pollable without raising; it is only reached on the nullptr path, so it costs nothing for
    // healthy Socket operations.  See design/async-io-deleted-socket.md.
    ExceptionSink local_xsink;
    QoreSocketObject* sock = static_cast<QoreSocketObject*>(
        obj->getReferencedPrivateDataIfExists(CID_SOCKET));
    if (!sock) {
        if (!obj->isValid() || obj->validInstanceOf(CID_SOCKET)) {
            // a deleted object, or a live Socket-class object whose socket private data is gone: terminal
            pinfo.socket_wait_generation_valid = false;
            return makeSocketObjectDeletedException(xsink);
        }
        // a pollable object that is not a Socket (an EventNotifier, a File) whose destructor is running, and whose
        // builtin class has freed its private data, is gone as a deleted object is, and no event comes for it
        // (qore#8116); isCurrent() is true for a live object, so a healthy operation makes no lookup for this
        if (!obj->isCurrent()) {
            AbstractPollableIoObjectBase* pd = static_cast<AbstractPollableIoObjectBase*>(
                obj->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
            if (!pd) {
                pinfo.socket_wait_generation_valid = false;
                return makeSocketObjectDeletedException(xsink);
            }
            releasePollable(pd, &local_xsink, &pinfo.sandbox_ctx);
            if (local_xsink) {
                local_xsink.clear();
            }
        }
        // not a Socket (e.g. an EventNotifier pollable): nothing to check here
        return nullptr;
    }

    if (!pinfo.socket_wait_generation_valid) {
        releasePollable(sock, &local_xsink, &pinfo.sandbox_ctx);
        if (local_xsink) {
            local_xsink.clear();
        }
        return nullptr;
    }

    bool changed = false;
    {
        AutoLocker al(sock->priv->m);
        qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
        changed = sp->fd_generation != pinfo.socket_wait_fd_generation
            || sp->sock != pinfo.socket_wait_fd;
    }

    releasePollable(sock, &local_xsink, &pinfo.sandbox_ctx);
    if (local_xsink) {
        local_xsink.clear();
    }

    if (!changed) {
        return nullptr;
    }

    pinfo.socket_wait_generation_valid = false;
    ReferenceHolder<QoreHashNode> ex(new QoreHashNode(hashdeclExceptionInfo, xsink), xsink);
    if (!*xsink) {
        ex->setKeyValue("err", new QoreStringNode("SOCKET-CLOSED"), xsink);
        ex->setKeyValue("desc",
            new QoreStringNode("the underlying socket was closed or replaced while Socket async I/O was waiting "
                "for I/O readiness"), xsink);
        ex->setKeyValue("type", new QoreStringNode("User"), xsink);
    }
    return *xsink ? nullptr : ex.release();
}

bool AsyncIoControllerPriv::hasSocketWaitGenerationChanged(PollInfo& pinfo, QoreHashNode* poll_info) {
    if (!pinfo.socket_wait_generation_valid || !poll_info) {
        return false;
    }

    QoreValue v = poll_info->getKeyValue("socket");
    QoreObject* obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!obj) {
        return false;
    }

    // A socket object that no longer provides socket private data (deleted on a clean close, or its private data
    // released by an abrupt transport drop) counts as changed, so the caller re-registers and the operation is
    // then ended through makeSocketWaitGenerationException(); checked with getReferencedPrivateDataIfExists(),
    // which reports both without raising (getReferencedPrivateData() would raise and build a backtrace).  See
    // design/async-io-deleted-socket.md.
    ExceptionSink local_xsink;
    QoreSocketObject* sock = static_cast<QoreSocketObject*>(
        obj->getReferencedPrivateDataIfExists(CID_SOCKET));
    if (!sock) {
        return true;
    }

    bool changed = false;
    {
        AutoLocker al(sock->priv->m);
        qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
        changed = sp->fd_generation != pinfo.socket_wait_fd_generation
            || sp->sock != pinfo.socket_wait_fd;
    }

    releasePollable(sock, &local_xsink, &pinfo.sandbox_ctx);
    if (local_xsink) {
        local_xsink.clear();
    }
    return changed;
}

bool AsyncIoControllerPriv::refreshSocketWaitGeneration(PollInfo& pinfo, QoreHashNode* poll_info) {
    bool was_valid = pinfo.socket_wait_generation_valid;
    int old_fd = pinfo.socket_wait_fd;
    uint32_t old_generation = pinfo.socket_wait_fd_generation;
    pinfo.socket_wait_generation_valid = false;
    pinfo.socket_wait_fd = -1;
    pinfo.socket_wait_fd_generation = 0;
    if (!poll_info) {
        return false;
    }

    QoreValue v = poll_info->getKeyValue("socket");
    QoreObject* obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!obj) {
        return false;
    }

    // Do not query a socket object that no longer provides socket private data (deleted on a clean close, or its
    // private data released by an abrupt transport drop while the object stays registered):
    // getReferencedPrivateData() raises and builds a full backtrace every call, and before this operation is ended
    // by makeSocketWaitGenerationException() in Phase 2 that ran on every I/O loop iteration.
    // getReferencedPrivateDataIfExists() reports both cases as nullptr without raising.  Leaving the wait
    // generation invalid (as reset above) is correct: the operation is about to be torn down.  See
    // design/async-io-deleted-socket.md.
    ExceptionSink local_xsink;
    QoreSocketObject* sock = static_cast<QoreSocketObject*>(
        obj->getReferencedPrivateDataIfExists(CID_SOCKET));
    if (!sock) {
        return was_valid;
    }

    bool changed = false;
    {
        AutoLocker al(sock->priv->m);
        qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
        changed = was_valid && (sp->fd_generation != old_generation || sp->sock != old_fd);
        if (sp->sock != QORE_INVALID_SOCKET) {
            pinfo.socket_wait_fd = sp->sock;
            pinfo.socket_wait_fd_generation = sp->fd_generation;
            pinfo.socket_wait_generation_valid = true;
#ifdef DEBUG
            // Simulate an fd swap inside the controller wait window.
            if (sp->debug_force_fd_swap_next_wait) {
                sp->debug_force_fd_swap_next_wait = false;
                ++sp->fd_generation;
            }
#endif
        }
    }

    releasePollable(sock, &local_xsink, &pinfo.sandbox_ctx);
    if (local_xsink) {
        local_xsink.clear();
    }
    return changed;
}

#ifdef DEBUG
const pthread_mutexattr_t* AsyncIoControllerPriv::ErrorCheckLock::getAttr() {
    // initialized once, on first use; the initialization of a local static is thread-safe
    static const pthread_mutexattr_t* attr = [] () {
        static pthread_mutexattr_t a;
#ifndef NDEBUG
        int rc =
#endif
        pthread_mutexattr_init(&a);
        assert(!rc);
#ifndef NDEBUG
        rc =
#endif
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK);
        assert(!rc);
        return &a;
    }();
    return attr;
}
#endif

void AsyncIoControllerPriv::cleanupAbandonedCommand(Command& cmd, ExceptionSink* xsink) {
    // Release refs and signal waiters for a command drained from cmdq that
    // will not be processed (because the I/O thread received Quit or is
    // exiting in shutdown).
    switch (cmd.cmd) {
        case IoCommand::SubmitOp: {
            // the submission is not admitted: its key is free for the next one (qore#7624)
            releaseSubmitKey(cmd);
            // Dispatch a canceled onComplete / result-queue push BEFORE
            // freeing refs so synchronous callers waiting on the op (e.g.
            // FtpDataPollOperation::waitForCompletion, any submit-then-
            // waitForCompletion pattern) aren't silently stranded.
            // Without this, the submit_spop_obj is deref'd here but its
            // onComplete handler is never invoked, and the caller blocks
            // on its sync condition until its configured timeout (which
            // can be unbounded for -1 timeout callers, causing permanent
            // hangs).  Matches what doCancelIntern() does for in-flight
            // ops that are already in the cache.
            QoreHashNode* result = nullptr;
            if (cmd.submit_spop_obj || cmd.submit_queue) {
                ExceptionSink hash_xsink;
                ReferenceHolder<QoreHashNode> r(
                    new QoreHashNode(hashdeclSocketPollResultInfo, &hash_xsink),
                    xsink);
                if (hash_xsink) {
                    xsink->assimilate(hash_xsink);
                } else {
                    // assign through the temporary sink as well; see buildResultHash() for why the caller's
                    // (long-lived) sink must not be used for typed-hash key assignment
                    int rc = 0;
                    // the objects that the operation was submitted with, as submitted: a deleted one is kept
                    // (qore#7779)
                    if (cmd.submit_sock_obj) {
                        rc |= qore_hash_private::setKeyValueAsStored(**r, "sock",
                            cmd.submit_sock_obj->refSelf(), &hash_xsink);
                    }
                    if (cmd.submit_spop_obj) {
                        rc |= qore_hash_private::setKeyValueAsStored(**r, "spop",
                            cmd.submit_spop_obj->refSelf(), &hash_xsink);
                    }
                    rc |= r->setKeyValue("canceled", true, &hash_xsink);
                    if (cmd.submit_other) {
                        rc |= r->setKeyValue("other",
                            cmd.submit_other->refSelf(), &hash_xsink);
                    }
                    if (rc) {
                        // marked and escaped, as the owner that the submitter chose (qore#7139)
                        QoreString mark, err_text, desc_text, owner_text;
                        qore_log_exception_text(hash_xsink, mark, err_text, desc_text);
                        qore_append_escaped_report_text(owner_text, cmd.owner.c_str());
                        log(QORE_LOG_LEVEL_ERROR, "%sAsyncIoController: failed to populate the canceled result "
                            "hash for an abandoned command (owner: '%s'): %s: %s", mark.c_str(),
                            owner_text.c_str(), err_text.c_str(), desc_text.c_str());
                        hash_xsink.clear();
                    }
                    result = r.release();
                }
            }
            // the operation never made a step: its only state event is the last one, without a state, and it
            // precedes the result
            if (cmd.submit_state_queue) {
                pushStateEvent(cmd.submit_state_queue, cmd.submit_state_queue_obj, cmd.submit_sock_obj,
                    cmd.submit_spop_obj, nullptr, true, cmd.submit_other, cmd.owner);
            }
            if (result) {
                // deliverResult takes ownership of the result and of the spop_obj reference made here; it only
                // pushes to the queue and never takes the command's reference to it, which is released with the
                // command's other references below
                QoreObject* spop_obj = cmd.submit_spop_obj;
                if (spop_obj) {
                    spop_obj->ref();
                }
                deliverResult(cmd.submit_queue, cmd.submit_queue_obj, spop_obj,
                    cmd.submit_has_qore_on_complete, result, xsink, std::string(),
                    std::move(cmd.submit_sandbox_ctx), nullptr, cmd.submit_app_id);
            }
            if (cmd.submit_socket_async_io) {
                clear_socket_async_io_owner(cmd.submit_sock, xsink);
                cmd.submit_socket_async_io = false;
            }
            if (cmd.submit_route_thread_idx >= 0 && !cmd.submit_route_sock_hash.empty()) {
                clearProvisionalSocketRoute(cmd.submit_route_sock_hash, cmd.submit_sock_obj,
                    cmd.submit_route_thread_idx);
                cmd.submit_route_thread_idx = -1;
                cmd.submit_route_sock_hash.clear();
            }
            if (cmd.submit_qop_registered) {
                // the registration of the abandoned submission by its object (qore#6531)
                AsyncIoControllerPriv::unregisterQoreOp(cmd.submit_spop_obj, cmd.submit_qop_gen);
                cmd.submit_qop_registered = false;
            }
            {
                // an abandoned submission can hold the last references to its poll operation; see
                // PollInfo::cleanup()
                AsyncIoDeferredRelease refs;
                refs.sock_obj = cmd.submit_sock_obj;
                refs.sock = cmd.submit_sock;
                refs.spop_obj = cmd.submit_spop_obj;
                refs.poll_info = cmd.submit_poll_info;
                refs.other = cmd.submit_other;
                refs.queue = cmd.submit_queue;
                refs.queue_obj = cmd.submit_queue_obj;
                refs.state_queue = cmd.submit_state_queue;
                refs.state_queue_obj = cmd.submit_state_queue_obj;
                refs.spop_base = cmd.submit_spop_base;
                refs.setContext(cmd.submit_sandbox_ctx);
                cmd.submit_sock_obj = nullptr;
                cmd.submit_sock = nullptr;
                cmd.submit_spop_obj = nullptr;
                cmd.submit_spop_base = nullptr;
                cmd.submit_poll_info = nullptr;
                cmd.submit_other = nullptr;
                cmd.submit_queue = nullptr;
                cmd.submit_queue_obj = nullptr;
                cmd.submit_state_queue = nullptr;
                cmd.submit_state_queue_obj = nullptr;
                releaseOffIoThread(refs, xsink);
            }
            break;
        }
        case IoCommand::ContinuePollResult: {
            // the operation is gone or goes with this thread: these can be the last references to objects of the step
            releaseStepResult(cmd.continue_poll_result, cmd.continue_poll_ex, cmd.continue_poll_ctx, xsink,
                cmd.module_cleanup_delegate);
            // its values can have destructors (see AsyncIoHeldException; qore#9181); with the submitter's context kept
            // with it and the command's module cleanup delegation
            releaseHeldException(cmd.continue_poll_op_ex, AsyncIoSandboxContext(), xsink, cmd.module_cleanup_delegate);
            break;
        }
        case IoCommand::Cancel: {
            // Signal cancel waiter if present so waitCancel() returns.
            // Uses the refcounted CancelCond helper, which needs m.
            AutoLocker al(m);
            signalCancelLocked(cmd.key);
            // Release the cmd's ref on the count holder.  No fetch_add
            // here because this is the abandoned path — the caller's
            // rv will be "not found" (count stays 0), which is
            // semantically correct (the op was already cancelled or
            // never existed).
            if (cmd.cancel_count) {
                cmd.cancel_count->deref();
                cmd.cancel_count = nullptr;
            }
            // a cancelByKey() fan-out over several I/O threads waits on a shared completion
            completeAbandonedLocked(cmd);
            break;
        }
        case IoCommand::CancelAndCloseSocket:
        case IoCommand::CloseSocket: {
            // the socket is closed before its waiter is signaled, as when the command is processed
            if (cmd.close_sock) {
                cmd.close_sock->closeIo(xsink);
                releasePollable(cmd.close_sock, xsink, &cmd.close_ctx);
                cmd.close_sock = nullptr;
            }
            AutoLocker al(m);
            completeAbandonedLocked(cmd);
            break;
        }
        case IoCommand::CancelDeletedOp: {
            // the reference can be the last one, whose release runs the operation's cleanup
            AsyncIoDeferredRelease refs;
            refs.spop_base = cmd.cancel_spop_base;
            cmd.cancel_spop_base = nullptr;
            releaseOffIoThread(refs, xsink);
            AutoLocker al(m);
            completeAbandonedLocked(cmd);
            break;
        }
        case IoCommand::CancelDeletedObj: {
            // the reference can be the last one of the object (qore#6531)
            AsyncIoDeferredRelease refs;
            refs.spop_obj = cmd.deleted_spop_obj;
            cmd.deleted_spop_obj = nullptr;
            releaseOffIoThread(refs, xsink);
            AutoLocker al(m);
            completeAbandonedLocked(cmd);
            break;
        }
        case IoCommand::CancelByProgram:
        case IoCommand::CancelSocket:
        case IoCommand::CancelOwner:
        case IoCommand::GetInfo: {
            // Multi-thread commands: completion->completeOne() decrements
            // pending_threads and signals the waiter if this was the last,
            // or skips the signal if the completion is uniquely held (caller
            // already released).  completeOne() needs m.
            AutoLocker al(m);
            completeAbandonedLocked(cmd);
            break;
        }
        default: {
            // WakeSocket, AddTimer, CancelTimer, Quit — no ref-holding fields
            AutoLocker al(m);
            completeAbandonedLocked(cmd);
            break;
        }
    }
}

void AsyncIoControllerPriv::completeAbandonedLocked(Command& cmd) {
    if (cmd.completion) {
        cmd.completion->completeOne();
        cmd.completion->deref();
        cmd.completion = nullptr;
    }
}

// --- QoreCallDispatcher implementation ---

static int get_default_callback_worker_cap() {
    int hw = std::thread::hardware_concurrency();
    if (hw <= 0) {
        hw = 4;
    }
    int workers = hw >= QoreCallDispatchLane::DEFAULT_WORKER_CAP / 4
        ? QoreCallDispatchLane::DEFAULT_WORKER_CAP
        : hw * 4;
    return std::max(1, workers);
}

QoreCallDispatchLane::QoreCallDispatchLane(QoreCallDispatcher& front, int max_workers,
        AsyncIoControllerPriv* controller, const std::unordered_map<QoreProgram*, int>* marked_programs)
    : front(front), max_workers(max_workers > 0 ? max_workers : get_default_callback_worker_cap()),
    ctrl(controller) {
    // no item can be queued yet: the marks are set without the lock
    if (marked_programs) {
        for (const auto& i : *marked_programs) {
            shutting_down_programs.insert(i.first);
        }
    }
}

QoreCallDispatcher::QoreCallDispatcher(int max_workers, AsyncIoControllerPriv* controller,
        const std::unordered_map<QoreProgram*, int>* marked_programs)
    : ctrl(controller), host(*this, max_workers, controller, marked_programs),
    governed(*this, max_workers, controller, marked_programs) {
}

QoreCallDispatcher::~QoreCallDispatcher() {
#ifdef DEBUG
    // a dispatcher is never deleted while a mark or a clear of a Program uses it (qore#7226)
    assert(!dbg_users.load(std::memory_order_acquire));
#endif
}

#ifdef DEBUG
//! test hook: called by releaseWorkItem() before it releases an item (qore#7226)
static thread_local std::function<void()> dbg_release_hook;

#endif

AsyncIoSandboxContext capture_async_io_sandbox_context(const char* owner) {
    std::shared_ptr<QoreSandboxContext> ctx = std::make_shared<QoreSandboxContext>();
    // only the governed lane needs it
    if (owner && ctx->manager) {
        ctx->async_owner = owner;
    }
    // the exceptions of the operation's C++ steps on the async I/O thread are raised for a sandboxed submitter
    // (qore#7232)
    // (also an operation that such a step submits on the I/O thread, which inherits the step's origin)
    ctx->origin_sandboxed = qore_code_origin_sandboxed(&ctx->origin_pgm_id);
    // also only the isolation of a trusted build that submits the operation (qore#6536), and the restrictions of the
    // capturing code alone, which the step runs with (qore#6844)
    // and the restrictions that a Program that the capturing code would create takes, which the steps count for the
    // Programs that they create, as a thread that the capturing code starts does: with those that the capturing
    // thread carries, also for code without restrictions of its own (qore#8023)
    ctx->caller_program_creation.record(ctx->caller_restrictions, ctx->lent_to_restrictions);
    // and the debugger-only record of the lent Program call that the capturing code runs in, which code that may read
    // external information has without restrictions of its own, and whether that code acts for a borrower that does
    // not hold the DEBUGGER domain, also without a record (qore#8782)
    if (ctx->manager || ctx->policy_manager || ctx->module_cleanup_delegate || ctx->isolation
            || ctx->caller_restrictions || ctx->lent_to_restrictions || ctx->origin_sandboxed
            || ctx->caller_program_creation.carries() || (ctx->lent && ctx->lent_debugger_only)
            || ctx->lent_lacks_debugger) {
        // an access that is refused to a step or a callback counts for this thread (qore#10461)
        if (ctx->manager || ctx->policy_manager || ctx->caller_restrictions) {
            ctx->access_refusals = qore_get_async_access_refusals();
        }
        return ctx;
    }
    // the origin of the capturing code's call chain, when it is clean (qore#8257): kept in a context that carries
    // nothing else, so that the operation's steps run as they do without one (only once a host attestation exists;
    // a context that is not kept leaves the work's origin unknown, which fails closed)
    if (ctx->chain_origin.isClean() && !ctx->lent) {
        std::shared_ptr<QoreSandboxContext> origin_ctx = std::make_shared<QoreSandboxContext>(false, false,
            QoreSandboxContext::ModuleCleanupFlagsOnly::Flags);
        origin_ctx->chain_origin = ctx->chain_origin;
        return origin_ctx;
    }
    return AsyncIoSandboxContext();
}

AsyncIoReceiverView capture_async_io_receiver_view() {
    // no restricted view or restriction from external information can exist before a Program has had a restriction or
    // a sandbox exists (a tenant, a cancel scope and a restricted caller all need one of them): an unrestricted
    // submitter then pays for no lookup (runtime_no_external_info() tests its own flag first)
    if (!qore_sandbox_seen() && !qore_program_restrictions_seen.load(std::memory_order_relaxed)
            && !runtime_no_external_info()) {
        return AsyncIoReceiverView();
    }
    QoreReceiverLocationView view;
    view.capture();
    // code that sees every location and is not restricted from external information gets the exceptions as they are:
    // no view is kept for it (see async_io_exception_hash())
    if (!view.restricted && !view.no_external_info) {
        return AsyncIoReceiverView();
    }
    return std::make_shared<const QoreReceiverLocationView>(std::move(view));
}

QoreHashNode* async_io_exception_hash(const QoreException& e, const AsyncIoReceiverView& rv) {
    // converted for the submitter, not for the async I/O thread or the callback worker that converts it, whose view
    // and restrictions are not the submitter's (qore#9181, qore#9255); the text of each exception of the chain is
    // scrubbed according to its own origin (QoreException::host_origin): the exceptions that the C++ code of the
    // library raises on the async I/O thread are not the host's (see QoreAsyncIoLibraryTextScope)
    return rv ? e.makeExceptionObjectForReceiver(*rv) : e.makeExceptionObjectFor(false);
}

AsyncIoHeldException::AsyncIoHeldException(const QoreException& e, QoreProgram* op_pgm, AsyncIoSandboxContext op_ctx,
        AsyncIoReceiverView rv) : ex(new QoreException(e)), pgm(op_pgm), ctx(std::move(op_ctx)),
        receiver_view(std::move(rv)), fork_generation(qore_fork_get_generation()) {
    if (pgm) {
        pgm->depRef();
    }
}

AsyncIoHeldException::~AsyncIoHeldException() {
    if (!ex && !pgm) {
        return;
    }
    // a forked child leaves the references of the parent's work unreleased, as it leaves the other references of the
    // work items and commands that it abandons
    if (fork_generation != qore_fork_get_generation()) {
        return;
    }
    // every holder releases the copy where the operation's other references are released (see release()): a copy
    // released here could run the destructors of its values outside the Program, after the thread's local data was
    // cleared, or on the async I/O thread
    assert(false);
    // fails safe in a release build: the values are left unreleased
}

void AsyncIoHeldException::release(ExceptionSink* xsink) {
    if (ex) {
        QoreException* e = ex;
        ex = nullptr;
        // the values of the exception are shared with the hashes made of it; the last reference to a value can be
        // this one, whose release runs its destructor here
        e->del(xsink);
    }
    if (pgm) {
        QoreProgram* p = pgm;
        pgm = nullptr;
        p->depDeref();
    }
}

bool AsyncIoHeldException::convertedFor(const AsyncIoReceiverView& rv) const {
    // the view of an exception that could not be copied is not known: only a receiver that sees every location can
    // have its hash (fails closed)
    if (!ex) {
        return !rv;
    }
    return rv == receiver_view || (rv && receiver_view && *rv == *receiver_view);
}

QoreHashNode* AsyncIoHeldException::makeExceptionObjectFor(const AsyncIoReceiverView& rv) const {
    return ex ? async_io_exception_hash(*ex, rv) : makeExceptionObject();
}

void AsyncIoHeldException::abandon() {
    // the shared exception that could not be copied holds nothing and is not written (see async_io_hold_exception())
    if (!ex && !pgm) {
        return;
    }
    // the values and the dependency reference to the Program are left unreleased (a leak of the memory that could
    // not be allocated anyway)
    ex = nullptr;
    pgm = nullptr;
}

QoreHashNode* AsyncIoHeldException::makeExceptionObject() const {
    if (ex) {
        // a worker that could not enter the Program of the operation's object (its thread entry handler raised an
        // exception, ex) runs outside of it, with none of its restrictions, while the call of onComplete() enters it
        // again and can succeed: the exception is then converted for a receiver that sees nothing (fails closed)
        if (pgm && ::getProgram() != pgm) {
            return ex->makeExceptionObjectForReceiver(QoreReceiverLocationView::unknownReceiver());
        }
        return ex->makeExceptionObject();
    }
    // the exception could not be copied: onComplete() gets an allocation error, not the exception as the submitter
    // sees it (fails closed)
    ExceptionSink failure;
    qore_raise_allocation_failure(&failure, "the exception of a poll operation for onComplete()");
    QoreException* e = qore_exception_sink_ops(failure).getException();
    QoreHashNode* h = e ? e->makeExceptionObject() : nullptr;
    failure.clear();
    return h;
}

namespace {
//! The exception that could not be copied, made when the library is loaded so that it needs no memory when an
//! exception cannot be copied (see async_io_hold_exception()); never released, as it holds nothing, and never
//! destroyed, as an exception that cannot be copied at exit still needs it (qore#8450)
QoreNeverDestroyed<const AsyncIoExceptionRef> async_io_uncopied_exception_storage(
    std::make_shared<AsyncIoHeldException>());
const AsyncIoExceptionRef& async_io_uncopied_exception = async_io_uncopied_exception_storage.value;
}

AsyncIoExceptionRef async_io_hold_exception(const QoreException& e, QoreProgram* pgm,
        const AsyncIoSandboxContext& ctx, const AsyncIoReceiverView& rv) noexcept {
    try {
        return std::make_shared<AsyncIoHeldException>(e, pgm, ctx, rv);
    } catch (const std::bad_alloc&) {
        // a failed copy leaves nothing allocated (see QoreException's copy constructor), and no dependency reference
        // was taken; the copy of the shared pointer allocates no memory
        return async_io_uncopied_exception;
    }
}

void async_io_release_exception(AsyncIoExceptionRef& op_ex, ExceptionSink* xsink) {
    if (op_ex) {
        AsyncIoExceptionRef e = std::move(op_ex);
        e->release(xsink);
    }
}

//! Returns false while no receiver of an exception can see it otherwise than any other receiver: no Program has had a
//! restriction and no sandbox exists (as in capture_async_io_receiver_view())
static bool async_io_receivers_can_differ() {
    return qore_sandbox_seen() || qore_program_restrictions_seen.load(std::memory_order_relaxed)
        || qore_no_external_info_used.load(std::memory_order_relaxed);
}

//! Converts the exception of a step of an operation for the receivers of its submitter, and keeps it for the
//! onComplete() of its object if \a hold
/** Nothing is kept while the receivers cannot differ (async_io_receivers_can_differ()): onComplete() then gets the
    exception of the result, which is the same

    @param op_ex set to the exception kept for onComplete() if \a hold (see AsyncIoHeldException); left unchanged if
    the conversion fails

    @throw std::bad_alloc if memory cannot be allocated for the conversion; the copy kept for onComplete() is then
    abandoned (its values are left unreleased) on whatever thread converts it: on an async I/O thread it could not be
    released, and memory to hand it to another thread is lacking; on a callback worker, the step's result is lost with
    the exception anyway, so the leak of the values under memory exhaustion is accepted there too
*/
static QoreHashNode* async_io_step_exception(const QoreException& e, const AsyncIoReceiverView& rv, bool hold,
        QoreProgram* pgm, const AsyncIoSandboxContext& ctx, AsyncIoExceptionRef& op_ex) {
    AsyncIoExceptionRef held = hold && async_io_receivers_can_differ()
        ? async_io_hold_exception(e, pgm, ctx, rv) : AsyncIoExceptionRef();
    QoreHashNode* h;
    try {
        h = async_io_exception_hash(e, rv);
    } catch (const std::bad_alloc&) {
        if (held) {
            held->abandon();
        }
        throw;
    }
    op_ex = std::move(held);
    return h;
}

//! Returns the exception of a step made on a callback worker as the submitter of the operation receives it
/** The same operation can be submitted again while its step runs (AsyncIoControllerPriv::submit()): the step's result
    is then the new submission's, whose submitter can be other code than the one that the worker converted the
    exception for (qore#9181)

    @param h the exception as the worker converted it (referenced; ownership transferred)
    @param op_ex the exception that the worker kept, or empty if it was made while no receivers could differ
    @param rv the view of the operation's submitter now

    @throw std::bad_alloc if memory cannot be allocated; \a h is then not released, and the exception that the worker
    kept is abandoned, as in async_io_step_exception()
*/
static QoreHashNode* async_io_step_exception_for(QoreHashNode* h, const AsyncIoExceptionRef& op_ex,
        const AsyncIoReceiverView& rv, ExceptionSink* xsink) {
    if (op_ex ? op_ex->convertedFor(rv) : !rv) {
        return h;
    }
    QoreHashNode* rv_h;
    if (op_ex) {
        try {
            rv_h = op_ex->makeExceptionObjectFor(rv);
        } catch (const std::bad_alloc&) {
            op_ex->abandon();
            throw;
        }
        if (!rv_h) {
            op_ex->abandon();
        }
    } else {
        // the first restricted code of the process submitted the operation after the step failed: the exception is
        // not known anymore, and its text can name what this submitter does not see (fails closed)
        ExceptionSink failure;
        failure.raiseException("ASYNC-IO-ERROR", "a step of the operation that was made for an earlier submission of "
            "it failed");
        QoreException* e = qore_exception_sink_ops(failure).getException();
        rv_h = e ? async_io_exception_hash(*e, rv) : nullptr;
        failure.clear();
    }
    if (!rv_h) {
        throw std::bad_alloc();
    }
    h->deref(xsink);
    return rv_h;
}

QoreHashNode* async_io_result_for_op(QoreHashNode* result, const AsyncIoExceptionRef& op_ex, ExceptionSink* xsink) {
    if (!result || !op_ex) {
        return result;
    }
    // the result can be shared with the result queue, whose receiver is the submitter: onComplete() gets a copy with
    // the exception as the code running here, the code of the operation's object, sees it (qore#9181); the errors of
    // the copy are its own, not those already in the caller's sink (a failed push to the result queue)
    ExceptionSink copy_xsink;
    ReferenceHolder<QoreHashNode> orig(result, &copy_xsink);
    ReferenceHolder<QoreHashNode> h(nullptr, &copy_xsink);
    try {
        h = orig->copy();
        // no hash (the allocation error of an exception that could not be copied could not be made either) is a
        // failure of the copy, not a result without an exception
        if (QoreHashNode* ex_hash = op_ex->makeExceptionObject()) {
            h->setKeyValue("ex", ex_hash, &copy_xsink);
        } else {
            qore_raise_allocation_failure(&copy_xsink, "the result of a poll operation for onComplete()");
        }
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(&copy_xsink, "the result of a poll operation for onComplete()");
    }
    if (copy_xsink) {
        h = nullptr;
        orig = nullptr;
        xsink->assimilate(copy_xsink);
        return nullptr;
    }
    return h.release();
}

//! A context that carries only the module cleanup flags of work that the cleanup handed over, for the timer callback of
//! the host (see QoreSandboxContext::ModuleCleanupFlagsOnly, qore#7010), and its shared pointer, which has a no-op
//! deleter
/** Constructed in place when the library is loaded and never destroyed: the holder has no destructor that destroys
    them, so a copy of the pointer that a work item or a thread still holds at the end of the process (also after the
    static objects of the library have been destroyed) refers to a live context.  The I/O thread allocates nothing to
    dispatch the callback, and has no fallback to the context of the code that added the timer
*/
class AioImmortalFlagsContext {
public:
    DLLLOCAL AioImmortalFlagsContext(bool canceled) {
        const QoreSandboxContext* c = new (ctx_storage) QoreSandboxContext(true, canceled,
            QoreSandboxContext::ModuleCleanupFlagsOnly::Flags);
        ptr = new (ptr_storage) AsyncIoSandboxContext(c, [](const QoreSandboxContext*) {});
    }

    //! returns the shared pointer of the context
    DLLLOCAL const AsyncIoSandboxContext& get() const {
        return *ptr;
    }

private:
    alignas(QoreSandboxContext) unsigned char ctx_storage[sizeof(QoreSandboxContext)];
    alignas(AsyncIoSandboxContext) unsigned char ptr_storage[sizeof(AsyncIoSandboxContext)];
    const AsyncIoSandboxContext* ptr;
};
static_assert(std::is_trivially_destructible<AioImmortalFlagsContext>::value,
    "the flags-only contexts must not be destroyed");
static AioImmortalFlagsContext aio_cleanup_flags_live(false);
static AioImmortalFlagsContext aio_cleanup_flags_canceled(true);

//! Releases the arguments of a work item, in its release context if it has one (see AsyncWorkItem::release_ctx)
/** The arguments of the timer callback of the host hold the data of a timer of other code, whose destructors are that
    code's: they are released in its sandbox, with its restrictions and work generation (qore#7010).  The common case
    (no release context) only tests the pointer.  The helpers are held in place, so that nothing allocates between
    taking the arguments and releasing them
*/
static void aio_release_item_args(QoreListNode*& args, const AsyncIoSandboxContext& release_ctx,
        ExceptionSink* xsink) {
    if (!args) {
        return;
    }
    QoreListNode* a = args;
    args = nullptr;
    if (!release_ctx) {
        a->deref(xsink);
        return;
    }
    std::optional<QoreSandboxContextHelper> release_guard;
    if (release_ctx->manager || release_ctx->policy_manager || release_ctx->isolation) {
        release_guard.emplace(*release_ctx);
    }
    QoreSubmitterRestrictionsHelper release_restrictions(release_ctx->caller_restrictions,
        release_ctx->lent_to_restrictions);
    QoreWorkGenerationHelper release_gen(release_ctx->work_gen);
    a->deref(xsink);
}

void QoreCallDispatcher::dispatchAbortAsync(QoreObject* spop_obj, const std::string& owner,
        AsyncIoSandboxContext sandbox_ctx, AsyncIoNativeTask* after_abort, bool after_abort_on_complete,
        qore_program_id_t app_pgm_id) {
    AsyncWorkItem item{spop_obj, nullptr, nullptr, nullptr, DT_ABORT, nullptr, std::string()};
    item.app_pgm_id = app_pgm_id;
    // run after abort() by the worker, or discarded with the item (see enqueue(), releaseWorkItem() and
    // workerLoop())
    item.native_task = after_abort;
    item.after_abort_on_complete = after_abort && after_abort_on_complete;
    item.owner = owner;
    item.sandbox_ctx = std::move(sandbox_ctx);
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchOnCompleteAsync(QoreObject* spop_obj, QoreHashNode* result,
        const std::string& owner, AsyncIoSandboxContext sandbox_ctx, qore_program_id_t app_pgm_id,
        AsyncIoExceptionRef op_ex) {
#ifdef DEBUG
    dbg_on_complete_dispatched.fetch_add(1, std::memory_order_acq_rel);
#endif
    AsyncWorkItem item{spop_obj, result, nullptr, nullptr, DT_ON_COMPLETE, nullptr, std::string()};
    item.app_pgm_id = app_pgm_id;
    item.owner = owner;
    item.sandbox_ctx = std::move(sandbox_ctx);
    item.op_ex = std::move(op_ex);
    enqueue(std::move(item));
#ifdef DEBUG
    // counted once queued: a flush made after dbgWaitOnCompleteQueued() covers the item
    dbgCount(dbg_on_complete_queued, 1);
#endif
}

void QoreCallDispatcher::dispatchAsync(ResolvedCallReferenceNode* callback, QoreListNode* args,
        const std::string& owner, AsyncIoSandboxContext sandbox_ctx, AsyncIoRuntimeOptions runtime_po,
        qore_program_id_t app_pgm_id, AsyncIoSandboxContext release_ctx, int64_t timer_id,
        QoreAsyncQueueSlotPtr queue_slot) {
    AsyncWorkItem item{nullptr, nullptr, callback, args, DT_CALLBACK, nullptr, std::string()};
    item.queue_slot = std::move(queue_slot);
    item.app_pgm_id = app_pgm_id;
    item.timer_id = timer_id;
    try {
        item.owner = owner;
        item.sandbox_ctx = std::move(sandbox_ctx);
        item.runtime_po = std::move(runtime_po);
        item.release_ctx = std::move(release_ctx);
#ifdef DEBUG
        // Fire only off the I/O thread (!on_async_io_thread, i.e. dbgReleaseHeldTimerCallbacks()): Pass 2 of
        // ioThread() on an I/O thread has no catch around dispatchAsync() and would abort the process (qore#8925)
        if (item.timer_id > 0 && !on_async_io_thread
            && dbg_fail_next_timer_dispatch.exchange(false, std::memory_order_acq_rel)) {
            throw std::bad_alloc();
        }
#endif
        enqueue(std::move(item));
    } catch (...) {
        if (item.timer_id > 0 && ctrl) {
            ctrl->claimDispatchedTimer(item.timer_id);
        }
        throw;
    }
}

void QoreCallDispatcher::dispatchContinuePollAsync(QoreObject* spop_obj,
        AsyncIoControllerPriv* controller, const std::string& key, uint64_t op_id, int thread_idx,
        const std::string& owner, AsyncIoSandboxContext sandbox_ctx, bool read_state, qore_program_id_t app_pgm_id,
        bool data_ready_streams, AsyncIoReceiverView receiver_view) {
    AsyncWorkItem item{spop_obj, nullptr, nullptr, nullptr, DT_CONTINUE_POLL, controller, key};
    item.app_pgm_id = app_pgm_id;
    item.op_id = op_id;
    item.thread_idx = thread_idx;
    item.owner = owner;
    item.sandbox_ctx = std::move(sandbox_ctx);
    item.receiver_view = std::move(receiver_view);
    item.read_state = read_state;
    item.data_ready_streams = data_ready_streams;
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchStreamDataAsync(QoreObject* spop_obj, const std::string& stream_key,
        const std::string& owner, AsyncIoSandboxContext sandbox_ctx, qore_program_id_t app_pgm_id) {
    AsyncWorkItem item{spop_obj, nullptr, nullptr, nullptr, DT_STREAM_DATA_NOTIFY, nullptr,
        std::string(), stream_key};
    item.app_pgm_id = app_pgm_id;
    item.owner = owner;
    item.sandbox_ctx = std::move(sandbox_ctx);
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchStreamSendResultAsync(QoreObject* spop_obj, const std::string& stream_key,
        bool sent, const std::string& owner, AsyncIoSandboxContext sandbox_ctx, qore_program_id_t app_pgm_id) {
    AsyncWorkItem item{spop_obj, nullptr, nullptr, nullptr, DT_STREAM_SEND_RESULT_NOTIFY, nullptr,
        std::string(), stream_key};
    item.app_pgm_id = app_pgm_id;
    item.owner = owner;
    item.sent = sent;
    item.sandbox_ctx = std::move(sandbox_ctx);
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchPollCompleteAsync(QoreObject* spop_obj, const std::string& owner,
        AsyncIoSandboxContext sandbox_ctx, qore_program_id_t app_pgm_id) {
    AsyncWorkItem item{spop_obj, nullptr, nullptr, nullptr, DT_POLL_COMPLETE_NOTIFY, nullptr,
        std::string()};
    item.app_pgm_id = app_pgm_id;
    item.owner = owner;
    item.sandbox_ctx = std::move(sandbox_ctx);
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchReleaseAsync(AsyncIoDeferredRelease* release) {
#ifdef DEBUG
    release->dbgSetPending();
#endif
    AsyncWorkItem item{nullptr, nullptr, nullptr, nullptr, DT_RELEASE, nullptr, std::string()};
    item.release = release;
    enqueue(std::move(item));
}

void QoreCallDispatcher::dispatchNativeTaskAsync(AsyncIoNativeTask* task, AsyncIoSandboxContext sandbox_ctx) {
    AsyncWorkItem item{nullptr, nullptr, nullptr, nullptr, DT_NATIVE_TASK, nullptr, std::string()};
    item.native_task = task;
    item.sandbox_ctx = std::move(sandbox_ctx);
    enqueue(std::move(item));
}

void QoreCallDispatchLane::sendDiscardedStepResult(AsyncIoControllerPriv* ctrl, const std::string& key, uint64_t op_id,
        int thread_idx) noexcept {
    ctrl->enqueueContinuePollResult(key, op_id, thread_idx, nullptr, nullptr, AsyncIoStepEnd::Discarded);
}

void QoreCallDispatchLane::releaseWorkItem(AsyncWorkItem& item, ExceptionSink* xsink,
        AsyncIoControllerPriv* ctrl) {
    if (item.timer_id > 0 && ctrl) {
        ctrl->claimDispatchedTimer(item.timer_id);
        item.timer_id = 0;
    }
    // the release of work that the module cleanup counts is part of that work wherever it runs, as in the worker
    // (QoreCallDispatcher::workerLoop()): its destructors can hand work over to another thread
    // (AsyncIoController::holdModuleCleanupWork(), qore#7239, qore#7339); the item outlives the scope
    QoreModuleCleanupCountedWorkScope counted_scope(item.module_cleanup_work
        || (item.sandbox_ctx && item.sandbox_ctx->module_cleanup_work), &item.owner);
#ifdef DEBUG
    if (dbg_release_hook) {
        dbg_release_hook();
    }
#endif
    // the release (a destructor, a native task's discard()) runs for the code that submitted the work, also on a thread
    // of other code that drains or cancels it, and on a release of a Program's parked items (qore#6844)
    // (a deferred release of the controller's own references carries them with the references)
    QoreSubmitterRestrictionsHelper submitter_restrictions(item.sandbox_ctx
        ? item.sandbox_ctx->caller_restrictions
        : (item.release ? item.release->caller_restrictions : QoreParseOptions()),
        item.sandbox_ctx ? item.sandbox_ctx->lent_to_restrictions
        : (item.release ? item.release->lent_to_restrictions : QoreParseOptions()));
    if (item.native_task) {
        // the task was never run
        item.native_task->discard(xsink);
        delete item.native_task;
        item.native_task = nullptr;
    }
    if (item.release) {
        item.release->release(xsink);
        delete item.release;
        item.release = nullptr;
    }
    if (item.controller) {
        if (item.type == DT_CONTINUE_POLL) {
            // Tell the I/O thread the operation is done so it drops its cache entry;
            // otherwise the op stays registered with no worker left to complete it.
            // Mirrors workerLoop()'s owner/program shutdown branch.
            // noexcept: a caller of cancelByProgram() can be waiting for this result, so a failure to queue it ends the
            // process, as it does on a callback worker, and does not leave that caller waiting forever
            sendDiscardedStepResult(item.controller, item.key, item.op_id, item.thread_idx);
        }
        item.controller->deref(xsink);
        item.controller = nullptr;
    }
    if (item.spop_obj) {
        item.spop_obj->deref(xsink);
        item.spop_obj = nullptr;
    }
    if (item.result) {
        item.result->deref(xsink);
        item.result = nullptr;
    }
    // released where the item's other references are (qore#9181)
    async_io_release_exception(item.op_ex, xsink);
    if (item.callback) {
        item.callback->deref(xsink);
        item.callback = nullptr;
    }
    // in the context of the code that added the timer for the host's timer callback (qore#7010)
    aio_release_item_args(item.args, item.release_ctx, xsink);
    if (item.pgm) {
        // must match enqueue()'s depRef() - deref() would decrement the strong
        // refcount but not the dc counter, stranding the program past shutdown
        item.pgm->depDeref();
        item.pgm = nullptr;
    }
}

//! the application that the code of a callback of an operation runs for, while the callback runs (qore#7010)
thread_local constinit qore_program_id_t aio_callback_app_id = 0;
thread_local constinit bool aio_callback_app_set = false;

AioCallbackAppScope::AioCallbackAppScope(qore_program_id_t app_id) : old_id(aio_callback_app_id),
        old_set(aio_callback_app_set) {
    aio_callback_app_id = app_id;
    aio_callback_app_set = true;
}

AioCallbackAppScope::~AioCallbackAppScope() {
    aio_callback_app_id = old_id;
    aio_callback_app_set = old_set;
}

static const char* getDispatchTypeName(QoreCallDispatcher::DispatchType type);

namespace {
//! The controllers whose callback worker could not be started while no worker ran, with work queued for it (qore#7834)
/** Their I/O threads start a worker when one may start again: a thread has ended and been joined, or the default
    thread stack size has changed (qore_async_io_worker_start_possible()).  The lock is a leaf: no other lock is taken
    with it held, so the reaper can take it, and qore_async_io_worker_start_possible() signals the controllers outside
    it, with each one pinned so that it is not destroyed meanwhile (unregistration waits for the pins)
*/
struct AioWorkerStartRegistry {
    QoreThreadLock lck;
    QoreCondition cond;
    std::set<AsyncIoControllerPriv*> ctrls;
    //! the number of controllers registered, read without the lock
    std::atomic<int> count{0};
    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkThreadLock fork_handler{lck, QFLR_LEAF, "async_io_worker_start", QFLM_ACQUIRE, false, {&cond}};
};

// never destroyed: threads can end in the exit of the process
QoreNeverDestroyed<AioWorkerStartRegistry> aio_worker_start_registry_storage;

AioWorkerStartRegistry& aio_worker_start_registry() {
    return aio_worker_start_registry_storage.value;
}

//! registers a controller that wants a callback worker; a failure to allocate leaves the next item queued to start one
void aio_register_worker_start_wanted(AsyncIoControllerPriv* ctrl) noexcept {
    AioWorkerStartRegistry& r = aio_worker_start_registry();
    try {
        AutoLocker al(r.lck);
        if (r.ctrls.insert(ctrl).second) {
            r.count.fetch_add(1, std::memory_order_release);
        }
    } catch (...) {
    }
}

//! unregisters a controller, and waits until no call uses it; called without the controller's lock
void aio_unregister_worker_start_wanted(AsyncIoControllerPriv* ctrl) noexcept {
    AioWorkerStartRegistry& r = aio_worker_start_registry();
    if (!r.count.load(std::memory_order_acquire) && !ctrl->worker_start_retry_pins.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(r.lck);
    if (r.ctrls.erase(ctrl)) {
        r.count.fetch_sub(1, std::memory_order_release);
    }
    while (ctrl->worker_start_retry_pins.load(std::memory_order_acquire)) {
        r.cond.wait(r.lck);
    }
}
}

void qore_async_io_worker_start_possible() noexcept {
    AioWorkerStartRegistry& r = aio_worker_start_registry();
    if (!r.count.load(std::memory_order_acquire)) {
        return;
    }
    // the controllers are signalled in batches of a fixed size, so that no memory is allocated
    constexpr size_t batch = 16;
    AsyncIoControllerPriv* pinned[batch];
    size_t skip = 0;
    while (true) {
        size_t n = 0;
        bool more = false;
        {
            AutoLocker al(r.lck);
            size_t i = 0;
            for (AsyncIoControllerPriv* c : r.ctrls) {
                if (i++ < skip) {
                    continue;
                }
                if (n == batch) {
                    more = true;
                    break;
                }
                c->worker_start_retry_pins.fetch_add(1, std::memory_order_acq_rel);
                pinned[n++] = c;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            pinned[i]->requestWorkerStartRetry();
        }
        {
            AutoLocker al(r.lck);
            for (size_t i = 0; i < n; ++i) {
                pinned[i]->worker_start_retry_pins.fetch_sub(1, std::memory_order_acq_rel);
            }
            r.cond.broadcast();
        }
        if (!more) {
            break;
        }
        skip += n;
    }
}

void AsyncIoControllerPriv::requestWorkerStartRetry() noexcept {
    // the parent's controller stays registered in a child process created with fork(), which has none of its threads
    if (forked()) {
        return;
    }
    try {
        AutoLocker al(m);
        if (shutting_down) {
            return;
        }
        for (auto& tp : io_threads) {
            if (!readsCommands(*tp) || !tp->running.load(std::memory_order_acquire)) {
                continue;
            }
            Command c;
            c.cmd = IoCommand::RetryWorkerStart;
            tp->cmdq.push(std::move(c));
            // notify() does not block; notifying under m keeps the context alive until it returns
            notifyIoThreadLocked(*tp);
            return;
        }
    } catch (...) {
        // the command could not be queued: the next item queued starts a worker
    }
}

#ifdef DEBUG
//! the number of callback worker starts that fail from now on (dbg_async_io_fail_callback_worker_starts(); qore#7834)
static std::atomic<int> qore_dbg_fail_callback_worker_starts{0};
//! true if only the starts made when work is queued fail, not those of the retries (qore#7834)
static std::atomic<bool> qore_dbg_fail_callback_worker_starts_enqueue_only{false};
//! the number of callback worker starts that succeed before the failures begin (qore#7834)
static std::atomic<int> qore_dbg_callback_worker_starts_before_failures{0};

void QoreCallDispatcher::dbgFailCallbackWorkerStarts(int count, bool enqueue_only, int after) {
    qore_dbg_fail_callback_worker_starts_enqueue_only.store(enqueue_only);
    qore_dbg_callback_worker_starts_before_failures.store(after < 0 ? 0 : after);
    qore_dbg_fail_callback_worker_starts.store(count < 0 ? 0 : count);
}

//! returns true, and counts it, if the next callback worker start is to fail
static bool qore_dbg_take_callback_worker_start_failure(bool retry) {
    if (retry && qore_dbg_fail_callback_worker_starts_enqueue_only.load()) {
        return false;
    }
    if (!qore_dbg_fail_callback_worker_starts.load()) {
        return false;
    }
    int before = qore_dbg_callback_worker_starts_before_failures.load();
    while (before > 0) {
        if (qore_dbg_callback_worker_starts_before_failures.compare_exchange_weak(before, before - 1)) {
            return false;
        }
    }
    int n = qore_dbg_fail_callback_worker_starts.load();
    while (n > 0) {
        if (qore_dbg_fail_callback_worker_starts.compare_exchange_weak(n, n - 1)) {
            return true;
        }
    }
    return false;
}
#endif

//! returns the Program whose end releases the queued item: the Program that it holds (an operation's, a release's, a
//! task's), or else the Program of the code of a callback (a timer's) or of a timer's user data that it releases, which
//! the item does not hold, as nothing enters the Program for it (the callback enters it itself), but which the end of
//! the Program releases while the Program exists, with the objects that it holds, whose destructors must run in it;
//! otherwise the controller's stop() released it after the Program was deleted (qore#7842)
static QoreProgram* aio_item_teardown_program(const QoreCallDispatcher::AsyncWorkItem& item) {
    if (item.pgm) {
        return item.pgm;
    }
    if (item.type == QoreCallDispatcher::DT_CALLBACK && item.callback) {
        return item.callback->getProgram();
    }
    // a timer's user data (a callback or an object), released after the timer
    if (item.type == QoreCallDispatcher::DT_RELEASE && item.release) {
        return item.release->getUdataProgram();
    }
    return nullptr;
}

static bool aio_queued_item_of_program(const QoreCallDispatcher::AsyncWorkItem& item, const QoreProgram* pgm) {
    return pgm && aio_item_teardown_program(item) == pgm;
}

bool QoreCallDispatchLane::startWorkerLocked(std::string& error, bool retry) {
    ++active_workers;
    ExceptionSink xsink;
    // a callback worker runs the work of every submitter, each item under the sandbox it captured when it was
    // submitted (AsyncIoSandboxContext), so it does not inherit the starting code's sandbox
    int tid;
#ifdef DEBUG
    if (qore_dbg_take_callback_worker_start_failure(retry)) {
        xsink.raiseException("THREAD-CREATION-FAILURE", "the start of a callback worker fails "
            "(dbg_async_io_fail_callback_worker_starts())");
        tid = -1;
    } else
#endif
    tid = q_start_thread(&xsink, workerEntry, this, QTF_EXTERNAL_LIFECYCLE | QTF_NO_SANDBOX_INHERIT);
    if (tid != -1) {
        return true;
    }
    --active_workers;
    if (xsink) {
        QoreString mark, err_text, desc_text;
        qore_log_exception_text(xsink, mark, err_text, desc_text);
        error = std::string(mark.c_str()) + err_text.c_str() + ": " + desc_text.c_str();
        xsink.clear();
    }
    return false;
}

bool QoreCallDispatchLane::countServiceWorkersLocked() {
    if (!thread_list.forkChildWithoutMain() || !ctrl || !ctrl->hasServiceThreads()) {
        return false;
    }
    const int queued = static_cast<int>(async_queue.size());
    const int count = waiting_workers > queued ? waiting_workers - queued : 0;
    if (count == service_workers) {
        return false;
    }
    const int delta = count - service_workers;
    service_workers = count;
    return thread_list.addServiceThreads(delta);
}

bool QoreCallDispatchLane::retryWorkerStart() {
    AutoLocker al(m);
    // a worker is started for the queued items that no worker takes; none is wanted any more if the queue is
    // empty or a worker runs (the next item queued, or a worker that became free, took the work)
    if (stopping || async_queue.empty() || active_workers) {
        return false;
    }
    std::string error;
    return !startWorkerLocked(error, true);
}

bool QoreCallDispatchLane::workerWanted() {
    AutoLocker al(m);
    return !stopping && !async_queue.empty() && !active_workers;
}

void QoreCallDispatcher::retryWorkerStart() {
    // still wanted: the registration stays for the next thread that ends; no new report, as the first one is logged
    bool wanted = host.retryWorkerStart();
    if (governed.retryWorkerStart() || wanted || !ctrl) {
        return;
    }
    aio_unregister_worker_start_wanted(ctrl);
    // an item that was queued after its lane was tried and before the controller was unregistered, whose worker could
    // not be started, registered the controller in vain.  It is registered again before the lanes are tried, so that a
    // thread that ends in the meantime is not missed; a registration that is not needed any more only makes the I/O
    // thread look again
    if (host.workerWanted() || governed.workerWanted()) {
        aio_register_worker_start_wanted(ctrl);
        host.retryWorkerStart();
        governed.retryWorkerStart();
    }
}

void QoreCallDispatchLane::enqueue(AsyncWorkItem&& item) {
    // Hold a dependency reference to the object's program to keep the
    // program struct alive (not freed) while the callback is pending.
    // Without this, the program can be destroyed (QoreProgramHelper dtor
    // skips QTF_EXTERNAL_LIFECYCLE threads) while our worker still holds
    // referenced QoreObjects, causing SIGSEGV on arm64 when evalMethod
    // accesses freed program data.
    //
    // IMPORTANT: use depRef (not ref) — a strong ref would prevent the
    // main cleanup thread from running clearNamespaceData / del on the
    // program while the worker is still processing.  When the worker's
    // deref is the last strong ref, the worker triggers full program
    // destruction on a worker thread, racing with the main thread's
    // module cleanup path.  A dep ref keeps the struct alive without
    // blocking the data-cleanup path.
    // an item re-queued by the discard path below already holds its program dependency reference
    if (!item.pgm) {
        if (item.spop_obj) {
            item.pgm = item.spop_obj->getProgram();
        } else if (item.release) {
            item.pgm = item.release->getProgram();
        } else if (item.native_task) {
            item.pgm = item.native_task->getProgram();
        }
        if (item.pgm) {
            item.pgm->depRef();
        }
    }

    // the completion of work of the module cleanup that the cleanup does not count (an operation that ended on its
    // own, a timer that fired, a task) is work that the cleanup waits for; the steps of such an operation are not,
    // as the cleanup cancels the operation (qore#7027)
    if (async_io_module_cleanup_uncounted(item.sandbox_ctx) && (item.type == DT_ABORT || item.type == DT_ON_COMPLETE
            || item.type == DT_CALLBACK || item.type == DT_NATIVE_TASK)) {
        item.module_cleanup_work = true;
    }

#ifdef DEBUG
    // the test hook holds the item with its program dependency reference
    if (dbgHoldModuleCleanupWorkItem(item)) {
        return;
    }
#endif

    // The discard decision is made under the lock, but the item's references are
    // only released after the lock is dropped: a deref can run a Qore destructor
    // that re-enters the dispatcher (e.g. an HttpClientConnectionManager
    // destructor calling flushCallbacksByOwner()), which would deadlock on the
    // non-recursive dispatcher lock.
    bool discard = false;
    // set when an owner-barrier discard happens on the async I/O thread
    bool release_off_io_thread = false;
    // set when work that the module cleanup handed over is released here because no worker can run it (qore#6928)
    bool release_cleanup_delegate = false;
    // the exception of a callback worker that could not be started, which is logged after the lock is dropped (the
    // logger can run Qore code), and whether the item is discarded for it, as no worker can run it (qore#7834)
    std::string worker_start_error;
    bool worker_start_failed = false;
    bool worker_start_wanted = false;
    // the work item's type and owner, for the log
    const char* worker_start_type = getDispatchTypeName(item.type);
    std::string worker_start_owner = item.owner.empty() ? std::string("-") : item.owner;
    {
        AutoLocker al(m);

        // a release item of a Program whose teardown is in progress is parked: releasing it can run the cleanup of a
        // C++ poll operation, which must not run in the calling thread (an I/O thread, a thread in a method of an HTTP
        // connection, a scan of the garbage collector), nor on a worker that can run after the Program's threads were
        // waited for; the thread that cancels the Program's work releases it in the Program (with its parse options,
        // counted in its threads), before its threads are waited for (clearProgramShuttingDown())
        // the Program whose end releases the item, which it may not hold (qore#7842)
        QoreProgram* teardown_pgm = shutting_down_programs.empty() ? nullptr : aio_item_teardown_program(item);
        if (!stopping && item.type == DT_RELEASE && teardown_pgm && shutting_down_programs.count(teardown_pgm)) {
            parked_program_releases[teardown_pgm].push_back(std::move(item));
            item.timer_id = 0;
            return;
        }

        // Reject enqueues for programs whose teardown is already in progress.
        // markProgramShuttingDown() drained the queue under this same lock; without
        // this check, an I/O thread could complete a poll AFTER cancelByProgram
        // returned but BEFORE waitForTerminationAndClear sets ptid, enqueue an item
        // for the dying pgm, and a worker would pop it and run the cleanup-deref
        // concurrently with main thread's clearLocalVars (the workerLoop+0x3c6
        // SIGSEGV signature with stale spop_obj pointer in JVM-heap range).  The
        // discard cleanup runs on the calling thread (typically the I/O thread),
        // which is fine because the strong ref was taken at submit time and the
        // destructor chain runs while the program is still in its
        // post-cancelByProgram / pre-data-clearance window.
        bool pgm_shutting_down_now = teardown_pgm && shutting_down_programs.count(teardown_pgm) > 0;

        // Reject enqueues for owners whose teardown is already in progress.  A
        // worker would discard such an item anyway (see the owner_shutting_down
        // branch in workerLoop()), but only after popping it — and a caller blocked
        // in waitForOwnerIdle() may be the very reason no worker can pop anything.
        // Discarding here keeps that wait independent of worker availability, and
        // additionally closes the window where an item popped after
        // clearOwnerShuttingDown() no longer sees the mark and so runs the user
        // callback past the barrier.
        bool owner_shutting_down_now = !item.owner.empty()
            && ownerShuttingDownLocked(item);

        if (stopping || pgm_shutting_down_now || owner_shutting_down_now) {
            // Cannot dispatch — the references are released below, outside the lock.
            // Deliberately NOT counted in active_per_owner: nothing will ever pop
            // this item, so a counted item would hang waitForOwnerIdle() forever.
            discard = true;
            // Releasing the references can run Qore destructors, which must not run on the I/O thread
            // (a destructor waiting on the controller would stall it); while workers can still take work, an
            // owner-barrier discard hands them to a worker as an untracked release item instead.
            release_off_io_thread = on_async_io_thread && !stopping && !pgm_shutting_down_now;
        } else {
            // Increment per-owner tracking at enqueue time (only for items that are
            // actually queued).  Counting at enqueue — rather than at pop time in the
            // worker — makes waitForOwnerIdle() a true barrier: it must wait not only
            // for items currently being processed but also for items still sitting on
            // async_queue.  Without this, a callback enqueued before
            // markOwnerShuttingDown() but popped after clearOwnerShuttingDown() runs
            // past the barrier — defeating the whole point of flushCallbacksByOwner().
            countOwnerItemLocked(item);

            // Spawn a new worker when all existing workers are committed to pending work
            // (items already in the queue + items being actively processed >= worker count).
            // This ensures one worker per pending item during a burst, rather than one worker
            // for all items.  Idle workers are still woken by work_avail.signal() below.
            int committed = (int)async_queue.size() + active_processing;
            if (committed >= active_workers && active_workers < max_workers) {
                // the failure is handled here: it is logged below, not left in a sink to be printed as an unhandled
                // exception in the thread that queues the work (an I/O thread, as a rule)
                worker_start_failed = !startWorkerLocked(worker_start_error);
            }

            if (!active_workers && ((item.sandbox_ctx && item.sandbox_ctx->module_cleanup_work)
                    || item.module_cleanup_work || (item.release && item.release->module_cleanup_delegate))) {
                // work that the module cleanup handed over and waits for (qore#6928): if no worker runs and none can
                // be started, it would wait for stop(), which comes after the cleanup; its references are released
                // now, as stop() releases them
                uncountOwnerItemLocked(item);
                discard = true;
                // the references are released with the delegation of the cleanup, as a worker would release them
                release_cleanup_delegate = true;
            } else {
                // with no worker running, a worker is started for the item when one may start again: by the next item
                // queued, or by the controller's I/O thread when a thread has ended or the default thread stack size
                // has changed (qore_async_io_worker_start_possible(); qore#7834); with a worker running, the worker
                // takes it when it is free
                if (worker_start_failed && !active_workers) {
                    worker_start_wanted = true;
                }
                // Enqueue even if no workers exist — stop() will drain and clean up.
                // Cannot execute synchronously here: caller may be the I/O thread,
                // and Qore code could call submit() causing deadlock.
#ifdef DEBUG
                if (item.type != DT_CONTINUE_POLL) {
                    dbg_callbacks_enqueued.fetch_add(1, std::memory_order_release);
                }
#endif
                async_queue.push_back(std::move(item));
                item.timer_id = 0;
                // fewer workers wait without an item, which never ends the process
                (void)countServiceWorkersLocked();
                work_avail.signal();
            }
        }
    }

    if (worker_start_wanted && ctrl) {
        // the controller's I/O thread starts a worker when one may start again
        aio_register_worker_start_wanted(ctrl);
    }
    if (worker_start_failed) {
        // logged with the async I/O logger, or else reported on the standard error output, as an exception of a
        // callback is (qore#6275): a callback that waits is never silent
        const char* what = worker_start_error.empty() ? "unknown error" : worker_start_error.c_str();
        const char* state = worker_start_wanted
            ? "no callback worker runs, and none could be started"
            : "a callback worker could not be started";
        const char* effect = worker_start_wanted
            ? "waits until one can start"
            : "is queued for the workers running";
        if (!ctrl || !ctrl->log(worker_start_wanted ? QORE_LOG_LEVEL_ERROR : QORE_LOG_LEVEL_WARN,
                "AsyncIoController: %s; the callback (type=%s owner=%s) %s: %s", state, worker_start_type,
                worker_start_owner.c_str(), effect, what)) {
            qore_stderr_printf("AsyncIoController: %s; the callback (type=%s owner=%s) %s: %s\n", state,
                worker_start_type, worker_start_owner.c_str(), effect, what);
        }
    }

    if (discard) {
        ExceptionSink xsink;
        if (release_off_io_thread) {
            if (item.timer_id > 0 && ctrl) {
                ctrl->claimDispatchedTimer(item.timer_id);
                item.timer_id = 0;
            }
            // a task that is not run is discarded here: its discard() may be called on the I/O thread, and the
            // result that the task of a DT_ABORT item delivers then (see AsyncIoControllerPriv::AbortThenDeliverTask)
            // must not wait for a worker, as this discard must not
            if (item.native_task) {
                item.native_task->discard(&xsink);
                delete item.native_task;
                item.native_task = nullptr;
            }
            if (item.controller) {
                if (item.type == DT_CONTINUE_POLL) {
                    // see releaseWorkItem()
                    sendDiscardedStepResult(item.controller, item.key, item.op_id, item.thread_idx);
                }
                item.controller->deref(&xsink);
                item.controller = nullptr;
            }
            item.type = DT_RELEASE;
            item.owner.clear();
            enqueue(std::move(item));
            return;
        }
#ifdef DEBUG
        const bool dbg_held = item.dbg_held_module_cleanup_work;
#endif
        {
            // work that the module cleanup handed over enters the Programs of the modules as the worker would; the
            // releases of the other discards run where they ran before
            QoreModuleCleanupDelegateHelper cleanup_delegate(release_cleanup_delegate);
            releaseWorkItem(item, &xsink, ctrl);
        }
#ifdef DEBUG
        if (dbg_held) {
            fprintf(stderr, "held module cleanup work: an item was discarded and ended\n");
            fflush(stderr);
        }
#endif
    }
}

void QoreCallDispatchLane::setStopping() {
    AutoLocker al(m);
    stopping = true;
    work_avail.broadcast();
}

void QoreCallDispatchLane::finishStop(LeftWork& left) {
    AutoLocker al(m);
    // Wait for all workers to exit before returning, since the caller may
    // delete the dispatcher immediately after stop() returns
    while (active_workers > 0) {
        workers_done.wait(m);
    }

    // no item can be queued after this point: enqueue() discards items once stopping is set
    left.items.swap(async_queue);
    // and the release items parked for Programs being destroyed, which would otherwise be lost: they are released
    // in their Programs below, as the clear of a Program's mark releases them (qore#7311)
    left.parked.swap(parked_program_releases);
    for (auto& [pgm, items] : left.parked) {
        for (auto& item : items) {
            uncountOwnerItemLocked(item);
        }
    }
    for (auto& item : left.items) {
        // Match the enqueue-time increment of active_per_owner so any
        // concurrent waitForOwnerIdle() doesn't hang on drained queue items.
        uncountOwnerItemLocked(item);
    }
}

void QoreCallDispatchLane::releaseLeftWork(LeftWork& left, ExceptionSink* xsink) {
    // Clean up any remaining async work items
    for (auto& item : left.items) {
        if (item.timer_id > 0 && ctrl) {
            ctrl->claimDispatchedTimer(item.timer_id);
            item.timer_id = 0;
        }
        // the release of work that the module cleanup counts is part of that work, as in releaseWorkItem()
        // (qore#7339)
        QoreModuleCleanupCountedWorkScope counted_scope(item.module_cleanup_work
            || (item.sandbox_ctx && item.sandbox_ctx->module_cleanup_work), &item.owner);
        // and it runs for the code that submitted it, as in releaseWorkItem() (qore#6844)
        QoreSubmitterRestrictionsHelper submitter_restrictions(item.sandbox_ctx
            ? item.sandbox_ctx->caller_restrictions
            : (item.release ? item.release->caller_restrictions : QoreParseOptions()),
            item.sandbox_ctx ? item.sandbox_ctx->lent_to_restrictions
            : (item.release ? item.release->lent_to_restrictions : QoreParseOptions()));
#ifdef DEBUG
        if (dbg_release_hook) {
            dbg_release_hook();
        }
#endif
        if (item.native_task) {
            item.native_task->discard(xsink);
            delete item.native_task;
            item.native_task = nullptr;
        }
        if (item.release) {
            item.release->release(xsink);
            delete item.release;
            item.release = nullptr;
        }
        if (item.spop_obj) {
            item.spop_obj->deref(xsink);
        }
        if (item.result) {
            item.result->deref(xsink);
        }
        // as in releaseWorkItem() (qore#9181)
        async_io_release_exception(item.op_ex, xsink);
        if (item.callback) {
            item.callback->deref(xsink);
        }
        // in the context of the code that added the timer for the host's timer callback (qore#7010)
        aio_release_item_args(item.args, item.release_ctx, xsink);
        if (item.controller) {
            item.controller->deref(xsink);
        }
        if (item.pgm) {
            // Must match enqueue()'s depRef() — using deref() here decrements
            // the strong refcount but not the dc counter, stranding the
            // program past shutdown.
            item.pgm->depDeref();
        }
    }

    // the parked release items are released in their Programs (qore#7311): a stop() made while a Program is canceled
    // (a destructor that a delivery of AsyncIoControllerPriv::cancelByProgram() runs can stop the controller) would
    // release them outside of it
    for (auto& [pgm, items] : left.parked) {
        releaseParkedItems(pgm, items, xsink);
    }
}

void QoreCallDispatcher::stop(ExceptionSink* xsink) {
    // neither lane takes work any more before the workers of either are waited for
    host.setStopping();
    governed.setStopping();
    // the remaining items are released after the locks are dropped, as in enqueue(): releasing an item can run a
    // Qore destructor or discard a native task, which can re-enter the dispatcher (flushCallbacksByOwner()) or take
    // the lock of the operation that dispatched the task while that operation is waiting for this lock; and after the
    // queues of both lanes were taken, as such a destructor can wait for the callbacks of both (flushCallbacks())
    QoreCallDispatchLane::LeftWork host_left, governed_left;
    host.finishStop(host_left);
    governed.finishStop(governed_left);
    host.releaseLeftWork(host_left, xsink);
    governed.releaseLeftWork(governed_left, xsink);
}

void QoreCallDispatchLane::beginCallbackIdleWait() {
    AutoLocker al(m);
    ++callback_idle_waiters;
    // the callback's waits outside the flushes of other threads, which are all in this lane
    for (auto& i : outside_wait_stack) {
        ++i->flushing;
    }
    // the callbacks that wait here no longer wait for this one
    idle_cond.broadcast();
}

void QoreCallDispatchLane::endCallbackIdleWait() noexcept {
    AutoLocker al(m);
    --callback_idle_waiters;
    for (auto& i : outside_wait_stack) {
        --i->flushing;
    }
}

bool QoreCallDispatchLane::idleLocked(int tid, bool own) const {
    // A callback (non-continuePoll) still being processed by a worker?
    // active_continue_poll is a subset of active_processing; subtract it
    // so a blocked continuePoll() (OAuth2 refresh / happy-eyeballs) does
    // not wedge this barrier — see active_continue_poll in the header.
    // A callback does not wait for the callbacks that wait here (itself included), which are a subset of the rest;
    // nor does this thread wait for the callbacks that wait outside its flushes, which are counted once
    if ((active_processing - active_continue_poll - (own ? callback_idle_waiters : 0)
            - outsideWaitsLocked(tid, own)) > 0) {
        return false;
    }
    // Any queued non-continuePoll (callback) item still pending?  Queued
    // continuePoll dispatches are intentionally ignored here.
    for (const auto& qi : async_queue) {
        if (qi.type != DT_CONTINUE_POLL) {
            return false;
        }
    }
    return true;
}

bool QoreCallDispatchLane::ownersIdleLocked(int tid, const std::unordered_set<std::string>& owners) const {
    for (const std::string& owner : owners) {
        auto it = active_per_owner.find(owner);
        if (it != active_per_owner.end()
                && (it->second.callbacks - outsideOwnerWaitsLocked(tid, owner, false)) > 0) {
            return false;
        }
    }
    return true;
}

#ifdef DEBUG
bool QoreCallDispatchLane::dbgIdleWaitTimed(int64 deadline_us, int64 timeout_ms, ExceptionSink* xsink) {
    int64 remaining_us = deadline_us - q_get_monotonic_us();
    if (remaining_us <= 0) {
        xsink->raiseException("ASYNC-IO-RELEASE-TIMEOUT", "timed out after " QLLD " ms waiting for async I/O "
            "callbacks to finish", timeout_ms);
        return false;
    }
    dbgCountIdleWaiter(1);
    ON_BLOCK_EXIT([this]() { dbgCountIdleWaiter(-1); });
    int rc = idle_cond.waitWithInterrupt(m, (remaining_us + 999) / 1000, xsink);
    if (rc == QORE_COND_RESULT_INTERRUPTED) {
        return false;
    }
    if (rc == QORE_COND_RESULT_TIMEOUT) {
        xsink->raiseException("ASYNC-IO-RELEASE-TIMEOUT", "timed out after " QLLD " ms waiting for async I/O "
            "callbacks to finish", timeout_ms);
        return false;
    }
    return true;
}

bool QoreCallDispatcher::dbgWaitForIdleTimed(int64 deadline_us, int64 timeout_ms, ExceptionSink* xsink) {
    QoreCallDispatchLane* own = counted_callback_lane;
    if (own && !own->isLaneOf(this)) {
        own = nullptr;
    }
    const int tid = q_gettid();
    struct CallbackIdleWaitGuard {
        QoreCallDispatchLane* lane;

        explicit CallbackIdleWaitGuard(QoreCallDispatchLane* lane) : lane(lane) {
            if (lane) {
                lane->beginCallbackIdleWait();
            }
        }

        ~CallbackIdleWaitGuard() {
            if (lane) {
                lane->endCallbackIdleWait();
            }
        }
    } wait_guard(own);

    auto idle = [own, tid](const QoreCallDispatchLane& lane) {
        return lane.idleLocked(tid, own == &lane);
    };
    if (own == &governed) {
        AutoLocker al(governed.m);
        while (!idle(governed)) {
            if (!governed.dbgIdleWaitTimed(deadline_us, timeout_ms, xsink)) {
                return false;
            }
        }
        return true;
    }
    while (true) {
        {
            AutoLocker gl(governed.m);
            while (!idle(governed)) {
                if (!governed.dbgIdleWaitTimed(deadline_us, timeout_ms, xsink)) {
                    return false;
                }
            }
            AutoLocker hl(host.m);
            if (idle(host)) {
                return true;
            }
        }
        AutoLocker hl(host.m);
        while (!idle(host)) {
            if (!host.dbgIdleWaitTimed(deadline_us, timeout_ms, xsink)) {
                return false;
            }
        }
    }
}
#endif

void QoreCallDispatcher::waitForIdle(const std::unordered_set<std::string>* governed_owners) {
    // the callback that the calling thread runs as a worker of this dispatcher, if any, is not waited for: it ends
    // only when this call has returned (qore#6508); nor, by a callback, are the callbacks of the other workers of its
    // lane that wait here, for the same reason: two callbacks that flush at the same time (as the destructors of two
    // servers that run in callbacks) waited for each other forever (qore#7509).  A caller that is not a callback (a
    // program's thread) waits for all of them: a callback that flushes goes on running once its flush has returned
    //
    // A callback of the governed lane waits for its own lane only: the callbacks of the host can wait for it here.  A
    // callback of the host waits for the governed callbacks that wait here, too, as they do not wait for it
    //
    // Nor does the calling thread wait for the callbacks that wait outside its own flushes, for the work of this thread
    // (outside_waits, qore#8182); the flushes of other threads wait for them.  A callback that flushes while it waits
    // outside another thread's flushes counts as a callback that waits here: its entries are marked as flushing, so
    // that a callback caller that it waits for does not subtract it twice
    QoreCallDispatchLane* own = counted_callback_lane;
    if (own && !own->isLaneOf(this)) {
        own = nullptr;
    }
    const int tid = q_gettid();
    // the callback counts as one that waits here until this call returns, on every exit
    struct CallbackIdleWaitGuard {
        QoreCallDispatchLane* lane;

        explicit CallbackIdleWaitGuard(QoreCallDispatchLane* lane) : lane(lane) {
            if (lane) {
                lane->beginCallbackIdleWait();
            }
        }

        ~CallbackIdleWaitGuard() {
            if (lane) {
                lane->endCallbackIdleWait();
            }
        }
    } wait_guard(own);
    auto idle = [this, own, tid, governed_owners](const QoreCallDispatchLane& lane) {
        if (governed_owners && own != &governed && &lane == &governed) {
            return lane.ownersIdleLocked(tid, *governed_owners);
        }
        return lane.idleLocked(tid, own == &lane);
    };
    if (own == &governed) {
        AutoLocker al(governed.m);
        while (!idle(governed)) {
            governed.idleWait();
        }
    } else {
        waitForLanes(idle);
    }
#ifdef DEBUG
    // test hook: a flush in a callback that may return is held while it still counts as a callback that waits here
    // (see dbgHoldCallbackFlush())
    if (own) {
        AutoLocker al(dbg_lock);
        while (dbg_hold_callback_flush) {
            ++dbg_callback_flushes_held;
            dbg_cond.broadcast();
            dbg_cond.wait(dbg_lock);
            --dbg_callback_flushes_held;
        }
    }
#endif
}

void QoreCallDispatchLane::decOwnerActiveLocked(const std::string& owner) {
    auto it = active_per_owner.find(owner);
    if (it == active_per_owner.end()) {
        return;
    }
    if (--it->second.items <= 0) {
        // the callback of a worker that releases its references is still counted (decOwnerCallbackLocked())
        if (it->second.callbacks <= 0) {
            active_per_owner.erase(it);
        }
        owner_idle_cond.broadcast();
        return;
    }
    // a flush of the owner by the thread that a callback of the owner waits for returns when only such callbacks are
    // left (qore#8182): it re-evaluates
    if (!outside_waits.empty()) {
        owner_idle_cond.broadcast();
    }
}

void QoreCallDispatchLane::decOwnerCallbackLocked(const std::string& owner) {
    auto it = active_per_owner.find(owner);
    if (it != active_per_owner.end() && --it->second.callbacks <= 0 && it->second.items <= 0) {
        active_per_owner.erase(it);
    }
}

const std::string* QoreCallDispatchLane::getReleaseOwner(const AsyncWorkItem& item) {
    if (item.type != DT_RELEASE) {
        return nullptr;
    }
    // an item that was turned into a release has the context of its operation (see enqueue())
    const QoreSandboxContext* ctx = item.release ? item.release->sandbox_ctx.get() : item.sandbox_ctx.get();
    return ctx && ctx->manager && !ctx->async_owner.empty() ? &ctx->async_owner : nullptr;
}

void QoreCallDispatchLane::countOwnerItemLocked(AsyncWorkItem& item) {
    if (item.owner.empty()) {
        assert(!item.release_counted);
        const std::string* release_owner = getReleaseOwner(item);
        if (release_owner) {
            try {
                ++active_per_owner[*release_owner].callbacks;
                item.release_counted = true;
            } catch (const std::bad_alloc&) {
                // the references are released without the count
            }
        }
        return;
    }
    OwnerCount& count = active_per_owner[item.owner];
    ++count.items;
    if (item.type != DT_CONTINUE_POLL) {
        ++count.callbacks;
    }
}

void QoreCallDispatchLane::uncountOwnerItemLocked(AsyncWorkItem& item) {
    if (item.release_counted) {
        item.release_counted = false;
        decOwnerCallbackLocked(*getReleaseOwner(item));
    }
    if (item.owner.empty()) {
        return;
    }
    if (item.type != DT_CONTINUE_POLL) {
        decOwnerCallbackLocked(item.owner);
    }
    decOwnerActiveLocked(item.owner);
}

int QoreCallDispatchLane::outsideWaitsLocked(int tid, bool own) const {
    int count = 0;
    for (const auto& w : outside_waits) {
        // a callback that flushes is subtracted already by a callback caller (callback_idle_waiters)
        if (w.flusher_tid == tid && !(own && w.flushing)) {
            ++count;
        }
    }
    return count;
}

int QoreCallDispatchLane::outsideOwnerWaitsLocked(int tid, const std::string& owner, bool items) const {
    int count = 0;
    for (const auto& w : outside_waits) {
        if (w.flusher_tid == tid && (!items || w.item_counted) && w.owner == owner) {
            ++count;
        }
    }
    return count;
}

QoreCallDispatchTypes::OutsideWaitIterator QoreCallDispatchLane::beginOutsideCallback(int flusher_tid,
        const std::string& owner, bool item_counted) {
    AutoLocker al(m);
    // can fail to allocate, which registers nothing
    outside_waits.push_back(OutsideWait{flusher_tid, owner, item_counted, 0});
    OutsideWaitIterator i = std::prev(outside_waits.end());
    // a flush of the thread that waits only for this callback (in waitForIdle() or, for its owner, in
    // waitForOwnerIdle()) returns
    idle_cond.broadcast();
    if (!owner.empty()) {
        owner_idle_cond.broadcast();
    }
    return i;
}

void QoreCallDispatchLane::endOutsideCallback(OutsideWaitIterator i) noexcept {
    AutoLocker al(m);
    assert(!i->flushing);
    bool has_owner = !i->owner.empty();
    outside_waits.erase(i);
    // the flushes that still wait re-evaluate what they wait for
    idle_cond.broadcast();
    if (has_owner) {
        owner_idle_cond.broadcast();
    }
}

#ifdef DEBUG
void QoreCallDispatchLane::dbgCountIdleWaiter(int n) {
    front.dbgCount(front.dbg_idle_waiters, n);
}

void QoreCallDispatchLane::dbgCountOwnerIdleWaiter(int n) {
    front.dbgCount(front.dbg_owner_idle_waiters, n);
}

void QoreCallDispatcher::dbgHoldCallbackFlush(bool hold) {
    AutoLocker al(dbg_lock);
    dbg_hold_callback_flush = hold;
    dbg_cond.broadcast();
}

bool QoreCallDispatcher::dbgWaitCallbackFlushHeld(int timeout_ms) {
    return dbgWaitFor(timeout_ms, [this]() { return dbg_callback_flushes_held > 0; });
}

bool QoreCallDispatcher::dbgWaitAllIdle(int timeout_ms) {
    int64 deadline_us = q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000;
    auto idle = [](const QoreCallDispatchLane& lane) {
        return !lane.active_processing && lane.async_queue.empty();
    };
    // waits with the lane's lock held until the lane is idle; returns false when the time has elapsed
    auto wait = [&idle, deadline_us](QoreCallDispatchLane& lane) {
        // idle_cond is signaled after every item a worker has processed, and when queued items are dropped
        while (!idle(lane)) {
            int64 remaining_ms = (deadline_us - q_get_monotonic_us()) / 1000;
            if (remaining_ms <= 0) {
                return false;
            }
            lane.idle_cond.wait(lane.m, static_cast<int>(remaining_ms));
        }
        return true;
    };
    while (true) {
        {
            AutoLocker gl(governed.m);
            if (!wait(governed)) {
                return false;
            }
            AutoLocker hl(host.m);
            if (idle(host)) {
                return true;
            }
        }
        AutoLocker hl(host.m);
        if (!wait(host)) {
            return false;
        }
    }
}

bool QoreCallDispatcher::dbgWaitOwnerIdleWaiter(int timeout_ms) {
    return dbgWaitFor(timeout_ms, [this]() { return dbg_owner_idle_waiters > 0; });
}

bool QoreCallDispatcher::dbgWaitOnCompleteQueued(int64_t count, int timeout_ms) {
    return dbgWaitFor(timeout_ms, [this, count]() { return dbg_on_complete_queued >= count; });
}

bool QoreCallDispatcher::dbgWaitIdleWaiter(int timeout_ms, int count) {
    return dbgWaitFor(timeout_ms, [this, count]() { return dbg_idle_waiters >= count; });
}
#endif

void QoreCallDispatcher::waitForProgramIdle(QoreProgram* pgm) {
    // the Program is marked in both lanes, so that neither starts another callback of it
    host.waitForProgramIdle(pgm);
    governed.waitForProgramIdle(pgm);
}

void QoreCallDispatchLane::waitForProgramIdle(QoreProgram* pgm) {
    AutoLocker al(m);
    while (true) {
        auto it = active_per_program.find(pgm);
        if (it == active_per_program.end() || it->second == 0) {
            break;
        }
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(1);
#endif
        pgm_idle_cond.wait(m);
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(-1);
#endif
    }
}

#ifdef DEBUG
//! test hook: the allocation of markProgramShuttingDown() that fails with std::bad_alloc (1 = the first), 0 = none
static thread_local int dbg_mark_alloc_fail_at = 0;
//! the number of allocations that the markProgramShuttingDown() call of this thread has made
static thread_local int dbg_mark_allocs = 0;
#endif

//! starts the count of the allocations of a markProgramShuttingDown() call, in a debug build
static inline void dbg_mark_alloc_begin() {
#ifdef DEBUG
    dbg_mark_allocs = 0;
#endif
}

//! counts an allocation of markProgramShuttingDown() and fails it if the test hook asks for it, in a debug build
static inline void dbg_mark_alloc() {
#ifdef DEBUG
    if (dbg_mark_alloc_fail_at && ++dbg_mark_allocs == dbg_mark_alloc_fail_at) {
        throw std::bad_alloc();
    }
#endif
}

#ifdef DEBUG
void QoreCallDispatcher::dbgSetMarkAllocFailAt(int n) {
    dbg_mark_alloc_fail_at = n;
}

void QoreCallDispatcher::dbgSetReleaseHook(std::function<void()> hook) {
    dbg_release_hook = std::move(hook);
}

//! counts a use of the dispatcher that must end before it is deleted
struct QoreCallDispatcherDbgUse {
    std::atomic<int>& users;
    DLLLOCAL QoreCallDispatcherDbgUse(std::atomic<int>& users) : users(users) {
        users.fetch_add(1, std::memory_order_acq_rel);
    }
    DLLLOCAL ~QoreCallDispatcherDbgUse() {
        users.fetch_sub(1, std::memory_order_acq_rel);
    }
};
#endif

namespace {
//! Holds the exceptions of work released one item at a time, and gives them to the caller at the end of the scope
/** They are held in a sink managed outside of Qore: an exception counted as active on the thread would change what the
    next destructor or abort() does (a transaction helper would roll back, for one) (qore#6703)
*/
class AsyncIoHeldExceptions {
public:
    explicit AsyncIoHeldExceptions(ExceptionSink* caller) : caller(caller) {
        held.markExternallyManaged();
        held.assimilate(*caller);
    }

    ~AsyncIoHeldExceptions() {
        caller->assimilate(held);
    }

    //! Takes the exceptions of an item, leaving its sink empty
    void add(ExceptionSink& item_xsink) {
        held.assimilate(item_xsink);
    }

    AsyncIoHeldExceptions(const AsyncIoHeldExceptions&) = delete;
    AsyncIoHeldExceptions& operator=(const AsyncIoHeldExceptions&) = delete;

private:
    ExceptionSink held;
    ExceptionSink* caller;
};
}

void QoreCallDispatchLane::countProgramItemsLocked(const QoreProgram* pgm, ProgramMark& mark) const {
    for (const auto& qi : async_queue) {
        if (aio_queued_item_of_program(qi, pgm)) {
            if (!stopping && qi.type == DT_RELEASE) {
                ++mark.release_count;
            } else {
                ++mark.other_count;
            }
        }
    }
}

void QoreCallDispatchLane::reserveProgramMarkLocked(QoreProgram* pgm, ProgramMark& mark) {
    if (mark.release_count) {
        dbg_mark_alloc();
        std::vector<AsyncWorkItem>& parked = parked_program_releases[pgm];
        parked.reserve(parked.size() + mark.release_count);
    }
    dbg_mark_alloc();
    mark.added = shutting_down_programs.insert(pgm).second;
}

void QoreCallDispatchLane::undoProgramMarkLocked(QoreProgram* pgm, const ProgramMark& mark) noexcept {
    if (mark.added) {
        shutting_down_programs.erase(pgm);
    }
    auto i = parked_program_releases.find(pgm);
    if (i != parked_program_releases.end() && i->second.empty()) {
        parked_program_releases.erase(i);
    }
}

void QoreCallDispatchLane::drainProgramLocked(QoreProgram* pgm, const ProgramMark& mark,
        std::vector<AsyncWorkItem>& drained) {
    std::vector<AsyncWorkItem>* parked = nullptr;
    if (mark.release_count) {
        parked = &parked_program_releases.find(pgm)->second;
    }
    // Drop already-queued items belonging to this program in the same critical
    // section as the mark, so workers cannot pop a pgm-owned item between the
    // mark and the drain.  See the header comment on markProgramShuttingDown()
    // for the full rationale (workerLoop+0x3c6 SIGSEGV on stale spop_obj).
    auto it = async_queue.begin();
    while (it != async_queue.end()) {
        if (!aio_queued_item_of_program(*it, pgm)) {
            ++it;
            continue;
        }
        // active_per_owner is incremented at enqueue time; the matching
        // decrement must happen here for drained items, or waitForOwnerIdle()
        // would hang on items that will never be popped.
        // active_per_program is NOT decremented: it is incremented only
        // when a worker pops an item, not at enqueue.
        uncountOwnerItemLocked(*it);
        // a release item is parked as one enqueued after the mark is (see enqueue()): it is released in the
        // Program, with its parse options and counted in its threads, by clearProgramShuttingDown(), not here
        // in the calling thread outside the Program (qore#7226); the memory was reserved
        if (parked && it->type == DT_RELEASE) {
            parked->push_back(std::move(*it));  // parked under pgm: the item's teardown Program
        } else {
            drained.push_back(std::move(*it));
        }
        it = async_queue.erase(it);
    }
    // the calling thread runs code, so this never ends the process
    (void)countServiceWorkersLocked();
    // Unconditional: waitForIdle()'s predicate excludes continuePoll, so
    // draining the last queued callbacks here must wake it even while a
    // continuePoll is still in flight (active_processing > 0).
    idle_cond.broadcast();
}

void QoreCallDispatcher::markProgramShuttingDown(QoreProgram* pgm, ExceptionSink* xsink) {
#ifdef DEBUG
    QoreCallDispatcherDbgUse dbg_use(dbg_users);
#endif
    // before the items are taken from the queue
    AsyncIoHeldExceptions held_exceptions(xsink);
    ExceptionSink item_xsink;
    // Items are moved out of the queue under the lock and released after it is
    // dropped; see releaseWorkItem() for why the derefs cannot run under the lock.
    std::vector<AsyncWorkItem> drained;
    {
        // both lanes are marked and drained in one critical section, so that a failure to allocate can take back both
        // marks and leave every item in its queue
        AutoLocker gl(governed.m);
        AutoLocker hl(host.m);

        // the memory for the items taken is reserved before any state is changed: a failure to allocate leaves the
        // queue, the owner counts and the mark as they were, instead of items taken out of the queue and never
        // released, whose waiters would wait forever (qore#7226)
        QoreCallDispatchLane::ProgramMark host_mark, governed_mark;
        host.countProgramItemsLocked(pgm, host_mark);
        governed.countProgramItemsLocked(pgm, governed_mark);
        dbg_mark_alloc_begin();
        dbg_mark_alloc();
        drained.reserve(host_mark.other_count + governed_mark.other_count);
        try {
            host.reserveProgramMarkLocked(pgm, host_mark);
            governed.reserveProgramMarkLocked(pgm, governed_mark);
        } catch (...) {
            host.undoProgramMarkLocked(pgm, host_mark);
            governed.undoProgramMarkLocked(pgm, governed_mark);
            throw;
        }
        // nothing is allocated from here on
        host.drainProgramLocked(pgm, host_mark, drained);
        governed.drainProgramLocked(pgm, governed_mark, drained);
    }

    for (auto& item : drained) {
        QoreCallDispatchLane::releaseWorkItem(item, &item_xsink, ctrl);
        held_exceptions.add(item_xsink);
    }
}

#ifdef DEBUG
size_t QoreCallDispatcher::dbgParkedReleases(QoreProgram* pgm) {
    size_t count = 0;
    for (QoreCallDispatchLane* lane : {&host, &governed}) {
        AutoLocker al(lane->m);
        auto i = lane->parked_program_releases.find(pgm);
        if (i != lane->parked_program_releases.end()) {
            count += i->second.size();
        }
    }
    return count;
}

QoreHashNode* AsyncIoControllerPriv::dbgParkProgramReleasesTest(const ResolvedCallReferenceNode* make,
        ExceptionSink* xsink) {
    ReferenceHolder<AsyncIoControllerPriv> ctrl(qore_get_async_io_controller_if_exists(), xsink);
    if (!ctrl) {
        xsink->raiseException("DBG-ERROR", "no async I/O controller");
        return nullptr;
    }
    ctrl->ensureCallDispatcher();
    QoreCallDispatcher* cd = ctrl->call_dispatcher.load(std::memory_order_acquire);
    QoreProgram* pgm = nullptr;
    int64 parked = 0;
    {
        // the objects' last references are those of the release items once this ends
        ValueHolder objects(make->execValue(nullptr, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        const QoreListNode* l = objects->getType() == NT_LIST ? objects->get<const QoreListNode>() : nullptr;
        if (!l || l->empty() || l->retrieveEntry(0).getType() != NT_OBJECT) {
            xsink->raiseException("DBG-ERROR", "the code must return a list of objects");
            return nullptr;
        }
        pgm = l->retrieveEntry(0).get<const QoreObject>()->getProgram();
        cd->markProgramShuttingDown(pgm, xsink);
        for (size_t i = 0; i < l->size(); ++i) {
            QoreObject* obj = const_cast<QoreObject*>(l->retrieveEntry(i).get<const QoreObject>());
            std::unique_ptr<AsyncIoDeferredRelease> refs(new AsyncIoDeferredRelease);
            obj->ref();
            refs->sock_obj = obj;
            cd->dispatchReleaseAsync(refs.release());
        }
        parked = cd->dbgParkedReleases(pgm);
    }
    cd->clearProgramShuttingDown(pgm, xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("parked", parked, xsink);
    return rv.release();
}

QoreHashNode* AsyncIoControllerPriv::dbgParkProgramReleaseTest(QoreObject* obj, ExceptionSink* xsink) {
    QoreProgram* pgm = obj->getProgram();
    ReferenceHolder<AsyncIoControllerPriv> ctrl(qore_get_async_io_controller_if_exists(), xsink);
    if (!ctrl || !pgm) {
        xsink->raiseException("DBG-ERROR", "no async I/O controller, or the object has no Program");
        return nullptr;
    }
    ctrl->ensureCallDispatcher();
    QoreCallDispatcher* cd = ctrl->call_dispatcher.load(std::memory_order_acquire);
    // the mark also drains and discards the items of the Program that are queued: the test uses a Program of its own
    cd->markProgramShuttingDown(pgm, xsink);
    std::unique_ptr<AsyncIoDeferredRelease> refs(new AsyncIoDeferredRelease);
    obj->ref();
    refs->sock_obj = obj;
    cd->dispatchReleaseAsync(refs.release());
    int64 parked = cd->dbgParkedReleases(pgm);
    cd->clearProgramShuttingDown(pgm, xsink);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("parked", parked, xsink);
    rv->setKeyValue("after_clear", static_cast<int64>(cd->dbgParkedReleases(pgm)), xsink);
    return rv.release();
}
#endif

void QoreCallDispatcher::clearProgramShuttingDown(QoreProgram* pgm, ExceptionSink* xsink) {
#ifdef DEBUG
    QoreCallDispatcherDbgUse dbg_use(dbg_users);
#endif
    // each release runs with an empty sink, and the exceptions are held in a sink managed outside of Qore until all
    // have run: an exception counted as active on the thread would change what the next destructor does (a transaction
    // helper would roll back, for one); see AsyncIoControllerPriv::cancelByProgram()
    AsyncIoHeldExceptions held_exceptions(xsink);
    ExceptionSink item_xsink;
    // the parked release items are released before the mark is cleared: a release can park more of them, in either lane
    while (true) {
        std::vector<AsyncWorkItem> host_parked, governed_parked;
        {
            AutoLocker gl(governed.m);
            AutoLocker hl(host.m);
            auto hi = host.parked_program_releases.find(pgm);
            auto gi = governed.parked_program_releases.find(pgm);
            if (hi == host.parked_program_releases.end() && gi == governed.parked_program_releases.end()) {
                host.shutting_down_programs.erase(pgm);
                governed.shutting_down_programs.erase(pgm);
                return;
            }
            if (hi != host.parked_program_releases.end()) {
                host_parked.swap(hi->second);
                host.parked_program_releases.erase(hi);
            }
            if (gi != governed.parked_program_releases.end()) {
                governed_parked.swap(gi->second);
                governed.parked_program_releases.erase(gi);
            }
        }
        host.releaseParkedItems(pgm, host_parked, &item_xsink);
        held_exceptions.add(item_xsink);
        governed.releaseParkedItems(pgm, governed_parked, &item_xsink);
        held_exceptions.add(item_xsink);
    }
}

void QoreCallDispatchLane::releaseParkedItems(QoreProgram* pgm, std::vector<AsyncWorkItem>& items,
        ExceptionSink* xsink) {
    // each release runs with an empty sink, and the exceptions are held until all have run, as in
    // clearProgramShuttingDown()
    AsyncIoHeldExceptions held_exceptions(xsink);
    ExceptionSink item_xsink;
    // each release runs in the Program, as a worker runs a release item (see workerLoop()): with its parse options,
    // and counted in its threads; the Program can still be entered, as its threads have not been waited for yet
    QoreThreadRuntimeParseOptions item_po;
    item_po.po = pgm->getParseOptions();
    QoreThreadRuntimeParseOptionsHelper item_po_helper(&item_po);
    for (auto& item : items) {
        // the helper reports exceptions in its destructor to the sink, which must outlive it
        ExceptionSink pgm_guard_xsink;
        ProgramThreadCountContextHelper pgm_guard;
        pgm_guard.set(&pgm_guard_xsink, pgm, true);
        // a failure to enter leaves the release outside the Program, as on a worker
        pgm_guard_xsink.clear();
        releaseWorkItem(item, &item_xsink, ctrl);
        held_exceptions.add(item_xsink);
    }
    items.clear();
}

std::string QoreCallDispatcher::ownerMarkKey(const std::string& owner, const AioAppRestriction& restrict_app) {
    if (!restrict_app.restricted) {
        return owner;
    }
    // a key that no owner string has: the owner, a NUL character and the application
    std::string key = owner;
    key.push_back('\0');
    key += std::to_string(restrict_app.app_id);
    return key;
}

bool QoreCallDispatchLane::ownerShuttingDownLocked(const AsyncWorkItem& item) const {
    if (item.owner.empty() || shutting_down_owners.empty()) {
        return false;
    }
    if (shutting_down_owners.count(item.owner)) {
        return true;
    }
    AioAppRestriction r;
    r.restricted = true;
    r.app_id = item.app_pgm_id;
    return shutting_down_owners.count(QoreCallDispatcher::ownerMarkKey(item.owner, r)) > 0;
}

void QoreCallDispatchLane::markOwnerShuttingDown(const std::string& owner, const AioAppRestriction& restrict_app,
        std::vector<AsyncWorkItem>& drained) {
    AutoLocker al(m);
    ++shutting_down_owners[QoreCallDispatcher::ownerMarkKey(owner, restrict_app)];

    // Drop already-queued items for this owner in the same critical section as
    // the mark.  A worker would discard them anyway (workerLoop()'s
    // owner_shutting_down branch), but only after popping them, which makes
    // waitForOwnerIdle() depend on the worker pool having a free thread — and
    // the caller of flushCallbacksByOwner() can itself be what is starving that
    // pool.  See the header comment on this method for the observed deadlock.
    //
    // Partitioned in two linear passes rather than erased in place: this runs on
    // every connection-manager teardown, and erasing from the middle of a deque
    // is O(n) per item.  The common case — nothing queued for this owner — costs
    // one scan and no allocation.
    size_t matches = 0;
    // a restricted mark drops only the items of the caller's application (qore#7010)
    auto marked = [&owner, &restrict_app](const AsyncWorkItem& qi) {
        return qi.owner == owner && (!restrict_app.restricted || qi.app_pgm_id == restrict_app.app_id);
    };
    for (const auto& qi : async_queue) {
        if (marked(qi)) {
            ++matches;
        }
    }
    if (matches) {
        drained.reserve(drained.size() + matches);
        std::deque<AsyncWorkItem> keep;
        for (auto& qi : async_queue) {
            if (!marked(qi)) {
                keep.push_back(std::move(qi));
                continue;
            }
            // active_per_owner is incremented at enqueue time; the matching
            // decrement must happen here for drained items, or waitForOwnerIdle()
            // would hang on items that will never be popped.  active_per_program
            // is NOT decremented: it is only incremented when a worker pops an item.
            uncountOwnerItemLocked(qi);
            drained.push_back(std::move(qi));
        }
        async_queue.swap(keep);
        // the calling thread runs code, so this never ends the process
        (void)countServiceWorkersLocked();
        // waitForIdle()'s predicate counts queued non-continuePoll items, so
        // removing them here must wake any thread blocked in it.
        idle_cond.broadcast();
    }
}

void QoreCallDispatcher::markOwnerShuttingDown(const std::string& owner,
        const AioAppRestriction& restrict_app) noexcept {
    if (owner.empty()) {
        return;
    }

    // Items are moved out of the queue under the lock and released after it is
    // dropped, and after both lanes are marked; see releaseWorkItem() for why
    // the derefs cannot run under the lock.
    std::vector<AsyncWorkItem> drained;
    host.markOwnerShuttingDown(owner, restrict_app, drained);
    governed.markOwnerShuttingDown(owner, restrict_app, drained);

    ExceptionSink xsink;
    for (auto& item : drained) {
        QoreCallDispatchLane::releaseWorkItem(item, &xsink, ctrl);
    }
}

void QoreCallDispatchLane::clearOwnerShuttingDown(const std::string& owner, const AioAppRestriction& restrict_app) {
    AutoLocker al(m);
    auto it = shutting_down_owners.find(QoreCallDispatcher::ownerMarkKey(owner, restrict_app));
    if (it != shutting_down_owners.end() && --it->second <= 0) {
        shutting_down_owners.erase(it);
    }
}

void QoreCallDispatcher::clearOwnerShuttingDown(const std::string& owner, const AioAppRestriction& restrict_app) {
    if (owner.empty()) {
        return;
    }
    host.clearOwnerShuttingDown(owner, restrict_app);
    governed.clearOwnerShuttingDown(owner, restrict_app);
}

void QoreCallDispatcher::waitForOwnerIdle(const std::string& owner) {
    if (owner.empty()) {
        return;
    }
    // A dispatcher callback worker must NEVER block here.
    //
    // flushCallbacksByOwner() can be reached re-entrantly from a destructor that
    // runs synchronously inside a dispatched callback.  Waiting from the worker
    // can deadlock in two ways:
    //   1. self-wait: the worker's own in-flight item is still counted in
    //      active_per_owner and cannot be decremented while the worker blocks;
    //   2. sibling-lock cycle: another same-owner callback can be blocked on a
    //      lock held by this worker's destructor call chain, while this worker
    //      waits for that sibling to drain.
    // External callers still block until the owner has fully drained.
    if (on_callback_worker) {
        return;
    }
    // the owner is marked in both lanes, so that neither starts another callback of it
    host.waitForOwnerIdle(owner);
    governed.waitForOwnerIdle(owner);
}

void QoreCallDispatchLane::waitForOwnerIdle(const std::string& owner) {
    AutoLocker al(m);
    while (true) {
        auto it = active_per_owner.find(owner);
        if (it == active_per_owner.end() || it->second.items <= 0) {
            break;
        }
        // the callbacks of the owner that wait outside the flushes of this thread are not waited for (qore#8182), if
        // their items are in the count: that of a callback whose references are being released is not
        if (!outside_waits.empty() && it->second.items <= outsideOwnerWaitsLocked(q_gettid(), owner, true)) {
            break;
        }
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(1);
#endif
        owner_idle_cond.wait(m);
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(-1);
#endif
    }
}

void QoreCallDispatcher::waitForAppIdle(qore_program_id_t app_id) {
    // a worker's own callback, or that of another worker of the application that waits for it, cannot end while the
    // worker waits (see waitForOwnerIdle())
    if (on_callback_worker) {
        return;
    }
    // the end of each item broadcasts idle_cond
    waitForLanes([app_id](const QoreCallDispatchLane& lane) {
        return lane.appIdleLocked(app_id);
    });
}

bool QoreCallDispatchLane::appIdleLocked(qore_program_id_t app_id) const {
    auto it = active_per_app.find(app_id);
    if (it != active_per_app.end() && it->second > 0) {
        return false;
    }
    for (const auto& qi : async_queue) {
        if (qi.type != DT_CONTINUE_POLL && qi.app_pgm_id == app_id) {
            return false;
        }
    }
    return true;
}

void QoreCallDispatcher::waitForOwnerAppIdle(const std::string& owner, qore_program_id_t app_id) {
    if (owner.empty()) {
        return;
    }
    // a dispatcher callback worker never blocks here, for the reasons given in waitForOwnerIdle()
    if (on_callback_worker) {
        return;
    }
    host.waitForOwnerAppIdle(owner, app_id);
    governed.waitForOwnerAppIdle(owner, app_id);
}

void QoreCallDispatchLane::waitForOwnerAppIdle(const std::string& owner, qore_program_id_t app_id) {
    AutoLocker al(m);
    const auto key = std::make_pair(owner, app_id);
    while (true) {
        auto it = active_per_owner_app.find(key);
        if (it == active_per_owner_app.end() || it->second <= 0) {
            break;
        }
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(1);
#endif
        owner_idle_cond.wait(m);
#ifdef DEBUG
        dbgCountOwnerIdleWaiter(-1);
#endif
    }
}

void QoreCallDispatchLane::workerEntry(ExceptionSink* xsink, void* arg) {
    // the worker's loop runs no Qore code below its work items: each item's captured origin decides (qore#8257)
    qore_set_thread_worker_root();
    QoreCallDispatchLane* self = static_cast<QoreCallDispatchLane*>(arg);
    self->workerLoop(xsink);
    if (*xsink) {
        xsink->clear();
    }
}

static const char* getDispatchTypeName(QoreCallDispatcher::DispatchType type) {
    switch (type) {
        case QoreCallDispatcher::DT_ABORT:
            return "abort";
        case QoreCallDispatcher::DT_ON_COMPLETE:
            return "onComplete";
        case QoreCallDispatcher::DT_CALLBACK:
            return "callback";
        case QoreCallDispatcher::DT_CONTINUE_POLL:
            return "continuePoll";
        case QoreCallDispatcher::DT_STREAM_DATA_NOTIFY:
            return "onStreamData";
        case QoreCallDispatcher::DT_STREAM_SEND_RESULT_NOTIFY:
            return "onStreamSendResult";
        case QoreCallDispatcher::DT_POLL_COMPLETE_NOTIFY:
            return "onPollComplete";
        case QoreCallDispatcher::DT_RELEASE:
            return "release";
        case QoreCallDispatcher::DT_NATIVE_TASK:
            return "nativeTask";
    }
    return "unknown";
}

void QoreCallDispatchLane::workerLoop(ExceptionSink* xsink) {
    // Marks this thread as a dispatcher callback worker, so that a re-entrant flushCallbacksByOwner() is recognised as
    // running on a callback worker and returns immediately instead of blocking and deadlocking the dispatcher.  Set for
    // the whole loop: user code runs for an item from the entry into its Program (the thread entry handler) to the
    // destruction of the item itself, after everything below, and none runs while the worker waits for an item.  See
    // on_callback_worker, waitForOwnerIdle() and AsyncIoController::onCallbackWorker().
    struct CallbackWorkerGuard {
        bool prev;
        CallbackWorkerGuard() : prev(on_callback_worker) {
            on_callback_worker = true;
        }
        ~CallbackWorkerGuard() {
            on_callback_worker = prev;
        }
    } cb_worker_guard;

    while (true) {
        AsyncWorkItem async_item{nullptr, nullptr, nullptr, nullptr, DT_ABORT, nullptr, std::string()};
        // true if async_item is counted in active_per_app (qore#6750)
        bool app_counted = false;
        // true if async_item is counted in active_per_owner_app (qore#6750), at owner_app_it, which stays valid while
        // the item is counted (the entry is erased only when its count reaches 0), so that the item is uncounted
        // without allocating
        bool owner_app_counted = false;
        owner_app_count_map_t::iterator owner_app_it;
        // the entry of the owner of a callback in active_per_owner, in which the callback is counted until its
        // references have been released
        owner_count_map_t::value_type* owner_entry = nullptr;

        {
            AutoLocker al(m);
            // a worker that waits is counted for the time of the wait
            struct WaitingWorker {
                QoreCallDispatchLane& lane;
                bool waiting = false;
                WaitingWorker(QoreCallDispatchLane& lane) : lane(lane) {
                }
                ~WaitingWorker() {
                    end();
                }
                void end() {
                    if (waiting) {
                        waiting = false;
                        --lane.waiting_workers;
                        // fewer workers wait: this never ends the process
                        (void)lane.countServiceWorkersLocked();
                    }
                }
            } waiting_worker(*this);
            while (async_queue.empty() && !stopping) {
                if (!waiting_worker.waiting) {
                    ++waiting_workers;
                    waiting_worker.waiting = true;
                    if (countServiceWorkersLocked()) {
                        // the last thread that runs code in a child process without a main thread was this worker, or
                        // has ended while it ran its item (qore#10408)
                        AutoUnlocker ul(m);
                        thread_list.afterLastRelease();
                        // another thread is ending the process
                        continue;
                    }
                }
                int rc = work_avail.wait(m, WORKER_IDLE_TIMEOUT_MS);
                if (rc == ETIMEDOUT && async_queue.empty() && !stopping) {
                    // Idle timeout: exit this worker so active_workers decrements,
                    // allowing a fresh worker to be spawned on the next burst.
                    --active_workers;
                    if (active_workers == 0) {
                        workers_done.broadcast();
                        idle_cond.broadcast();
                    }
                    return;
                }
            }
            if (stopping && async_queue.empty()) {
                --active_workers;
                if (active_workers == 0) {
                    workers_done.broadcast();
                }
                return;
            }
            async_item = std::move(async_queue.front());
            // before the queue is shorter, so that this worker is not counted as one without an item
            waiting_worker.end();
            async_queue.pop_front();
            // another worker can wait without an item now; this one runs code, so this never ends the process
            (void)countServiceWorkersLocked();
            ++active_processing;
            // continuePoll dispatches are excluded from waitForIdle()/
            // flushCallbacks() (they may block indefinitely on OAuth2/
            // happy-eyeballs and are torn down via cancel, not flush).
            if (async_item.type == DT_CONTINUE_POLL) {
                ++active_continue_poll;
            } else {
                // the callback of this worker, which waitForIdle() called on this worker does not wait for
                counted_callback_lane = this;
                if (!async_item.owner.empty()) {
                    // counted when it was queued
                    auto it = active_per_owner.find(async_item.owner);
                    assert(it != active_per_owner.end() && it->second.callbacks > 0);
                    if (it != active_per_owner.end()) {
                        owner_entry = &*it;
                        counted_callback_owner = &owner_entry->first;
                        counted_callback_item = true;
                    }
                } else if (async_item.release_counted) {
                    // the release of references of the owner's work, which counts as a callback only
                    auto it = active_per_owner.find(*getReleaseOwner(async_item));
                    assert(it != active_per_owner.end() && it->second.callbacks > 0);
                    if (it != active_per_owner.end()) {
                        owner_entry = &*it;
                        counted_callback_owner = &owner_entry->first;
                        counted_callback_item = false;
                    }
                }
                // the callbacks of an application, which waitForAppIdle() waits for (qore#6750); an item that cannot
                // be counted for lack of memory is not waited for, and so not uncounted either
                if (async_item.app_pgm_id && async_item.app_pgm_id != QORE_NO_PROGRAM_ID) {
                    try {
                        ++active_per_app[async_item.app_pgm_id];
                        app_counted = true;
                    } catch (const std::bad_alloc&) {
                    }
                    // the callbacks of an owner of an application, which waitForOwnerAppIdle() waits for
                    if (!async_item.owner.empty()) {
                        try {
                            owner_app_it = active_per_owner_app.emplace(std::make_pair(async_item.owner,
                                async_item.app_pgm_id), 0).first;
                            ++owner_app_it->second;
                            owner_app_counted = true;
                        } catch (const std::bad_alloc&) {
                        }
                    }
                }
            }
            // Track per-program active count for targeted flush
            if (async_item.pgm) {
                ++active_per_program[async_item.pgm];
            }
            // NOTE: per-owner count was already incremented at enqueue() time
            // (see there for rationale).  It is decremented below after the
            // work item is fully processed or discarded.
        }

        // a cancellation request made while no item ran on this worker (while the previous item's references and
        // thread-local data were released, or while the worker waited for this item) applies to no item: it is
        // discarded, so that it cannot cancel this unrelated item; a request made from here on is aimed at this item
        // and ends with it (see "Thread Cleanup and Worker Recycling" in design/cooperative-cancellation.md)
        end_thread_cancellation();

        // a callback of the item can call fork(): the child leaves the worker at once, as the dispatcher's and the
        // controller's locks and queues belong to the parent, whose threads that can hold them do not exist in the
        // child (qore#7579)
        const unsigned item_fork_gen = qore_fork_get_generation();
        auto forked_here = [item_fork_gen]() -> bool { return qore_fork_get_generation() != item_fork_gen; };

        // Enter program context for the duration of dispatch + cleanup so the
        // worker contributes to the target program's thread_count.  Without
        // this, qore_program_private::waitForTerminationAndClear() can advance
        // past waitForAllThreadsToTerminateIntern() while this worker is still
        // running object destructors that depend on program data — causing
        // PROGRAM-ERROR or stale-pointer SIGSEGVs (esp. for module-jni twins
        // whose finalize() re-enters Qore through evalMethod).  The dep-ref
        // already keeps program memory alive; this helper adds the missing
        // thread_count contribution so the teardown thread blocks at
        // pcond.wait until the worker completes its iteration.  set() may fail
        // if ptid is already set (program past the teardown gate); in that
        // case we proceed best-effort without program context — same behavior
        // as before this fix.
        //
        // The helper keeps the sink it is given for its destructor, which reports there the exceptions of the
        // Program's thread exit handler and of clearing a Program deleted while the helper was active, so the sink
        // must outlive the helper; exceptions left in it then are handled when it goes out of scope.
        //
        // Work that the module cleanup handed over (see qore_close_module_programs()) is part of the cleanup: its
        // callbacks and the release of the item's own references below can enter the Programs of the modules, as the
        // thread that handed it over can; so the delegation is declared before the item's Program is entered and
        // outlives that release.  The controller's own references to the work are released later by a DT_RELEASE
        // item (or a synchronous caller), which carries the flag itself (AsyncIoDeferredRelease::module_cleanup_delegate)
        QoreModuleCleanupDelegateHelper cleanup_delegate(async_item.sandbox_ctx
            && async_item.sandbox_ctx->module_cleanup_delegate);
        // the origin of the call chain of the code that submitted the operation or added the timer, captured with it;
        // restored after the item, so that nothing carries over to the next item of the worker (qore#8257)
        QoreChainOriginScope chain_origin_scope(async_item.sandbox_ctx ? async_item.sandbox_ctx->chain_origin
            : QoreChainOrigin());
        // the work of an operation that the cleanup canceled cannot start new asynchronous work (see
        // checkModuleCleanupNewWork(), qore#7027)
        ModuleCleanupAsyncCallbackHelper cleanup_callback(async_item.sandbox_ctx
            && async_item.sandbox_ctx->module_cleanup_canceled);
        // the item's callbacks run with the parse options of its Program, as calls of the code of that Program do,
        // installed before the Program is entered, whose thread entry handler and initialization run then: a
        // callback that is a call reference to builtin code sets no options of its own, and the worker has none, so
        // it ran without the restrictions of the Program that registered it (qore#6208)
        QoreThreadRuntimeParseOptions item_po;
        if (async_item.pgm) {
            item_po.po = async_item.pgm->getParseOptions();
        }
        // a step runs for the code that submitted the operation: its caller restrictions replace those of the code
        // that started the worker (empty: workers are started without inheriting them) (qore#6844)
        // (and as the checks that a lent object's method does not lend see them: the borrower's)
        // (and the restrictions for the Programs that it creates that the submitter recorded, qore#8023)
        const bool submitter_restrictions = async_item.sandbox_ctx
            && (async_item.sandbox_ctx->caller_restrictions || async_item.sandbox_ctx->lent_to_restrictions
                || async_item.sandbox_ctx->caller_program_creation.carries());
        if (submitter_restrictions) {
            item_po.caller_domain_restrictions = async_item.sandbox_ctx->caller_restrictions;
            item_po.lent_to_domain_restrictions = async_item.sandbox_ctx->lent_to_restrictions;
            item_po.program_creation = async_item.sandbox_ctx->caller_program_creation;
        }
        // and as part of the lent Program call that submitted the operation, if any (qore#7693): the options hold
        // references to its Programs while they are installed
        const bool submitter_lent = async_item.sandbox_ctx && async_item.sandbox_ctx->lent;
        if (submitter_lent) {
            item_po.setLentCall(async_item.sandbox_ctx->lent_target, async_item.sandbox_ctx->lent_borrower,
                async_item.sandbox_ctx->lent_debugger_only, async_item.sandbox_ctx->lent_sandboxed_borrower);
        }
        // and whether the submitting code acted for a borrower that does not hold the DEBUGGER domain, also without a
        // record (qore#8782)
        const bool submitter_lacks_debugger = async_item.sandbox_ctx && async_item.sandbox_ctx->lent_lacks_debugger;
        item_po.lent_lacks_debugger = submitter_lacks_debugger;
        // decided for the step, which runs for the submitting code: it replaces the decision for the work that the
        // worker ran before (a context is kept for a submitter that lacks the domain, see
        // capture_async_io_sandbox_context(), so without one the submitter does not lack it)
        item_po.lent_decided = true;
        // the item is work of the code that submitted the operation or added the timer, whose generation its context
        // carries, or else work of its own: a worker does not share one generation between the work of different
        // callers (qore#7010)
        QoreWorkGenerationHelper work_gen_helper(async_item.sandbox_ctx && async_item.sandbox_ctx->work_gen
            ? async_item.sandbox_ctx->work_gen : qore_new_work_generation());
        QoreThreadRuntimeParseOptionsHelper item_po_helper((async_item.pgm || submitter_restrictions || submitter_lent
            || submitter_lacks_debugger) ? &item_po : nullptr);
        // a callback that is not run in a Program (a timer's) runs with the options of the code that registered it,
        // which for module code running for a sandboxed caller include the caller's restrictions (qore#6208)
        QoreThreadRuntimeParseOptionsHelper registrar_po_helper(async_item.runtime_po.get());
        ExceptionSink pgm_guard_xsink;
        std::unique_ptr<ProgramThreadCountContextHelper> pgm_guard;
        if (async_item.pgm) {
#ifdef DEBUG
            // a test can make the worker wait here, after it has taken the step and before it enters the Program, so
            // that the Program's cancellation finds the step in flight (qore#6703)
            if (async_item.type == DT_CONTINUE_POLL) {
                AsyncIoControllerPriv::dbgTakeCancelPause(AsyncIoControllerPriv::DBG_CANCEL_STEP_BEFORE_ENTRY);
            }
#endif
            pgm_guard.reset(new ProgramThreadCountContextHelper);
            pgm_guard->set(&pgm_guard_xsink, async_item.pgm, true);
            // a failure to enter, including a failed thread entry handler, leaves the worker outside the Program;
            // each callback below enters the Program itself, and a failure there is the callback's exception
            pgm_guard_xsink.clear();
        }

        ExceptionSink work_xsink;
        // the refusals of this thread's entries into the Programs of the modules before the item runs (see below)
        const uint64_t module_entry_refusals = qore_module_entry_refusals();
        const char* method_name = nullptr;
        // the class of the operation of a continuePoll() item, whose reference is released after the step; for the
        // log below (copied, as the release can delete the object and, with it, the last reference to its class)
        std::string step_class_name;

        // A step of a poll operation is governed by the sandbox of the code that submitted the operation, not by
        // the context of this worker: without it, a connection made here (to follow a redirect, retry a failed
        // connection, or try another address) would not be checked against the sandbox (see AsyncIoSandboxContext)
        // (a context kept only for the module cleanup's delegation has no sandbox to apply: the sandbox lookups of the
        // worker then resolve normally)
        std::optional<QoreSandboxContextHelper> sandbox_guard;
        // the isolation of a trusted build that submitted the operation holds in its steps as well (qore#6536)
        if (async_item.sandbox_ctx && (async_item.sandbox_ctx->manager || async_item.sandbox_ctx->policy_manager
                || async_item.sandbox_ctx->isolation)) {
            sandbox_guard.emplace(*async_item.sandbox_ctx);
            // the code that submitted the operation pays for its steps after a limit or an interrupt; the end of the
            // operation is cleanup of the code that the operation belongs to, which has calls of its own for it
            if (pgm_guard && async_item.type != DT_ABORT && async_item.type != DT_ON_COMPLETE) {
                pgm_guard->noteSandboxApplied();
            }
        }
        // the item runs for code that is sandboxed or acts for sandboxed code also where its context has no sandbox
        // to apply (module code acting for sandboxed code): its exceptions are raised for that code (qore#7286)
        QoreSubmitterScope submitter_scope(async_item.sandbox_ctx, nullptr);
        // the item's code runs for the application of its operation (or timer): an operation that it submits belongs
        // to that application, also when no Program of the application is on this thread's stack (qore#7010)
        std::unique_ptr<AioCallbackAppScope> app_scope;
        if (async_item.app_pgm_id) {
            app_scope.reset(new AioCallbackAppScope(async_item.app_pgm_id));
        }

#ifdef DEBUG
        if (async_item.type == DT_CALLBACK && async_item.timer_id > 0 && ctrl
                && qore_dbg_timer_before_call_hold_armed.load(std::memory_order_relaxed)) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::TimerBeforeCall);
        }
#endif

        // Check if the item's program or owner is shutting down — if so, skip
        // the callback.  For program shutdown: avoids PROGRAM-ERROR once ptid
        // is set.  For owner shutdown: caller (e.g. a connection manager's
        // destructor) is waiting for per-owner drain so it can safely destroy
        // state the callback would touch.  For DT_CONTINUE_POLL, we still
        // must send a "completed" result back to the I/O thread so it cleans
        // up the cache entry.
        bool pgm_shutting_down = false;
        bool owner_shutting_down = false;
        {
            AutoLocker al(m);
            if (async_item.pgm) {
                pgm_shutting_down = shutting_down_programs.count(async_item.pgm) > 0;
            }
            if (!async_item.owner.empty()) {
                owner_shutting_down = ownerShuttingDownLocked(async_item);
            }
        }

        // the item is work that the module cleanup counts: its callbacks and the release of its references below
        // (which can run destructors of objects of a module's classes) can hand work over to another thread
        // (AsyncIoController::holdModuleCleanupWork(), qore#7239); declared after the item, so it ends before the
        // item's work is no longer counted
        QoreModuleCleanupCountedWorkScope counted_scope(async_item.module_cleanup_work
            || (async_item.sandbox_ctx && async_item.sandbox_ctx->module_cleanup_work), &async_item.owner);

        if (pgm_shutting_down || owner_shutting_down) {
            if (async_item.timer_id > 0 && ctrl) {
                ctrl->claimDispatchedTimer(async_item.timer_id);
                async_item.timer_id = 0;
            }
            if (async_item.type == DT_CONTINUE_POLL && async_item.controller) {
                // Tell the I/O thread this op is done (cache entry likely
                // already removed by CancelByProgram, but this is safe)
                async_item.controller->enqueueContinuePollResult(
                    async_item.key, async_item.op_id, async_item.thread_idx, nullptr, nullptr,
                    AsyncIoStepEnd::Discarded);
                async_item.controller->deref(&work_xsink);
                async_item.controller = nullptr;
            }
            // Fall through to cleanup below
        } else {
            switch (async_item.type) {
                case DT_ABORT: {
                    method_name = "abort";
                    if (async_item.spop_obj->isCurrent()) {
#ifdef DEBUG
                        if (qore_dbg_callback_before_call_hold_armed.load(std::memory_order_relaxed)) {
                            qore_dbg_http_hold(QoreDbgHttpHoldPoint::AbortBeforeCall, async_item.spop_obj);
                        }
#endif
                        {
                            ValueHolder rv(async_item.spop_obj->evalMethod("abort", nullptr, &work_xsink),
                                &work_xsink);
                        }
                        if (forked_here()) {
                            return;
                        }
                    }
                    // the result of the operation is delivered once abort() has returned; see
                    // AsyncIoControllerPriv::AbortThenDeliverTask
                    if (async_item.native_task) {
                        AsyncIoNativeTask* task = async_item.native_task;
                        async_item.native_task = nullptr;
                        // the delivery runs as an item of its own would: a cancellation aimed at abort() and the
                        // thread-local data that abort() set end here
                        end_thread_cancellation();
                        clear_all_program_thread_local_data();
                        // an onComplete() queued as an item of its own would be discarded once its Program or owner
                        // has begun to shut down (see markProgramShuttingDown() and markOwnerShuttingDown()), which
                        // can have happened while abort() ran
                        bool shutting_down;
                        {
                            AutoLocker al(m);
                            shutting_down = (async_item.pgm && shutting_down_programs.count(async_item.pgm) > 0)
                                || ownerShuttingDownLocked(async_item);
                        }
                        // the task gets a sink of its own: an exception of abort() is reported below
                        ExceptionSink task_xsink;
                        if (shutting_down) {
                            task->discard(&task_xsink);
                        } else {
#ifdef DEBUG
                            if (async_item.after_abort_on_complete) {
                                front.dbg_on_complete_dispatched.fetch_add(1, std::memory_order_acq_rel);
                            }
#endif
                            task->run(&task_xsink);
                        }
                        delete task;
                        // Filter self OBJECT-ALREADY-DELETED independently on work_xsink (abort()) and task_xsink
                        // (the follow-up delivery task / onComplete()) before assimilating into work_xsink:
                        // - if abort() raised a real error and onComplete() then deleted the operation and raised
                        //   self OBJECT-ALREADY-DELETED, filtering task_xsink keeps only abort()'s real error;
                        // - conversely, if abort() deleted the operation and raised self OBJECT-ALREADY-DELETED and
                        //   task->run()/discard() (e.g. queue->push() on an errored Queue) raised a real error,
                        //   filtering work_xsink prevents self OBJECT-ALREADY-DELETED from mixing with or masking
                        //   the delivery error (qore#9112).
                        if (work_xsink
                                && qore_es_private::isDeletedObjectExceptionOnly(&work_xsink, async_item.spop_obj)
                                && !async_item.spop_obj->isCurrent()) {
                            work_xsink.clear();
                        }
                        if (task_xsink
                                && qore_es_private::isDeletedObjectExceptionOnly(&task_xsink, async_item.spop_obj)
                                && !async_item.spop_obj->isCurrent()) {
                            task_xsink.clear();
                        }
                        if (task_xsink && !work_xsink) {
                            // the exception is from the operation's onComplete() / delivery task
                            method_name = "onComplete";
                        }
                        work_xsink.assimilate(task_xsink);
                    }
                    break;
                }
                case DT_ON_COMPLETE: {
                    method_name = "onComplete";
                    if (async_item.spop_obj->isCurrent()) {
#ifdef DEBUG
                        if (qore_dbg_callback_before_call_hold_armed.load(std::memory_order_relaxed)) {
                            qore_dbg_http_hold(QoreDbgHttpHoldPoint::OnCompleteBeforeCall, async_item.spop_obj);
                        }
#endif
                        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                        // false if the result could not be copied for onComplete()
                        bool have_result = true;
                        if (async_item.result) {
                            // the exception of the result as the code of the operation's object sees it, converted
                            // here, in the Program of that code with the submitter's sandbox applied, as for the
                            // operation's steps (qore#9181): the code of a Program that is not a module's decides on
                            // its own options, so the host's code gets it as in its own catch blocks also for a
                            // submitter restricted from external information (see
                            // qore_get_caller_domain_restrictions()); not the submitter's view of the result queue; the
                            // exception kept for it is released in the cleanup below
                            QoreHashNode* op_result = async_io_result_for_op(async_item.result, async_item.op_ex,
                                &work_xsink);
                            async_item.result = nullptr;  // ownership transferred
                            if (op_result) {
                                args->push(op_result, xsink);
                            } else {
                                have_result = false;
                            }
                        }
                        if (have_result) {
                            ValueHolder rv(async_item.spop_obj->evalMethod("onComplete", *args, &work_xsink),
                                &work_xsink);
                        }
                    }
                    break;
                }
                case DT_CALLBACK: {
                    method_name = "callback";
                    bool run_cb = true;
                    bool is_timer = async_item.timer_id > 0;
                    if (is_timer && ctrl) {
                        // Claim the dispatched timer entry under the controller lock before invoking the callback
                        // (qore#8925). A narrow residual window remains between this claim returning true and
                        // callback->invoke() pinning any target object, during which a concurrent cancelTimer()
                        // returns false and the callback still runs; timer owners such as Http2SseStream,
                        // Http3SseStream, WebSocketHandler, and WebSocketClient wrap their weak-method callbacks
                        // outside the object's scope to suppress pre-entry OBJECT-ALREADY-DELETED (or use an owner
                        // tag + flushCallbacksByOwner()).
                        run_cb = ctrl->claimDispatchedTimer(async_item.timer_id);
                        async_item.timer_id = 0;
                    }
                    if (run_cb && async_item.callback) {
#ifdef DEBUG
                        if (is_timer && qore_dbg_timer_after_claim_hold_armed.load(std::memory_order_relaxed)) {
                            qore_dbg_http_hold(QoreDbgHttpHoldPoint::TimerAfterClaim);
                        }
#endif
                        // the first timer that the callback adds for the same sandbox takes the place of this one
                        struct TimerSlotScope {
                            TimerSlotScope(QoreAsyncQueueSlotPtr* slot) {
                                running_timer_slot = slot;
                            }
                            ~TimerSlotScope() {
                                running_timer_slot = nullptr;
                            }
                        } slot_scope(is_timer ? &async_item.queue_slot : nullptr);
                        ValueHolder rv(async_item.callback->invoke(async_item.args, &work_xsink),
                            &work_xsink);
                    }
                    async_item.queue_slot.reset();
                    break;
                }
                case DT_CONTINUE_POLL: {
                    method_name = "continuePoll";
                    QoreHashNode* new_poll_info = nullptr;
                    QoreHashNode* ex_hash = nullptr;
                    // the exception for the code of the operation's object, whose onComplete() converts it where it
                    // runs; ex_hash is the exception for the submitter's receivers (qore#9181)
                    AsyncIoExceptionRef op_ex;
                    bool completed = false;
                    // the operation's state after the step, for its state events
                    std::string state;
                    bool has_state = false;

                    {
                        // Qore poll operations may mutate object-member state and
                        // participate in reference-set scans.  Running many of
                        // them concurrently from the dispatcher can deadlock in
                        // reference-set invalidation, while running them on the
                        // I/O thread is illegal.  Serialize only Qore-level
                        // continuePoll() dispatch; normal callbacks remain
                        // concurrent on the worker pool.  Each lane of the
                        // dispatcher has a lock of its own: a step of governed
                        // code that blocks does not hold up the host's steps.
                        AutoLocker cpl(qore_continue_poll_lock);

                        // Publish the Qore continuePoll() worker context so
                        // nested submits inherit the cancel scope and sync
                        // socket APIs fail fast instead of creating nested fd
                        // polling on a controller-owned socket.
                        struct CPContextGuard {
                            std::string prev;
                            bool prev_in_worker;
                            const AsyncIoControllerPriv* prev_controller;
                            CPContextGuard(const std::string& o, const AsyncIoControllerPriv* controller)
                                    : prev(current_continue_poll_owner),
                                    prev_in_worker(in_async_continue_poll_worker),
                                    prev_controller(current_continue_poll_controller) {
                                current_continue_poll_owner = o;
                                in_async_continue_poll_worker = true;
                                current_continue_poll_controller = controller;
                            }
                            ~CPContextGuard() {
                                current_continue_poll_owner = prev;
                                in_async_continue_poll_worker = prev_in_worker;
                                current_continue_poll_controller = prev_controller;
                            }
                        } cp_context_guard(async_item.owner, async_item.controller);

#ifdef DEBUG
                        // a test holds the worker here, committed to the step, while another thread deletes the
                        // operation (qore#6531), as the I/O thread for a C++ operation
                        if (qore_dbg_continue_poll_hold_armed.load(std::memory_order_relaxed)) {
                            qore_dbg_http_hold(QoreDbgHttpHoldPoint::ContinuePoll, async_item.spop_obj);
                        }
#endif
                        ValueHolder rv(async_item.spop_obj->evalMethod("continuePoll", nullptr, &work_xsink),
                            &work_xsink);
                        if (forked_here()) {
                            return;
                        }
                        if (work_xsink) {
                            QoreException* ex_obj = qore_exception_sink_ops(work_xsink).getException();
                            if (ex_obj) {
                                // also kept for the receivers that see it otherwise (qore#9181)
                                ex_hash = async_io_step_exception(*ex_obj, async_item.receiver_view,
                                    true, async_item.pgm,
                                    async_item.sandbox_ctx, op_ex);
                            }
                            work_xsink.clear();
                        } else if (rv->getType() == NT_HASH) {
                            new_poll_info = rv.releaseAs<QoreHashNode>();
                            // before any check of the poll info, so that what is checked is what is polled (qore#9759)
                            qore_poll_info_take(new_poll_info, &work_xsink);
                            // an operation of sandboxed code cannot have the controller poll the connection socket
                            // of a server (qore#7338); checked here, with the submitter's sandbox context applied
                            if (work_xsink
                                    || AsyncIoControllerPriv::checkPollInfoServerSockets(new_poll_info, &work_xsink)) {
                                QoreException* ex_obj = qore_exception_sink_ops(work_xsink).getException();
                                if (ex_obj) {
                                    // also kept for the receivers that see it otherwise (qore#9181)
                                    ex_hash = async_io_step_exception(*ex_obj, async_item.receiver_view,
                                        true, async_item.pgm,
                                        async_item.sandbox_ctx, op_ex);
                                }
                                work_xsink.clear();
                                new_poll_info->deref(&work_xsink);
                                work_xsink.clear();
                                new_poll_info = nullptr;
                            }
                        } else {
                            completed = true;
                        }

                        // Dispatch stream-data-ready notifications for the operations that have a
                        // getAndClearDataReadyStreams() method (Http3ServerPollOperation and the Qore classes that
                        // implement it).  Called here (on the worker) instead of the I/O thread so the I/O thread
                        // is never blocked by Qore method invocations; not called for an operation without the
                        // method, for which it would raise a missing-method exception on every step (qore#8132)
                        if (async_item.data_ready_streams && !completed && !ex_hash) {
                            ExceptionSink stream_xsink;
                            ValueHolder streams_val(async_item.spop_obj->evalMethod(
                                "getAndClearDataReadyStreams", nullptr, &stream_xsink), &stream_xsink);
                            if (forked_here()) {
                                return;
                            }
                            // a list that weak references designate is read as a copy (qore#9670)
                            if (!stream_xsink && !qore_weak_read_value(*streams_val, &stream_xsink)
                                    && streams_val->getType() == NT_LIST) {
                                const QoreListNode* sl = streams_val->get<const QoreListNode>();
                                if (sl && sl->size() > 0) {
                                    for (size_t i = 0; i < sl->size(); ++i) {
                                        if (!(i % 100) && qore_check_cancel(&work_xsink,
                                                "async stream data dispatch")) {
                                            QoreException* ex_obj = qore_exception_sink_ops(work_xsink).getException();
                                            if (ex_obj) {
                                                // also kept for the receivers that see it otherwise (qore#9181)
                                                ex_hash = async_io_step_exception(*ex_obj, async_item.receiver_view,
                                                    true, async_item.pgm,
                                                    async_item.sandbox_ctx, op_ex);
                                            }
                                            work_xsink.clear();
                                            break;
                                        }
                                        QoreValue v = sl->retrieveEntry(i);
                                        std::string skey;
                                        if (v.getType() == NT_STRING) {
                                            QoreStringValueHelper str(v);
                                            skey = str->c_str();
                                        } else {
                                            skey = std::to_string(v.getAsBigInt());
                                        }
                                        async_item.controller->enqueueStreamDataDispatch(
                                            async_item.spop_obj, skey, async_item.owner,
                                            async_item.sandbox_ctx, async_item.app_pgm_id);
                                    }
                                }
                            }
#ifdef DEBUG
                            if (stream_xsink) {
                                qore_dbg_data_ready_streams_dropped.fetch_add(1, std::memory_order_relaxed);
                            }
#endif
                            // an exception raised by the method is not the step's
                            stream_xsink.clear();
                        }

                        // The state is read on this thread, right after the step and under the same lock, as the
                        // step that changed it ran here; the I/O thread decides whether it is reported.  An
                        // exception from getState() ends the operation as if the step had raised it.
                        if (async_item.read_state) {
                            ExceptionSink state_xsink;
                            ValueHolder state_val(async_item.spop_obj->evalMethod("getState", nullptr,
                                &state_xsink), &state_xsink);
                            if (forked_here()) {
                                return;
                            }
                            if (state_xsink) {
                                if (!ex_hash) {
                                    QoreException* ex_obj = qore_exception_sink_ops(state_xsink).getException();
                                    if (ex_obj) {
                                        // also kept for the receivers that see it otherwise (qore#9181)
                                        ex_hash = async_io_step_exception(*ex_obj, async_item.receiver_view,
                                            true, async_item.pgm,
                                            async_item.sandbox_ctx, op_ex);
                                    }
                                    if (new_poll_info) {
                                        new_poll_info->deref(&work_xsink);
                                        new_poll_info = nullptr;
                                    }
                                    completed = false;
                                }
                                state_xsink.clear();
                            } else {
                                QoreStringValueHelper str(*state_val);
                                state.assign(str->c_str(), str->size());
                                has_state = true;
                            }
                        }
                    }

                    // an extra pollable object that the I/O thread cannot read ends the operation here, where the
                    // exception is the step's (see qore_extra_poll_entries_check())
                    if (new_poll_info && !ex_hash) {
                        ExceptionSink check_xsink;
                        if (qore_extra_poll_entries_check(new_poll_info, &check_xsink)) {
                            QoreException* ex_obj = qore_exception_sink_ops(check_xsink).getException();
                            if (ex_obj) {
                                // also kept for the receivers that see it otherwise (qore#9181)
                                ex_hash = async_io_step_exception(*ex_obj, async_item.receiver_view,
                                    true, async_item.pgm,
                                    async_item.sandbox_ctx, op_ex);
                            }
                            check_xsink.clear();
                            new_poll_info->deref(&work_xsink);
                            new_poll_info = nullptr;
                            completed = false;
                        }
                    }

                    // The step's reference to the operation is released before the step's result goes back to the
                    // I/O thread, which can deliver the operation's result as soon as it has it: a thread that
                    // receives the result and flushes the callbacks does not wait for continuePoll() items
                    // (waitForIdle()), so a reference released after this could still be held when that thread
                    // checks that the operation is gone.  While the operation is in the controller's cache, the
                    // controller holds a reference too, so this is not the last one; if a cancellation has removed
                    // it, the destructor runs here, as it would below: in the item's Program, with the delegation,
                    // and as a callback worker (see waitForOwnerIdle()).  The cancellation of the item ends first,
                    // as it does before the releases below.
                    end_thread_cancellation();
                    step_class_name = async_item.spop_obj->getClassName();
                    async_item.spop_obj->deref(xsink);
                    async_item.spop_obj = nullptr;
                    // the release can run a destructor that forks
                    if (forked_here()) {
                        return;
                    }

#ifdef DEBUG
                    // taken before the result is sent, so that a thread that receives the operation's result sees
                    // that it was taken
                    const bool dbg_pause = AsyncIoControllerPriv::dbgTakeDeliveryPause(
                        AsyncIoControllerPriv::DBG_PAUSE_STEP_RESULT);
#endif
                    // Send result back to the I/O thread
                    async_item.controller->enqueueContinuePollResult(
                        async_item.key, async_item.op_id, async_item.thread_idx, new_poll_info, ex_hash,
                        completed ? AsyncIoStepEnd::Completed : AsyncIoStepEnd::Pending, has_state ? &state : nullptr,
                        std::move(op_ex), async_item.sandbox_ctx);
#ifdef DEBUG
                    if (dbg_pause) {
                        AsyncIoControllerPriv::dbgWaitAfterDelivery(AsyncIoControllerPriv::DBG_PAUSE_STEP_RESULT);
                    }
#endif
                    async_item.controller->deref(&work_xsink);
                    async_item.controller = nullptr;
                    break;
                }
                case DT_STREAM_DATA_NOTIFY: {
                    method_name = "onStreamData";
                    if (async_item.spop_obj->isCurrent()) {
                        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                        args->push(new QoreStringNode(async_item.stream_key), xsink);
                        ValueHolder rv(async_item.spop_obj->evalMethod("onStreamData", *args,
                            &work_xsink), &work_xsink);
                    }
                    break;
                }
                case DT_STREAM_SEND_RESULT_NOTIFY: {
                    method_name = "onStreamSendResult";
                    if (async_item.spop_obj->isCurrent()) {
#ifdef DEBUG
                        if (qore_dbg_callback_before_call_hold_armed.load(std::memory_order_relaxed)) {
                            qore_dbg_http_hold(QoreDbgHttpHoldPoint::SendResultBeforeCall, async_item.spop_obj);
                        }
#endif
                        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                        args->push(new QoreStringNode(async_item.stream_key), xsink);
                        args->push(async_item.sent, xsink);
                        ValueHolder rv(async_item.spop_obj->evalMethod("onStreamSendResult", *args,
                            &work_xsink), &work_xsink);
                    }
                    break;
                }
                case DT_POLL_COMPLETE_NOTIFY: {
                    method_name = "onPollComplete";
                    if (async_item.spop_obj->isCurrent()) {
                        ValueHolder rv(async_item.spop_obj->evalMethod("onPollComplete", nullptr,
                            &work_xsink), &work_xsink);
                    }
                    break;
                }
                case DT_RELEASE:
                    // nothing to call; the references are released below
                    break;
                case DT_NATIVE_TASK: {
                    method_name = "nativeTask";
                    AsyncIoNativeTask* task = async_item.native_task;
                    // the task has run once it is detached here; the cleanup below discards only a task that
                    // was never run
                    async_item.native_task = nullptr;
                    task->run(&work_xsink);
                    delete task;
                    break;
                }
            }
            if (forked_here()) {
                return;
            }
        }

        // the dispatched work item has finished: end any cancellation aimed at it before the
        // derefs below run their destructors, and so that the request cannot carry over to the
        // next, unrelated work item on this worker
        end_thread_cancellation();

        // a callback whose only failure is that it was refused entry into the Program of a module, which the module
        // cleanup at the end of the process closes to the threads other than its own before it deletes the modules, is
        // not reported, at any depth: the item's own Program (an operation that a module's code submitted, whose step
        // completes while the modules are deleted), the Program of the class of the method that it calls (an HTTP
        // client operation of a connection manager whose object belongs to its client's Program), or the Program of a
        // timer's callback; the code of the closed Program does not run.  The use of an object that was deleted,
        // beside a refusal, is not reported either, as the objects of the modules are deleted at the same time.  Any
        // other exception is reported (one that a callback raised after it caught the refusal, for example).  A step
        // (continuePoll()) gives the refusal as the operation's error, as before (qore#6685)
        if (work_xsink && qore_module_entry_refusals() != module_entry_refusals
                && qore_module_entry_refusals_only(&work_xsink)) {
            work_xsink.clear();
        }
        // A fire-and-forget callback to a poll operation whose object was deleted concurrently (between the
        // isCurrent() check and evalMethod(), or during the callback itself) is dropped quietly when every exception
        // in work_xsink is OBJECT-ALREADY-DELETED raised by the runtime for async_item.spop_obj itself.  Every
        // other exception — including OBJECT-ALREADY-DELETED for a different object or a manual throw — is still
        // reported (qore#9112).
        if (work_xsink && async_item.spop_obj
                && (async_item.type == DT_ABORT || async_item.type == DT_ON_COMPLETE
                    || async_item.type == DT_STREAM_DATA_NOTIFY
                    || async_item.type == DT_STREAM_SEND_RESULT_NOTIFY
                    || async_item.type == DT_POLL_COMPLETE_NOTIFY)
                && qore_es_private::isDeletedObjectExceptionOnly(&work_xsink, async_item.spop_obj)
                && !async_item.spop_obj->isCurrent()) {
            work_xsink.clear();
        }
        // the same for the release of the item's references below, which can run the destructor of an object of a
        // module's class
        const uint64_t cleanup_module_entry_refusals = qore_module_entry_refusals();

        if (work_xsink) {
            const char* type_name = getDispatchTypeName(async_item.type);
            const char* class_name = async_item.spop_obj ? async_item.spop_obj->getClassName()
                : (!step_class_name.empty() ? step_class_name.c_str() : "null");
            const char* owner = async_item.owner.empty() ? "-" : async_item.owner.c_str();
            const char* key = async_item.key.empty() ? "-" : async_item.key.c_str();
            const char* stream_key = async_item.stream_key.empty() ? "-" : async_item.stream_key.c_str();
            // the exception of code that is sandboxed or acts for sandboxed code is logged marked; the text of the
            // exception and the names that the submitter chose are escaped, so that the line stays one line
            // (qore#7139); the report on stderr is marked as well (see ExceptionSink::handleExceptions())
            QoreString mark, err_text, desc_text, class_text, owner_text, key_text, stream_key_text;
            qore_log_exception_text(work_xsink, mark, err_text, desc_text);
            qore_append_escaped_report_text(class_text, class_name);
            qore_append_escaped_report_text(owner_text, owner);
            qore_append_escaped_report_text(key_text, key);
            qore_append_escaped_report_text(stream_key_text, stream_key);
            class_name = class_text.c_str();
            owner = owner_text.c_str();
            key = key_text.c_str();
            stream_key = stream_key_text.c_str();
            // the exception is logged at the error level; without a logger it is reported on stderr as an unhandled
            // exception, as one raised by a task (submitTask()) or a background thread is, after a line that names
            // the work item, so that the failure of a callback is never silent; a logger that raises an exception
            // itself has both exceptions reported on stderr (qore#6275)
            ExceptionSink logger_xsink;
            bool logged = ctrl && ctrl->logWithSink(&logger_xsink, QORE_LOG_LEVEL_ERROR,
                "%sQoreCallDispatcher::workerLoop() %s exception: %s: %s "
                "(type=%s class=%s owner=%s key=%s stream_key=%s)",
                mark.c_str(),
                method_name ? method_name : "unknown",
                err_text.c_str(),
                desc_text.c_str(),
                type_name, class_name, owner, key, stream_key);
            if (logged && !logger_xsink) {
                work_xsink.clear();
            } else {
                // a callback that called thread_exit leaves no exception, and nothing is reported for it
                if (work_xsink.isException()) {
                    printe("%sunhandled exception in an AsyncIoController %s (type=%s class=%s owner=%s key=%s "
                    "stream_key=%s)%s:\n", mark.c_str(), method_name ? method_name : "unknown", type_name,
                        class_name, owner, key, stream_key, logged ? ", which the logger could not log" : "");
                }
                work_xsink.handleExceptions();
                if (logger_xsink) {
                    printe("exception raised by the logger while logging the exception of the AsyncIoController "
                        "%s:\n", method_name ? method_name : "unknown");
                    logger_xsink.handleExceptions();
                }
            }
        }

        // NOTE: on_callback_worker is true here too (see cb_worker_guard), so a re-entrant flushCallbacksByOwner() from
        // a destructor fired during a deref below is recognised as running on a callback worker and returns immediately
        // rather than blocking.

        // Drop per-owner tracking for this work item BEFORE derefing any
        // referenced objects.  spop_obj holds a back-chain to the owner (e.g.
        // HttpClientPollOperation → HttpClientConnection → HttpClientConnectionManager),
        // so its final deref can run the owner's destructor → closeAll() →
        // flushCallbacksByOwner(owner), which waits for active_per_owner[owner]
        // to reach zero.  If the worker's own count were still present, the
        // worker would wait for itself and deadlock.  Mirrors the per-program
        // ordering fix below.
        // the logger, which runs Qore code, can fork too (qore#7579)
        if (forked_here()) {
            return;
        }
        if (!async_item.owner.empty()) {
            AutoLocker al(m);
            decOwnerActiveLocked(async_item.owner);
            // the count of the owner of the item's application, for the same reason (qore#6750)
            if (owner_app_counted) {
                if (--owner_app_it->second <= 0) {
                    active_per_owner_app.erase(owner_app_it);
                    owner_idle_cond.broadcast();
                }
                owner_app_counted = false;
            }
            // the callback itself still counts for the owner (owner_entry), until the references have been released
            counted_callback_item = false;
            async_item.owner.clear();  // make the post-deref decrement a no-op
        }

        if (async_item.native_task) {
            // the item was skipped because its program or owner is shutting down
            async_item.native_task->discard(xsink);
            delete async_item.native_task;
            async_item.native_task = nullptr;
        }
#ifdef DEBUG
        // Keep pending-release tokens alive until after clear_all_program_thread_local_data() so
        // dbg_async_io_wait_releases() and dbg_async_io_wait_sync_releases() do not return while this worker still
        // holds thread-local values created by release destructors (qore#10250)
        std::shared_ptr<void> dbg_release_pending;
        std::shared_ptr<void> dbg_release_sync_pending;
#endif
        if (async_item.release) {
#ifdef DEBUG
            dbg_release_pending = std::move(async_item.release->dbg_pending);
            dbg_release_sync_pending = std::move(async_item.release->dbg_sync_pending);
#endif
            async_item.release->release(xsink);
            delete async_item.release;
            async_item.release = nullptr;
        }
        if (async_item.spop_obj) {
            async_item.spop_obj->deref(xsink);
        }
        if (async_item.result) {
            async_item.result->deref(xsink);
        }
        // the exception kept for onComplete() (or for a discarded item's), whose values can have destructors, is
        // released here, in the Program and before the thread's local data is cleared (qore#9181)
        async_io_release_exception(async_item.op_ex, xsink);
        if (async_item.callback) {
            async_item.callback->deref(xsink);
        }
        // in the context of the code that added the timer for the host's timer callback (qore#7010)
        aio_release_item_args(async_item.args, async_item.release_ctx, xsink);

        // Clear all thread-local data (program tld hash + thread_local vars + thread
        // resources) to prevent data from leaking between unrelated tasks on the same
        // worker thread.  This is the async I/O equivalent of the HTTP server's
        // clearContextInfo() call after each request.
        // NOTE: must be after all object derefs above, because destructors may run
        // Qore code that accesses thread-local data.
#ifdef DEBUG
        if (async_item.type != DT_CONTINUE_POLL && async_item.type != DT_RELEASE) {
            AsyncIoControllerPriv::dbgMaybeHoldBeforeClearTld();
        }
#endif
        clear_all_program_thread_local_data();
#ifdef DEBUG
        dbg_release_pending.reset();
        dbg_release_sync_pending.reset();
#endif
        // the releases above can run destructors that fork: the child takes neither the lock nor another item
        // (qore#7579)
        if (forked_here()) {
            return;
        }

        // Decrement per-program and per-dispatcher counters BEFORE the final
        // program deref.  If this worker is holding the last reference to
        // the Program and the deref triggers final Program destruction,
        // that destruction calls aio_program_cleanup() →
        // AsyncIoControllerPriv::cancelByProgram() → waitForProgramIdle(),
        // which blocks until active_per_program[pgm] reaches 0.  With the
        // old ordering (decrement after deref), the count still showed this
        // worker as active during the Program destructor — the worker
        // would wait for itself and deadlock.  Swapping the order keeps
        // the Program alive via async_item.pgm until after the counter
        // is decremented, so the destructor's waitForProgramIdle() sees 0
        // and returns immediately.
        {
            AutoLocker al(m);
            --active_processing;
            if (async_item.type == DT_CONTINUE_POLL) {
                --active_continue_poll;
            } else {
                counted_callback_lane = nullptr;
                counted_callback_owner = nullptr;
                if (app_counted) {
                    auto it = active_per_app.find(async_item.app_pgm_id);
                    if (it != active_per_app.end() && --it->second <= 0) {
                        active_per_app.erase(it);
                    }
                    app_counted = false;
                }
                if (owner_entry) {
                    // ownersIdleLocked() waits for the end of the callback with idle_cond
                    decOwnerCallbackLocked(owner_entry->first);
                    owner_entry = nullptr;
                }
            }
            if (async_item.pgm) {
                auto it = active_per_program.find(async_item.pgm);
                if (it != active_per_program.end()) {
                    if (--it->second <= 0) {
                        active_per_program.erase(it);
                        pgm_idle_cond.broadcast();
                    }
                }
            }
            if (!async_item.owner.empty()) {
                decOwnerActiveLocked(async_item.owner);
            }
            // Broadcast unconditionally: waitForIdle()'s predicate now
            // excludes continuePoll, so it can become satisfiable while
            // active_processing > 0 (continuePolls still in flight).  The
            // old "fully idle" gate would then never wake it.  Only
            // waitForIdle() waits on idle_cond and it re-checks under the
            // lock, so extra wakeups are harmless.
            idle_cond.broadcast();
        }

        // Drop pgm_guard before depDeref: pgm_guard's destructor calls
        // decThreadCount, which dereferences the program — and depDeref
        // below may release the last memory ref.  Order: leave program
        // context first, then release memory.
        pgm_guard.reset();

        // Release the program dependency reference last.  Object derefs
        // above may still need the program struct alive (e.g., QoreObject
        // destructors accessing program data), which is why we defer the
        // dep deref until after those are complete.
        //
        // depDeref (not deref): the worker never triggers program data
        // cleanup — only memory deallocation when the last dep ref drops.
        // This prevents the race where the worker's final strong deref
        // would call waitForTerminationAndClear on the worker thread,
        // competing with the main cleanup thread's module destruction.
        if (async_item.pgm) {
            async_item.pgm->depDeref();
        }
#ifdef DEBUG
        if (async_item.dbg_held_module_cleanup_work) {
            // the item's callbacks and the release of its references have ended
            fprintf(stderr, "held module cleanup work: an item %s and ended\n",
                (pgm_shutting_down || owner_shutting_down || async_item.type == DT_RELEASE) ? "was discarded" : "ran");
            fflush(stderr);
        }
#endif

        // The worker's ExceptionSink is long-lived (one per worker thread, cleared only when the worker
        // exits), while the derefs above can run arbitrary Qore destructors that raise into it.  An
        // exception left pending here would stay for every subsequent work item, where it is invisible and
        // can be mistaken for a failure by any helper that reports through the sink.  Report it once and
        // clear it so each work item starts from a clean sink.  A refused entry into the Program of a module while
        // the modules are deleted is not reported (see above; qore#6685)
        if (*xsink && qore_module_entry_refusals() != cleanup_module_entry_refusals
                && qore_module_entry_refusals_only(xsink)) {
            xsink->clear();
        }
        if (*xsink) {
            // the exception of a destructor that code that is sandboxed or acts for sandboxed code ran is logged
            // marked, with its text escaped (qore#7139)
            QoreString mark, err_text, desc_text;
            qore_log_exception_text(*xsink, mark, err_text, desc_text);
            // without a logger, reported on stderr as an unhandled exception, as an exception of the work item is
            ExceptionSink logger_xsink;
            bool logged = ctrl && ctrl->logWithSink(&logger_xsink, QORE_LOG_LEVEL_ERROR, "%sQoreCallDispatcher::"
                "workerLoop() discarding an exception left pending by %s cleanup: %s: %s", mark.c_str(),
                getDispatchTypeName(async_item.type), err_text.c_str(), desc_text.c_str());
            if (logged && !logger_xsink) {
                xsink->clear();
            } else {
                if (xsink->isException()) {
                    printe("%sunhandled exception in the cleanup of an AsyncIoController work item (type=%s)%s:\n",
                        mark.c_str(), getDispatchTypeName(async_item.type),
                        logged ? ", which the logger could not log" : "");
                }
                xsink->handleExceptions();
                if (logger_xsink) {
                    printe("exception raised by the logger while logging the exception of the cleanup:\n");
                    logger_xsink.handleExceptions();
                }
            }
        }

        // the exit handler of the item's Program, the release of the Program and the logger ran after the release of
        // the item's values: the next item does not find what they stored
        clear_late_thread_local_data();
        // the destructors that this runs can fork as well (qore#7579)
        if (forked_here()) {
            return;
        }
    }
}

// --- AsyncIoControllerPriv implementation ---

AsyncIoControllerPriv::IoThreadContext::~IoThreadContext() {
    assert(!tid);
    delete loop;
    if (notifier) {
        ExceptionSink xsink;
        notifier->deref(&xsink);
        xsink.clear();
    }
}

namespace {
//! parses a non-negative decimal integer that is the whole of \a str
bool cgroup_parse_int(const std::string& str, long long& val) {
    // at most 18 digits, so the value cannot overflow
    if (str.empty() || str.size() > 18) {
        return false;
    }
    long long rv = 0;
    for (char c : str) {
        if (c < '0' || c > '9') {
            return false;
        }
        rv = rv * 10 + (c - '0');
    }
    val = rv;
    return true;
}

//! splits \a str at \a sep; with \a sep ' ', any run of whitespace separates fields and no field is empty
std::vector<std::string> cgroup_split(const std::string& str, char sep) {
    std::vector<std::string> rv;
    std::string field;
    bool ws = (sep == ' ');
    for (char c : str) {
        bool is_sep = ws ? (c == ' ' || c == '\t' || c == '\n' || c == '\r') : (c == sep);
        if (is_sep) {
            if (!ws || !field.empty()) {
                rv.push_back(field);
            }
            field.clear();
        } else {
            field += c;
        }
    }
    if (!ws || !field.empty()) {
        rv.push_back(field);
    }
    return rv;
}

//! returns the number of CPUs a quota of CPU time per period allows, rounded up; -1 if the values are invalid
int cgroup_cpus(long long quota, long long period) {
    if (quota <= 0 || period <= 0) {
        return -1;
    }
    long long cpus = (quota + period - 1) / period;
    return cpus > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max() : static_cast<int>(cpus);
}

//! decodes the octal escapes (for example \\040 for a space) of a path in /proc/self/mountinfo
std::string cgroup_unescape(const std::string& str) {
    std::string rv;
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '\\' && i + 3 < str.size()
                && str[i + 1] >= '0' && str[i + 1] <= '3' && str[i + 2] >= '0' && str[i + 2] <= '7'
                && str[i + 3] >= '0' && str[i + 3] <= '7') {
            rv += static_cast<char>(((str[i + 1] - '0') << 6) | ((str[i + 2] - '0') << 3) | (str[i + 3] - '0'));
            i += 3;
        } else {
            rv += str[i];
        }
    }
    return rv;
}

//! a cgroup file system mount from /proc/self/mountinfo
struct cgroup_mount {
    //! the path in the cgroup hierarchy that is mounted
    std::string root;
    //! where it is mounted
    std::string point;
    //! "cgroup2" or "cgroup"
    std::string fstype;
    //! the super options: the controllers of a cgroup v1 hierarchy
    std::vector<std::string> options;
};

//! returns the cgroup mounts in the contents of /proc/self/mountinfo
std::vector<cgroup_mount> cgroup_mounts(const std::string& mountinfo) {
    std::vector<cgroup_mount> rv;
    for (const std::string& line : cgroup_split(mountinfo, '\n')) {
        // <id> <parent> <major:minor> <root> <mount point> <options> [<optional fields>...] - <fstype> <source>
        // <super options>
        std::vector<std::string> fields = cgroup_split(line, ' ');
        size_t sep = 0;
        while (sep < fields.size() && fields[sep] != "-") {
            ++sep;
        }
        if (sep < 6 || sep + 3 >= fields.size()) {
            continue;
        }
        const std::string& fstype = fields[sep + 1];
        if (fstype != "cgroup2" && fstype != "cgroup") {
            continue;
        }
        rv.push_back({cgroup_unescape(fields[3]), cgroup_unescape(fields[4]), fstype,
            cgroup_split(fields[sep + 3], ',')});
    }
    return rv;
}

//! returns the directories of the cgroup \a path and of its parents up to the mount point, innermost first
/** The list is empty if the cgroup is not under the root of the mount, which then shows other cgroups.
*/
std::vector<std::string> cgroup_dirs(const cgroup_mount& mount, const std::string& path) {
    std::vector<std::string> rv;
    if (path.empty() || path[0] != '/') {
        return rv;
    }
    // the cgroup's path below the mount's root
    std::string rel;
    if (mount.root == "/") {
        rel = path;
    } else if (path == mount.root) {
        rel = "/";
    } else if (path.size() > mount.root.size() && !path.compare(0, mount.root.size(), mount.root)
            && path[mount.root.size()] == '/') {
        rel = path.substr(mount.root.size());
    } else {
        return rv;
    }
    std::string point = mount.point;
    while (point.size() > 1 && point.back() == '/') {
        point.pop_back();
    }
    while (rel.size() > 1 && rel.back() == '/') {
        rel.pop_back();
    }
    while (true) {
        rv.push_back(rel == "/" ? point : (point == "/" ? rel : point + rel));
        if (rel == "/") {
            break;
        }
        size_t pos = rel.rfind('/');
        rel = pos ? rel.substr(0, pos) : std::string("/");
    }
    return rv;
}

#ifdef __linux__
//! reads a small file; returns false if it cannot be read
bool cgroup_read_file(const std::string& path, std::string& contents) {
    // never on a standard descriptor number (qore#8540)
    int fd = qore_move_internal_descriptor(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (fd < 0) {
        return false;
    }
    ON_BLOCK_EXIT(close, fd);
    contents.clear();
    char buf[4096];
    while (true) {
        ssize_t rc = read(fd, buf, sizeof(buf));
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (!rc) {
            break;
        }
        contents.append(buf, static_cast<size_t>(rc));
        // the files read here are small; a file this large is not one of them
        if (contents.size() > 4 * 1024 * 1024) {
            return false;
        }
    }
    return true;
}
#endif
}

int AsyncIoControllerPriv::parseCgroupV2CpuMax(const std::string& cpu_max) {
    std::vector<std::string> fields = cgroup_split(cpu_max, ' ');
    if (fields.size() != 2 || fields[0] == "max") {
        return -1;
    }
    long long quota, period;
    if (!cgroup_parse_int(fields[0], quota) || !cgroup_parse_int(fields[1], period)) {
        return -1;
    }
    return cgroup_cpus(quota, period);
}

int AsyncIoControllerPriv::parseCgroupV1CpuQuota(const std::string& quota, const std::string& period) {
    std::vector<std::string> q = cgroup_split(quota, ' ');
    std::vector<std::string> p = cgroup_split(period, ' ');
    // a quota of -1 sets no limit
    long long qv, pv;
    if (q.size() != 1 || p.size() != 1 || !cgroup_parse_int(q[0], qv) || !cgroup_parse_int(p[0], pv)) {
        return -1;
    }
    return cgroup_cpus(qv, pv);
}

int AsyncIoControllerPriv::getCgroupCpuLimit(const std::string& proc_cgroup, const std::string& mountinfo,
        const file_reader_t& reader) {
    std::vector<cgroup_mount> mounts = cgroup_mounts(mountinfo);
    int limit = -1;
    auto apply = [&limit](int cpus) {
        if (cpus > 0 && (limit < 0 || cpus < limit)) {
            limit = cpus;
        }
    };
    for (const std::string& line : cgroup_split(proc_cgroup, '\n')) {
        // <hierarchy id>:<controllers>:<path>; the path can contain ':'
        size_t c1 = line.find(':');
        size_t c2 = c1 == std::string::npos ? c1 : line.find(':', c1 + 1);
        if (c2 == std::string::npos) {
            continue;
        }
        std::string id = line.substr(0, c1);
        std::vector<std::string> controllers = cgroup_split(line.substr(c1 + 1, c2 - c1 - 1), ',');
        std::string path = line.substr(c2 + 1);
        bool v2 = (id == "0" && line.substr(c1 + 1, c2 - c1 - 1).empty());
        if (!v2 && std::find(controllers.begin(), controllers.end(), "cpu") == controllers.end()) {
            continue;
        }
        for (const cgroup_mount& mount : mounts) {
            if (v2) {
                if (mount.fstype != "cgroup2") {
                    continue;
                }
            } else if (mount.fstype != "cgroup"
                    || std::find(mount.options.begin(), mount.options.end(), "cpu") == mount.options.end()) {
                continue;
            }
            for (const std::string& dir : cgroup_dirs(mount, path)) {
                if (v2) {
                    std::string cpu_max;
                    if (reader(dir + "/cpu.max", cpu_max)) {
                        apply(parseCgroupV2CpuMax(cpu_max));
                    }
                } else {
                    std::string quota, period;
                    if (reader(dir + "/cpu.cfs_quota_us", quota) && reader(dir + "/cpu.cfs_period_us", period)) {
                        apply(parseCgroupV1CpuQuota(quota, period));
                    }
                }
            }
        }
    }
    return limit;
}

int AsyncIoControllerPriv::getDefaultIoThreadCount() {
    int cpus = 0;
#if defined(__linux__) && defined(CPU_COUNT)
    // the CPUs this process may run on: a taskset or cpuset limit counts, not only the CPUs of the host
    cpu_set_t set;
    CPU_ZERO(&set);
    if (!sched_getaffinity(0, sizeof(set), &set)) {
        cpus = CPU_COUNT(&set);
    }
#endif
    if (cpus <= 0) {
        cpus = (int)std::thread::hardware_concurrency();
    }
#ifdef __linux__
    // the CPU time the process's cgroups allow: a container started with a CPU limit (for example "--cpus=2")
    // keeps the host's CPUs in its affinity mask but cannot use more CPU time than its quota
    {
        std::string proc_cgroup, mountinfo;
        if (cgroup_read_file("/proc/self/cgroup", proc_cgroup)
                && cgroup_read_file("/proc/self/mountinfo", mountinfo)) {
            int limit = getCgroupCpuLimit(proc_cgroup, mountinfo, cgroup_read_file);
            if (limit > 0 && (cpus <= 0 || limit < cpus)) {
                cpus = limit;
            }
        }
    }
#endif
    if (cpus <= 0) {
        return 1;
    }
    return std::min(cpus, DEFAULT_MAX_IO_THREADS);
}

AsyncIoControllerPriv::AsyncIoControllerPriv(bool autostop, ExceptionSink* xsink)
    : num_io_threads(getDefaultIoThreadCount()), autostop_flag(autostop), shutting_down(false),
      io_waiting(false), ready_flag(false),
      submit_seq(0),
      logger(nullptr), timer_callback(nullptr) {
    // The QORE_IO_THREADS environment variable sets any positive I/O thread count
    QoreEnvironmentValue env_threads_holder("QORE_IO_THREADS");
    const char* env_threads = env_threads_holder.c_str();
    if (env_threads) {
        int n = atoi(env_threads);
        if (n > 0) {
            num_io_threads = n;
        }
    }

    // Initialize I/O thread contexts
    io_threads.reserve(num_io_threads);
    for (int i = 0; i < num_io_threads; ++i) {
        {
            // the command queue's placeholder is not work of the module cleanup
            IoCommandPlaceholderHelper placeholder;
            io_threads.push_back(std::make_unique<IoThreadContext>());
        }
        auto& t = *io_threads.back();
        t.thread_idx = i;
        t.cache.setRegistry(&key_registry);
        t.loop = new QoreEventLoop(xsink);
        if (*xsink) {
            return;
        }
        t.notifier = new QoreEventNotifier(xsink);
        if (*xsink) {
            return;
        }
    }
}

int AsyncIoControllerPriv::checkForked(const char* method, ExceptionSink* xsink) const {
    if (!forked()) {
        return 0;
    }
    xsink->raiseException("ASYNC-IO-ERROR", "AsyncIoController::%s(): the controller was created before this process "
        "was created with fork(); its I/O threads do not exist in this process", method);
    return -1;
}

AsyncIoControllerPriv::~AsyncIoControllerPriv() {
    // not reached in a forked child: deref() does not free a controller of the parent
    assert(!forked());
    // no retry of a callback worker start uses the controller any more (qore#7834); without the lock, as the retry
    // takes it
    aio_unregister_worker_start_wanted(this);
    {
        AutoLocker al(m);
        // Broadcast+drop-map-ref for every pending cancel wait; each entry's
        // remaining refs (held by active waiters) will be dropped by those
        // waiters as they exit waitCancel().
        for (auto& [key, cc] : cancel_cond_map) {
            cc->cond.broadcast();
            if (--cc->refs == 0) {
                delete cc;
            }
        }
        cancel_cond_map.clear();
    }
}

void AsyncIoControllerPriv::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        releaseLast(xsink);
    }
}

void AsyncIoControllerPriv::derefNoThrow() noexcept {
    if (!ROdereference()) {
        return;
    }
    try {
        ExceptionSink xsink;
        releaseLast(&xsink);
        xsink.clear();
    } catch (...) {
        // no memory at the end of the controller: what is left of it is not freed
    }
}

void AsyncIoControllerPriv::releaseLast(ExceptionSink* xsink) {
    if (forked()) {
        // the controller of the parent cannot be stopped or freed in a child created with fork(): its threads do
        // not exist, its locks can be held by them, and its conditions still count their waiters
        return;
    }
    stop(xsink);
    stopThreadPool(xsink);
    {
        QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
        if (cd) {
            cd->stop(xsink);
            delete cd;
            call_dispatcher.store(nullptr, std::memory_order_release);
        }
    }
    if (logger) {
        QoreLoggerBridge* old_logger = logger;
        {
            AutoLocker al(m);
            logger = nullptr;
            qore_async_io_note_logger_change(old_logger, nullptr);
        }
        old_logger->deref(xsink);
    }
    if (timer_callback) {
        timer_callback->deref(xsink);
        timer_callback = nullptr;
    }
    // released with the callback (qore#6208)
    timer_callback_po.reset();
    for (auto& [id, tinfo] : timer_info_map) {
        tinfo.udata.discard(xsink);
        tinfo.cancel_cb.discard(xsink);
    }
    timer_info_map.clear();
    dispatched_timers.clear();
    delete this;
}

int AsyncIoControllerPriv::submitTask(ResolvedCallReferenceNode* task, ResolvedCallReferenceNode* cancel,
        ExceptionSink* xsink) {
    // the references that this method takes over are released if the task is not submitted
    ReferenceHolder<ResolvedCallReferenceNode> task_holder(task, xsink);
    ReferenceHolder<ResolvedCallReferenceNode> cancel_holder(cancel, xsink);
    if (checkForked("submitTask", xsink)) {
        return -1;
    }
    // the task captures the sandbox of the calling code, which the place of the task is taken from; a task that the
    // module cleanup or its work submits is waited for by the cleanup (qore#7027).  The task takes over the references
    ThreadTaskHolder holder(new ThreadTask(*task_holder, *cancel_holder, true), xsink);
    task_holder.release();
    cancel_holder.release();
    // the place of the task among those of its sandbox, which the limit of the sandbox can refuse
    holder.get()->setQueueSlot(QoreAsyncQueueSlot::take(holder.get()->sandboxContext(), QAQK_TASK, "submitTask",
        nullptr, xsink));
    if (*xsink) {
        // as for the refusal at the end of the process: the owner of the task is told with the cancel callback, so
        // that it can balance a count of its tasks (qore#7116)
        if (cancel) {
            ExceptionSink cancel_xsink;
            cancel->execValue(nullptr, &cancel_xsink).discard(&cancel_xsink);
            xsink->assimilate(cancel_xsink);
        }
        return -1;
    }
    ThreadPool* tp;
    {
        AutoLocker al(pool_mutex);
        if (pool_stopped) {
            xsink->raiseException("ASYNC-IO-ERROR", "cannot submit task: controller thread pool has been stopped");
            return -1;
        }
        if (!thread_pool) {
            int max_workers;
            {
                AutoLocker al(m);
                max_workers = max_callback_workers;
            }
            if (max_workers <= 0) {
                max_workers = get_default_callback_worker_cap();
            }
            thread_pool = new ThreadPool(xsink, max_workers, 0, std::min(max_workers, 8), 5000);
            if (*xsink) {
                delete thread_pool;
                thread_pool = nullptr;
                return -1;
            }
            thread_pool->setIoTaskPool(hasServiceThreads());
        }
        tp = thread_pool;
    }
    // Safe to use tp outside the lock: stopThreadPool() is only called from deref() when
    // ROdereference() returns true (last reference), so no concurrent submitTask() is possible
    return tp->submit(holder, xsink);
}

void AsyncIoControllerPriv::stopThreadPool(ExceptionSink* xsink) {
    ThreadPool* tp = nullptr;
    {
        AutoLocker al(pool_mutex);
        pool_stopped = true;
        tp = thread_pool;
        thread_pool = nullptr;
    }
    if (tp) {
        tp->stopWait(xsink);
        tp->deref(xsink);
    }
}

bool AsyncIoControllerPriv::callerGetsSettingsOnly() {
    QoreThreadVisibility vis;
    ExceptionSink xsink;
    // fails closed: code whose view cannot be determined for lack of memory gets the settings only
    if (qore_get_thread_visibility(vis, &xsink)) {
        xsink.clear();
        return true;
    }
    return vis.restricted;
}

void AsyncIoControllerPriv::flushCallbacks(const std::unordered_set<std::string>* governed_owners) {
    if (forked()) {
        return;
    }
    // sandboxed code waits only for the callbacks of its own application's operations (qore#6750)
    bool none = false;
    AioAppRestriction restrict_app = cancelRestriction(none);
    if (none) {
        return;
    }
    // Take a reference on the controller so the dispatcher can't be
    // deleted (via deref → stop → delete) while we're waiting on it
    ref();
    QoreCallDispatcher* cd = nullptr;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (cd) {
        if (restrict_app.restricted) {
            cd->waitForAppIdle(restrict_app.app_id);
        } else {
            cd->waitForIdle(governed_owners);
        }
    }
    ExceptionSink xsink;
    deref(&xsink);
}

void AsyncIoControllerPriv::flushHostCallbacks(const QoreListNode* owners, ExceptionSink* xsink) {
    std::unordered_set<std::string> owner_set;
    if (owners) {
        ConstListIterator i(owners);
        while (i.next()) {
            if (!(i.index() % 100) && qore_check_cancel(xsink, "flushing async I/O callbacks")) {
                return;
            }
            // the operations without an owner have none in common
            QoreCheckedValueHolder holder(xsink);
            const QoreStringNode* owner = holder.resolve<const QoreStringNode>(i.getValue(), "ASYNC-IO-ERROR",
                "the owner in element %zu", i.index());
            if (!owner) {
                return;
            }
            if (!owner->empty()) {
                owner_set.insert(std::string(owner->c_str()));
            }
        }
    }
    flushCallbacks(&owner_set);
}

bool AsyncIoControllerPriv::inCallback() const {
    // the lane that the thread works for, if any, is set and cleared by the thread itself, and exists as long as its
    // workers run; the controller's dispatcher is only compared, never dereferenced
    const QoreCallDispatchLane* own = counted_callback_lane;
    return own && own->isLaneOf(call_dispatcher.load(std::memory_order_acquire));
}

bool AsyncIoControllerPriv::onCallbackWorker() {
    return on_callback_worker;
}

bool AsyncIoControllerPriv::onTaskWorker() {
    return ThreadPoolThread::onIoTaskWorker();
}

QoreValue AsyncIoControllerPriv::waitOutsideCallback(int flusher_tid, const ResolvedCallReferenceNode* code,
        const QoreListNode* args, ExceptionSink* xsink) {
    // the dispatcher lane of the callback that the thread runs, if it is this controller's: it cannot be deleted while
    // the worker that runs the callback runs.  No wait is registered outside a callback, in a forked child (whose
    // dispatcher state belongs to the parent), for the calling thread itself (its flushes do not wait for its own
    // callback), or when an enclosing call registered one for the same thread
    QoreCallDispatchLane* lane = nullptr;
    if (flusher_tid > 0 && flusher_tid != q_gettid() && !forked() && inCallback()) {
        lane = counted_callback_lane;
        for (const auto& i : outside_wait_stack) {
            if (i->flusher_tid == flusher_tid) {
                lane = nullptr;
                break;
            }
        }
    }
    // the wait ends on every exit, also when the code raises an exception (it is held in xsink) or when a C++
    // exception passes through; not in a child that the code forked, as the lock and the list are the parent's
    class OutsideCallbackHelper {
    public:
        OutsideCallbackHelper(QoreCallDispatchLane* lane, int flusher_tid) : lane(lane) {
            if (lane) {
                std::string owner;
                if (counted_callback_owner) {
                    owner = *counted_callback_owner;
                }
                // reserved first, so that a failed allocation leaves nothing registered
                outside_wait_stack.reserve(outside_wait_stack.size() + 1);
                i = lane->beginOutsideCallback(flusher_tid, owner, counted_callback_item);
                outside_wait_stack.push_back(i);
            }
        }

        ~OutsideCallbackHelper() {
            if (lane) {
                outside_wait_stack.pop_back();
                if (fork_gen == qore_fork_get_generation()) {
                    lane->endOutsideCallback(i);
                }
            }
        }

        OutsideCallbackHelper(const OutsideCallbackHelper&) = delete;
        OutsideCallbackHelper& operator=(const OutsideCallbackHelper&) = delete;

    private:
        QoreCallDispatchLane* lane;
        QoreCallDispatchLane::OutsideWaitIterator i;
        const unsigned fork_gen = qore_fork_get_generation();
    } helper(lane, flusher_tid);
    return code->invoke(args, xsink);
}

void AsyncIoControllerPriv::flushCallbacksByOwner(const std::string& owner) {
    if (forked()) {
        return;
    }
    if (owner.empty()) {
        return;
    }
    // sandboxed code flushes only the callbacks of its own application's operations (qore#7010)
    bool none = false;
    AioAppRestriction restrict_app = cancelRestriction(none);
    if (none) {
        return;
    }
    // Ref the controller for the duration of the wait — same rationale as
    // flushCallbacks() above.
    ref();
    QoreCallDispatcher* cd = nullptr;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (cd) {
        // Mark the owner so any callback still to be picked up by a worker
        // (including ones dispatched between now and our wait) is silently
        // discarded — we cannot safely let owner-scoped user code run past
        // this barrier.  Wait for the per-owner count to drain, then clear
        // the mark so a later unrelated submit reusing the owner string
        // (possible after the caller rebuilds state) is not affected.
        cd->markOwnerShuttingDown(owner, restrict_app);
        // sandboxed code waits only for the callbacks of its own application's operations of the owner, not for those
        // of other code with the owner, so that the wait tells it nothing about their work (qore#6750)
        if (restrict_app.restricted) {
            cd->waitForOwnerAppIdle(owner, restrict_app.app_id);
        } else {
            cd->waitForOwnerIdle(owner);
        }
        cd->clearOwnerShuttingDown(owner, restrict_app);
    }
    ExceptionSink xsink;
    deref(&xsink);
}

// --- Public API ---

QoreObject* AsyncIoControllerPriv::submit(QoreObject* self, QoreHashNode* info, bool replace,
        ExceptionSink* xsink, int* thread_idx, SyncExecCancel* exec_cancel,
        std::shared_ptr<AsyncIoSyncRelease> sync_release) {
    // Callers transfer ownership of `info`; hold it here so it is deref'd on
    // any return path.  Otherwise the submission hash (spop ref, owner
    // string, sock ref, etc.) leaks for every FTP connect/command and every
    // SocketPollOperation submission.  The Qore-language entry point
    // (QC_AsyncIoController.qpp AsyncIoController::submit) calls info->ref()
    // before invoking this method to satisfy the transfer contract.
    ReferenceHolder<QoreHashNode> info_holder(info, xsink);
    if (checkForked("submit", xsink)) {
        return nullptr;
    }
    // Extract fields from info hash
    QoreValue v = info->getKeyValue("sock");
    QoreObject* sock_obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!sock_obj) {
        xsink->raiseException("ASYNC-IO-ERROR", "missing 'sock' field in SocketPollOperationInfo");
        return nullptr;
    }

    AbstractPollableIoObjectBase* sock = static_cast<AbstractPollableIoObjectBase*>(
        sock_obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, xsink));
    if (!sock) {
        if (!*xsink) {
            xsink->raiseException("ASYNC-IO-ERROR",
                "invalid pollable I/O object in 'sock' field; got instance of '%s'",
                sock_obj->getClassName());
        }
        return nullptr;
    }
    ReferenceHolder<AbstractPollableIoObjectBase> sock_holder(sock, xsink);
    // the connection socket of a server is refused to sandboxed code (qore#7338)
    if (qore_pollable_server_guard(sock_obj, sock, xsink)) {
        return nullptr;
    }

    v = info->getKeyValue("spop");
    QoreObject* spop_obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!spop_obj) {
        xsink->raiseException("ASYNC-IO-ERROR", "missing 'spop' field in SocketPollOperationInfo");
        return nullptr;
    }

    // the sandbox of the code that submits the operation governs its steps on callback workers (see
    // AsyncIoSandboxContext)
    // a short name is held in the value itself (issue #7038)
    const QoreStringDataHelper owner_name(info->getKeyValue("owner"));
    AsyncIoSandboxContext sandbox_ctx = capture_async_io_sandbox_context(owner_name.c_str());
    // an access that is refused to an operation that no sandbox governs counts for this thread as well (qore#10461)
    std::shared_ptr<QoreAccessRefusalCounts> access_refusals;
    if (!sandbox_ctx || !sandbox_ctx->access_refusals) {
        access_refusals = qore_get_host_async_access_refusals();
    }
    // and the view of that code, which receives the exceptions of the operation (see AsyncIoReceiverView): it is
    // submitted only with it (fails closed)
    AsyncIoReceiverView receiver_view;
    try {
        receiver_view = capture_async_io_receiver_view();
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "AsyncIoController::submit()");
        return nullptr;
    }

    // Detect Qore-language method overrides — if present, dispatch to worker thread
    const QoreClass* spop_cls = spop_obj->getClass();
    const QoreMethod* abort_meth = spop_cls->findMethod("abort");
    bool has_qore_abort = abort_meth && !abort_meth->isBuiltin();
    const QoreMethod* on_complete_meth = spop_cls->findMethod("onComplete");
    // Detect onComplete overrides: either Qore-language (!isBuiltin) or C++
    // (DelegatingPollOperation) — any class other than AbstractPollOperation itself
    bool has_qore_on_complete = on_complete_meth
        && on_complete_meth->getClass()->getID() != CID_ABSTRACTPOLLOPERATION;
    // Allow callers to force onComplete dispatch via "has_on_complete" flag
    // in the submit info hash — works around C++/Qore multiple inheritance
    // where findMethod may return the base no-op from the wrong parent
    if (!has_qore_on_complete) {
        v = info->getKeyValue("has_on_complete");
        bool flag_val = v.getAsBool();
        ASYNC_IO_TRACE("submit: has_on_complete flag=%d (type=%d, node=%p) auto=%d class=%s keys=%d\n",
            (int)flag_val, v.getType(), v.getInternalNode(), (int)has_qore_on_complete,
            spop_cls->getName(), (int)info->size());
        if (flag_val) {
            has_qore_on_complete = true;
        }
    }

    // Get C++ poll operation for direct continuePoll() calls (bypasses evalMethod overhead).
    // Only attempt getReferencedPrivateData if the class actually inherits the C++ base;
    // Qore-language poll operation classes don't have C++ private data and would throw.
    SocketPollOperationBase* spop_base = nullptr;
    if (spop_cls->getClass(CID_SOCKETPOLLOPERATIONBASE)) {
        spop_base = static_cast<SocketPollOperationBase*>(
            spop_obj->getReferencedPrivateData(CID_SOCKETPOLLOPERATIONBASE, xsink));
        if (*xsink) {
            return nullptr;
        }
    }
    // spop_base is nullptr for Qore-language poll operations;
    // in that case continuePoll() is called via evalMethod on the I/O thread
    ReferenceHolder<SocketPollOperationBase> spop_base_holder(spop_base, xsink);
    // an operation without a C++ poll operation is registered by its object, so that the deletion of the object
    // cancels it (qore#6531); the registration passes to the cache entry or the submit command, or ends here
    struct QopRegistration {
        const QoreObject* obj = nullptr;
        uint64_t gen = 0;
        ~QopRegistration() {
            if (obj) {
                AsyncIoControllerPriv::unregisterQoreOp(obj, gen);
            }
        }
    } qop_reg;
    if (!spop_base) {
        qop_reg.gen = registerQoreOp(spop_obj);
        qop_reg.obj = spop_obj;
    }

    v = info->getKeyValue("owner");
    std::string owner;
    if (v.getType() == NT_STRING) {
        QoreStringValueHelper str(v);
        owner = str->c_str();
    }
    if (owner.empty()) {
        xsink->raiseException("ASYNC-IO-ERROR", "missing 'owner' field in SocketPollOperationInfo; "
            "required for proper shutdown via cancelByOwner()");
        return nullptr;
    }

    // Get the key: custom key or socket unique hash
    v = info->getKeyValue("key");
    std::string uh;
    if (v.getType() == NT_STRING) {
        QoreStringValueHelper str(v);
        if (str->size()) {
            uh = str->c_str();
        } else {
            uh = getSocketHash(sock);
        }
    } else {
        uh = getSocketHash(sock);
    }
    // recorded before the operation is queued, where an allocation can fail
    if (exec_cancel) {
        exec_cancel->setKey(uh);
    }

    // Route key: that of the socket (see getRouteKey()), so that every operation on one socket - whatever its cache
    // key - runs on the same I/O thread, as it would with a single I/O thread: a socket, its TLS state and its
    // HTTP/2 or QUIC session must only ever be used by one I/O thread, and wakes for the socket are routed to that
    // thread.  Routing by the cache key would put a connection's long-lived operation and the short operations that
    // synchronous Socket calls run on the I/O thread (keyed per call) on different threads.  The thread_key of the
    // submission info is ignored for the same reason: an operation routed by it could run on another thread than the
    // other operations on its socket.  Hashed once here: the key belongs to the socket, which the I/O thread can
    // release as soon as the operation has been handed over.
    size_t route_hash = std::hash<std::string>{}(getRouteKey(sock));

    // Get timeout
    v = info->getKeyValue("to");
    int64 timeout_us = DEFAULT_IO_TIMEOUT_US;
    if (v.getType() == NT_DATE) {
        // saturated: a duration out of the range of an int64 of microseconds was undefined (qore#6212)
        timeout_us = q_float_to_int64(v.get<const DateTimeNode>()->getRelativeSecondsDouble() * 1000000.0);
    } else if (v.getType() == NT_INT) {
        // timeout in milliseconds; saturated, as an overflow of the product was undefined (qore#6212)
        int64 ms = v.getAsBigInt();
        if (__builtin_mul_overflow(ms, static_cast<int64>(1000), &timeout_us)) {
            timeout_us = ms > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
        }
    }
    // an operation that the module cleanup or its work submits (a destructor that closes a connection or flushes a
    // log at the end of the process) is waited for by the cleanup until its deadline, whatever the operation's own
    // timeout; then it is canceled (see qore_module_cleanup_drain_work()); after the deadline, it is canceled when
    // an I/O thread admits it if work that the cleanup handed over submitted it, and else when the cleanup waits
    // for its work (qore#7027)
    // submitted by work that the cleanup handed over, not by the cleanup itself (see
    // cancelAdmittedAfterModuleCleanupDeadline())
    const bool module_cleanup_handed_over = async_io_module_cleanup_delegate(sandbox_ctx)
        && qore_module_cleanup_handed_over_work();
    if (async_io_module_cleanup_uncounted(sandbox_ctx) && !qore_module_cleanup_deadline_passed()) {
        try {
            sandbox_ctx = std::make_shared<const QoreSandboxContext>(sandbox_ctx.get(),
                QoreSandboxContext::ModuleCleanupWork::Submitted);
        } catch (std::bad_alloc&) {
            // the operation keeps its context and is canceled for the cleanup
        }
    }

    // RAII cleanup for refcounted resources acquired below.
    // Pointers are nulled as ownership transfers to PollInfo or the caller.
    struct SubmitResources {
        Queue* result_queue;
        QoreObject* result_queue_obj;
        Queue* state_queue;
        QoreObject* state_queue_obj;
        QoreHashNode* other_hash;
        QoreHashNode* poll_info_hash;
        QoreObject* new_queue_obj;
        ExceptionSink* xsink;

        ~SubmitResources() {
            if (result_queue) { result_queue->deref(xsink); }
            if (result_queue_obj) { result_queue_obj->deref(xsink); }
            if (state_queue) { state_queue->deref(xsink); }
            if (state_queue_obj) { state_queue_obj->deref(xsink); }
            if (other_hash) { other_hash->deref(xsink); }
            if (poll_info_hash) { poll_info_hash->deref(xsink); }
            if (new_queue_obj) { new_queue_obj->deref(xsink); }
        }
    } res{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, xsink};

    // Get result queue
    v = info->getKeyValue("resultQueue");
    QoreObject* result_queue_obj = nullptr;
    if (v.getType() == NT_OBJECT) {
        QoreObject* qobj = v.get<QoreObject>();
        res.result_queue = static_cast<Queue*>(qobj->getReferencedPrivateData(CID_QUEUE, xsink));
        if (*xsink) {
            return nullptr;
        }
        if (res.result_queue) {
            result_queue_obj = qobj;
            // results are pushed with the Queue's object; see deliverResult()
            res.result_queue_obj = qobj;
            qobj->ref();
        }
    }
    // the I/O thread never waits for room in a queue
    if (res.result_queue && res.result_queue->getMax() != -1) {
        xsink->raiseException("ASYNC-IO-ERROR", "the resultQueue of an operation must not have a maximum size; "
            "got a Queue with a maximum size of " QLLD, static_cast<int64>(res.result_queue->getMax()));
        return nullptr;
    }

    // Get the state event queue and the states to report; see noteOperationState()
    v = info->getKeyValue("stateQueue");
    if (v.getType() == NT_OBJECT) {
        QoreObject* qobj = v.get<QoreObject>();
        res.state_queue = static_cast<Queue*>(qobj->getReferencedPrivateData(CID_QUEUE, xsink));
        if (*xsink) {
            return nullptr;
        }
        // the events are pushed with the Queue's object, so that the deterministic garbage collector sees the
        // references they hold (to the operation, for one): an operation that references its own state Queue, for
        // example through a callback, can then be collected with events left in the Queue
        if (res.state_queue) {
            res.state_queue_obj = qobj;
            qobj->ref();
        }
    }
    if (res.state_queue && res.state_queue->getMax() != -1) {
        xsink->raiseException("ASYNC-IO-ERROR", "the stateQueue of an operation must not have a maximum size; "
            "got a Queue with a maximum size of " QLLD, static_cast<int64>(res.state_queue->getMax()));
        return nullptr;
    }
    std::vector<std::string> notify_states;
    v = info->getKeyValue("notifyStates");
    if (v.getType() == NT_LIST) {
        if (!res.state_queue) {
            xsink->raiseException("ASYNC-IO-ERROR", "notifyStates was given without a stateQueue to report the "
                "states on");
            return nullptr;
        }
        ConstListIterator li(v.get<const QoreListNode>());
        while (li.next()) {
            QoreStringValueHelper str(li.getValue());
            notify_states.push_back(str->c_str());
        }
    }
    if (res.state_queue && spop_base && !spop_base->needsWorkerDispatch()) {
        // the I/O thread reads the state of this operation with getStateImpl() after each step, as it runs its
        // steps; it cannot run a getState() implemented in Qore, which would also return another state
        const QoreMethod* get_state_meth = spop_cls->findMethod("getState");
        if ((get_state_meth && !get_state_meth->isBuiltin())
                || !qore_delegating_poll_op_reads_state_natively(spop_base)) {
            xsink->raiseException("ASYNC-IO-ERROR", "the getState() method of the operation (class '%s') is "
                "implemented in Qore, while its continuePoll() runs in C++ on the async I/O thread, where Qore code "
                "does not run; the operation cannot be submitted with a stateQueue", spop_cls->getName());
            return nullptr;
        }
    }

    // Get 'other' data
    v = info->getKeyValue("other");
    if (v.getType() == NT_HASH) {
        res.other_hash = v.get<QoreHashNode>();
        res.other_hash->ref();
    }

    // Get poll_info
    v = info->getKeyValue("poll_info");
    if (v.getType() == NT_HASH) {
        res.poll_info_hash = v.get<QoreHashNode>();
        res.poll_info_hash->ref();
    }

    // If no onComplete override and no shared queue, create a new result queue
    if (!has_qore_on_complete && !res.result_queue) {
        res.result_queue = new QoreObjectQueue();
        res.new_queue_obj = async_io_new_socket_poll_result_queue_object(res.result_queue);
        res.result_queue->ref();  // extra ref for PollInfo storage
        res.result_queue_obj = res.new_queue_obj;
        res.result_queue_obj->ref();
    }

    struct SocketAsyncIoOwnerGuard {
        AbstractPollableIoObjectBase* sock = nullptr;
        ExceptionSink* xsink = nullptr;
        bool active = false;

        ~SocketAsyncIoOwnerGuard() {
            if (active) {
                clear_socket_async_io_owner(sock, xsink);
            }
        }

        int start(AbstractPollableIoObjectBase* s, ExceptionSink* xs) {
            if (start_socket_async_io_owner(s, xs)) {
                return -1;
            }
            sock = s;
            xsink = xs;
            active = dynamic_cast<QoreSocketObject*>(s) != nullptr;
            return 0;
        }

        void release() {
            active = false;
        }
    } socket_async_io_guard;

    if (socket_async_io_guard.start(sock, xsink)) {
        return nullptr;
    }

    // Ensure the target I/O thread is running (rare path: first submit or
    // per-thread autostop restart).  In multi-threaded mode, threads autostop
    // independently — checking only ctx() (thread 0) misses the case where
    // the TARGET thread for this op's key has autostopped while thread 0 is
    // still alive.  startIntern() is idempotent per-thread (already-running
    // threads are skipped), so calling it when any thread is down is safe.
    IoThreadContext& target_t = getThreadForHash(route_hash);
    if (!target_t.running.load(std::memory_order_acquire)) {
        AutoLocker al(m);
        if (shutting_down) {
            xsink->raiseException("ASYNC-IO-ERROR", "controller is shutting down");
            return nullptr;
        }
        if (target_t.exiting || !target_t.tid) {
            startIntern(xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    // the application that the operation is submitted for; sandboxed code does not take the key of another
    // application's operation (qore#7010)
    bool sandboxed = qore_caller_is_sandboxed();
    qore_program_id_t app_id = callerAppId(sandboxed);

    // An operation submitted by the I/O thread it is routed to (e.g., by a poll operation's continuePoll()) goes
    // straight into that thread's cache, which only that thread may access; any other thread - including another
    // I/O thread of this or of another controller - sends a SubmitOp command
    int own_idx = ownIoThreadIndex();
    if (own_idx >= 0 && own_idx == target_t.thread_idx) {
        IoThreadContext& t = target_t;
        if (thread_idx) {
            *thread_idx = t.thread_idx;
        }
        // the replacing operation keeps the ID of the replaced one: its event loop registrations are kept for it
        uint64_t replaced_id = 0;
        // the key token of the operation of this thread that the submission replaces (qore#7624)
        uint64_t inherited_key_token = 0;
        // true if the same operation is submitted again while a step of it is in flight on a worker
        bool step_in_flight = false;
        // a wake kept for the step (see PollInfo::woken_in_flight), which the new submission takes over
        bool step_woken = false;
        auto it = t.cache.find(uh);
        if (it != t.cache.end()) {
            // a submission that does not replace is refused for every caller (qore#7108); one that replaces is refused
            // to sandboxed code for an operation that is not of its application (qore#7010), as on the worker path
            if (!replace) {
                xsink->raiseException("ASYNC-IO-ERROR",
                    "operation with key '%s' already exists; use replace=True to replace", uh.c_str());
                return nullptr;
            }
            if (submitTakesKeyOfOther(sandboxed, app_id, it->second, spop_obj)) {
                xsink->raiseException("ASYNC-IO-KEY-ERROR", "the key '%s' is in use by an operation of other code",
                    uh.c_str());
                return nullptr;
            }
            replaced_id = it->second.op_id;
            if (it->second.spop_obj == spop_obj) {
                ASYNC_IO_TRACE("cache.erase SUBMIT_REPLACE_SAME key='%s' owner='%s'\n",
                    uh.c_str(), it->second.owner.c_str());
                PollInfo old_pinfo = t.takeOpKeepingId(it);
                inherited_key_token = old_pinfo.key_token;
                // the replacing operation owns the key before any result of the replaced one can be observed
                key_registry.update(uh, inherited_key_token, app_id, spop_obj);
                // the new submission waits for the step: no second step of the operation may run meanwhile, and
                // the step's result, for the same operation ID, is the new submission's
                step_in_flight = old_pinfo.continue_poll_in_flight;
                step_woken = old_pinfo.woken_in_flight;
                old_pinfo.cleanup(xsink);
            } else {
                ASYNC_IO_TRACE("cache.erase SUBMIT_REPLACE_DIRECT key='%s' owner='%s'\n",
                    uh.c_str(), it->second.owner.c_str());
                PollInfo old_pinfo = t.takeOpKeepingId(it);
                inherited_key_token = old_pinfo.key_token;
                // the replacing operation owns the key before any result of the replaced one can be observed
                key_registry.update(uh, inherited_key_token, app_id, spop_obj);
                if (old_pinfo.continue_poll_in_flight) {
                    // a step of the replaced operation is still running on a worker: its cancellation (abort() and
                    // the canceled result) waits for the step's result, as a Cancel does, and the replacing
                    // operation takes a new ID, so the step's result is not applied to it, and nothing may stay
                    // registered for the old ID
                    replaced_id = 0;
                    uint64_t old_id = old_pinfo.op_id;
                    unregisterOp(t, old_id, old_pinfo.sandbox_ctx, xsink);
                    // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                    // (see applyModuleCleanupCancel())
                    applyModuleCleanupCancel(old_pinfo);
                    t.pending_aborts.emplace(old_id, std::move(old_pinfo));
                } else {
                    doCancelIntern(old_pinfo, xsink);
                    old_pinfo.cleanup(xsink);
                }
            }
        }

        // the key is reserved where the submissions of all threads are ordered, and checked against the operations of
        // the other I/O threads (qore#7624)
        uint64_t key_token = 0;
        KeyRegistry::Entry displaced_key;
        bool cancel_displaced = false;
        {
            SafeLocker kl(m);
            switch (key_registry.reserve(uh, t.thread_idx, replace, sandboxed, app_id, spop_obj, key_token,
                    displaced_key)) {
                case KeyCollision::Refuse:
                    kl.unlock();
                    xsink->raiseException("ASYNC-IO-ERROR",
                        "operation with key '%s' already exists; use replace=True to replace", uh.c_str());
                    return nullptr;
                case KeyCollision::TakeOther:
                    kl.unlock();
                    xsink->raiseException("ASYNC-IO-KEY-ERROR",
                        "the key '%s' is in use by an operation of other code", uh.c_str());
                    return nullptr;
                case KeyCollision::Replace:
                    cancel_displaced = true;
                    break;
                default:
                    break;
            }
        }

        // Direct cache insertion (I/O thread owns the cache)
        PollInfo& pinfo = t.cache.emplaceWithId(uh, replaced_id);
        t.cache_size.fetch_add(1, std::memory_order_relaxed);
        pinfo.app_pgm_id = app_id;
        // the key token: the reservation, or the one of the operation of this thread that is replaced
        pinfo.key_token = key_token ? key_token : (inherited_key_token ? inherited_key_token
            : key_registry.adopt(uh, t.thread_idx, app_id, spop_obj));
        pinfo.continue_poll_in_flight = step_in_flight;
        pinfo.woken_in_flight = step_woken;
        pinfo.sock_obj = sock_obj;
        sock_obj->ref();
        pinfo.sock = sock;
#ifdef DEBUG
        dbg_note_socket_controller_op(pinfo.sock, pinfo.dbg_counted, 1);
#endif
        sock_holder.release();
        pinfo.spop_obj = spop_obj;
        spop_obj->ref();
        pinfo.poll_info = res.poll_info_hash; res.poll_info_hash = nullptr;
        pinfo.timeout_us = timeout_us;
        pinfo.owner = owner;
        // inherit the cancel scope of the continuePoll() (if any) that
        // spawned this submit, so cancelByOwner() of the parent op cancels
        // this nested op too (prompt interruptibility on cancel/shutdown)
        pinfo.inherited_owner = current_continue_poll_owner;
        pinfo.other = res.other_hash; res.other_hash = nullptr;
        pinfo.queue = res.result_queue; res.result_queue = nullptr;
        pinfo.queue_obj = res.result_queue_obj; res.result_queue_obj = nullptr;
        pinfo.state_queue = res.state_queue; res.state_queue = nullptr;
        pinfo.state_queue_obj = res.state_queue_obj; res.state_queue_obj = nullptr;
        pinfo.notify_states = std::move(notify_states);
        pinfo.timeout_date_us = 0;
        pinfo.has_qore_abort = has_qore_abort;
        pinfo.has_qore_on_complete = has_qore_on_complete;
        pinfo.spop_base = spop_base;
        spop_base_holder.release();
        pinfo.socket_async_io = socket_async_io_guard.active;
        socket_async_io_guard.release();
        pinfo.controller = this;
        pinfo.sandbox_ctx = std::move(sandbox_ctx);
        pinfo.access_refusals = std::move(access_refusals);
        pinfo.receiver_view = std::move(receiver_view);
        pinfo.sync_release = std::move(sync_release);

        // the operation of another I/O thread that the submission replaces is canceled (qore#7624)
        if (cancel_displaced) {
            cancelKeyedOp(displaced_key, uh, xsink);
        }

        // the controller back-reference (see wakeIoThread()); an operation whose object was deleted meanwhile is
        // canceled at the next command pass of this thread
        if (pinfo.spop_base) {
            if (attachOp(pinfo.spop_base, pinfo.sock_obj, pinfo.spop_attach_id)) {
                postDeletedOpCancel(pinfo.spop_base, t.thread_idx);
            }
        } else if (qop_reg.obj) {
            // the registration by the operation's object passes to the entry (qore#6531)
            pinfo.qop_registered = true;
            pinfo.qop_gen = qop_reg.gen;
            qop_reg.obj = nullptr;
            if (isQoreOpDeleted(pinfo.spop_obj, pinfo.qop_gen)) {
                postDeletedObjCancel(pinfo.spop_obj, t.thread_idx);
            }
        }

        // Queue for first continuePoll + timeout arming in Phase 1 Step A.
        // Without this the worker-path SubmitOp does (see new_entry_ids
        // push in the SubmitOp handler), an op submitted from I/O-thread
        // context (a poll op's inline continuePoll / onComplete) would
        // never have its timeout_date_us armed nor its first continuePoll
        // issued — orphaned forever if its fd never becomes readable.
        t.new_entry_ids.push_back(pinfo.op_id);

        // Publish sock_hash → thread_idx BEFORE releasing submit_seq so a
        // concurrent wakeSocketByObject can never see the op as submitted
        // but still find no route.  See wakeSocket() for the race this
        // closes: updateEventLoopRegistration only runs in Phase 3 after
        // the first continuePoll, but submitRequestWithAction (and other
        // wake sources) can fire as soon as this submit returns.
        {
            std::string sh = getSocketHash(sock);
            if (publishSocketRoute(sh, sock_obj, t.thread_idx, true)) {
                pinfo.submit_route_sock_hash = sh;
                pinfo.submit_route_thread_idx = t.thread_idx;
            }
        }

        // Direct cache insertion is synchronously complete: the submission is processed with it, unless work submitted
        // to the thread before it is not processed yet (commands queued since the thread's last drain), which the
        // processed counter cannot pass; the thread's iteration then counts it with that work.  Under the lock, as
        // the waits read the counters and the other submitters queue their commands, and the waits are woken
        // (qore#8962)
        {
            AutoLocker al(m);
            ++submit_seq;
            int prev_submit = t.submit_seq.load(std::memory_order_relaxed);
            // the atomic increment wraps (defined); its result is stored, never prev_submit + 1, which would overflow
            // an int at INT_MAX
            int new_submit = ++t.submit_seq;
            if (t.processed_seq.load(std::memory_order_relaxed) == prev_submit && t.cmdq.empty()) {
                t.processed_seq.store(new_submit, std::memory_order_release);
                processed_cond.broadcast();
            }
        }
        // work of the module cleanup admitted after its deadline is canceled at once (qore#7027)
        if (async_io_module_cleanup_delegate(pinfo.sandbox_ctx)) [[unlikely]] {
            cancelAdmittedAfterModuleCleanupDeadline(t, uh, module_cleanup_handed_over, xsink);
        }
    } else {
        // Worker thread: package data into SubmitOp command
        // Route to the correct I/O thread based on operation key
        IoThreadContext* target = nullptr;
        Command cmd;
        cmd.cmd = IoCommand::SubmitOp;
        cmd.key = uh;
        cmd.owner = owner;
        // capture the spawning continuePoll()'s owner on this (worker)
        // thread; applied to the new op's inherited_owner when the I/O
        // thread processes this SubmitOp (see current_continue_poll_owner)
        cmd.inherited_owner = current_continue_poll_owner;
        cmd.submit_replace = replace;
        cmd.submit_app_id = app_id;
        cmd.submit_sandboxed = sandboxed;
        cmd.submit_sock_obj = sock_obj; sock_obj->ref();
        cmd.submit_sock = sock; sock_holder.release();
        cmd.submit_spop_obj = spop_obj; spop_obj->ref();
        cmd.submit_spop_base = spop_base; spop_base_holder.release();
        // the registration by the operation's object passes to the command (qore#6531)
        cmd.submit_qop_registered = qop_reg.obj != nullptr;
        cmd.submit_qop_gen = qop_reg.gen;
        qop_reg.obj = nullptr;
        cmd.submit_poll_info = res.poll_info_hash; res.poll_info_hash = nullptr;
        cmd.submit_other = res.other_hash; res.other_hash = nullptr;
        cmd.submit_queue = res.result_queue; res.result_queue = nullptr;
        cmd.submit_queue_obj = res.result_queue_obj; res.result_queue_obj = nullptr;
        cmd.submit_state_queue = res.state_queue; res.state_queue = nullptr;
        cmd.submit_state_queue_obj = res.state_queue_obj; res.state_queue_obj = nullptr;
        cmd.submit_notify_states = std::move(notify_states);
        cmd.submit_timeout_us = timeout_us;
        cmd.submit_has_qore_abort = has_qore_abort;
        cmd.submit_has_qore_on_complete = has_qore_on_complete;
        cmd.submit_socket_async_io = socket_async_io_guard.active;
        cmd.submit_sandbox_ctx = std::move(sandbox_ctx);
        cmd.submit_access_refusals = std::move(access_refusals);
        cmd.submit_receiver_view = std::move(receiver_view);
        cmd.submit_module_cleanup_handed_over = module_cleanup_handed_over;
        cmd.submit_sync_release = std::move(sync_release);

        // Compute socket hash BEFORE publishing the cmd so it is read while
        // the sock pointer is still safe to deref: once target->cmdq.push()
        // happens and m is released, the I/O thread may pick up the cmd,
        // move sock into the cache's PollInfo, run the first continuePoll,
        // complete the op, and cleanup() the PollInfo — all before this
        // thread reaches the sock_route_lock block below.  That sequence
        // drops sock's last ref, making sock->getUniqueHash() a UAF.
        std::string sock_hash = sock->getUniqueHash();

        // Publish sock_hash → target thread BEFORE notifying, so a concurrent
        // wakeSocketByObject firing as soon as the submitter returns always
        // finds the correct route.  Without this, wakeSocket() would default
        // to thread 0 on a cache miss and silently drop the wake when the op
        // lives on any other thread — see the block comment below in
        // wakeSocket(); this was the root cause of the intermittent 10s
        // SOCKET-TIMEOUT failures in AsyncSocketIo.qtest::concurrent-submit
        // under QORE_IO_THREADS>=2.
        {
            AutoLocker al(m);
            target = &getThreadForHash(route_hash);
        }
        if (publishSocketRoute(sock_hash, sock_obj, target->thread_idx, true)) {
            cmd.submit_route_sock_hash = sock_hash;
            cmd.submit_route_thread_idx = target->thread_idx;
        }
        KeyRegistry::Entry displaced_key;
        bool cancel_displaced = false;
        {
            SafeLocker sl(m);
            if (shutting_down) {
                // the command is cleaned up without the lock, which the cleanup takes itself where it needs it (see
                // cleanupAbandonedCommand())
                sl.unlock();
                socket_async_io_guard.release();
                cleanupAbandonedCommand(cmd, xsink);
                xsink->raiseException("ASYNC-IO-ERROR", "controller is shutting down");
                return nullptr;
            }
            target = &getThreadForHash(route_hash);
            // The key is reserved here, where the submissions of all threads are ordered, and checked against the
            // operations of the other I/O threads: the submission is refused, or it replaces the operation of
            // another thread, which is canceled below (qore#7624)
            KeyCollision collision = key_registry.reserve(uh, target->thread_idx, replace, sandboxed, app_id,
                spop_obj, cmd.submit_key_token, displaced_key);
            cmd.submit_key_collision = collision == KeyCollision::Refuse || collision == KeyCollision::TakeOther
                ? collision : KeyCollision::None;
            cancel_displaced = collision == KeyCollision::Replace;
            uint64_t key_token = cmd.submit_key_token;
            try {
                // Bump submit_seq BEFORE pushing.  Queue mutation and the I/O
                // thread's empty checks are synchronized by m, so a command
                // visible to the I/O thread has a visible sequence bump.
                // Capture the post-bump per-thread value into the cmd so the
                // I/O thread can compare it against any cancelled_owners
                // tombstone (SubmitOp accept gate).
                ++submit_seq;
                cmd.seq_at_push = ++target->submit_seq;
                int pushed_seq = cmd.seq_at_push;
                // the thread is started for the submission (below) if it is not running: a start that failed before
                // no longer makes the work pending on it final (see processingDone(), qore#8962)
                target->start_failed = false;
                if (readsCommands(*target)) {
                    target->cmdq.push(std::move(cmd));
                } else {
                    // a thread past its last command drain, or stopped, processes the submission when it is started
                    // again (below); it is kept where cancelByProgram() can see it until then (qore#7225)
                    target->preserved_submits.push_back(std::move(cmd));
                }
                // for waitForProcessing() called by sandboxed code, which waits for its own submissions (qore#6750);
                // recorded once the command is queued, so that a failure to record it leaves the counters consistent:
                // the wait of the application then does not cover this submission
                if (app_id && app_id != QORE_NO_PROGRAM_ID) {
                    try {
                        noteAppSubmit(*target, app_id, pushed_seq);
                    } catch (const std::bad_alloc&) {
                    }
                }
            } catch (...) {
                // out of memory: the reservation is given back
                key_registry.release(uh, key_token);
                throw;
            }
            socket_async_io_guard.release();
            if (exec_cancel) {
                exec_cancel->thread_idx = target->thread_idx;
            }
        }
#ifdef DEBUG
        if (dbg_submit_queued) {
            dbg_submit_queued();
        }
#endif
        if (thread_idx) {
            *thread_idx = target->thread_idx;
        }
        target->notifier->notify();
        // the operation of another thread that the submission replaces is canceled; its submission, if not yet
        // processed, is ahead of the cancel in its thread's queue
        if (cancel_displaced) {
            cancelKeyedOp(displaced_key, uh, xsink);
        }
        ASYNC_IO_TRACE("worker submit: ++submit_seq(%d)+pushed+notified key='%s'\n",
            (int)submit_seq.load(), uh.c_str());

        // Post-push verification: if the TARGET I/O thread exited while we
        // were building/pushing the command (TOCTOU between the running
        // check above and this point), restart it.  The exit cleanup
        // re-queues SubmitOp commands, so the new I/O thread will find
        // both the re-queued op and any others in the cmdq.
        //
        // Multi-thread correctness: check target->tid (NOT ctx().tid) — in
        // multi-thread mode threads autostop independently, so a different
        // thread (e.g., thread 0) being alive does not mean our target is.
        if (!target->running.load(std::memory_order_acquire)) {
            AutoLocker al(m);
            if (!shutting_down && (target->exiting || !target->tid)) {
                startIntern(xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
        }
    }

    log(QORE_LOG_LEVEL_DEBUG, "submit: operation '%s' submitted (owner: '%s')", uh.c_str(), owner.c_str());

    // Return queue to caller — transfer ownership out of RAII struct
    if (res.new_queue_obj) {
        QoreObject* rv = res.new_queue_obj;
        res.new_queue_obj = nullptr;
        return rv;
    }
    if (result_queue_obj) {
        result_queue_obj->ref();
        return result_queue_obj;
    }
    return nullptr;
}

QoreHashNode* AsyncIoControllerPriv::exec(QoreObject* self, QoreHashNode* info, bool replace,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> info_holder(info, xsink);

    if (checkForked("exec", xsink)) {
        return nullptr;
    }
    if (qore_on_async_io_thread()) {
        xsink->raiseException("ASYNC-IO-ERROR",
            "exec() cannot be called from the async I/O thread");
        return nullptr;
    }

    QoreValue v = info->getKeyValue("spop");
    QoreObject* spop_obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!spop_obj) {
        xsink->raiseException("ASYNC-IO-ERROR", "missing 'spop' field in SocketPollOperationInfo");
        return nullptr;
    }

    // exec() waits on the result Queue, so callback-based operations cannot be
    // submitted through this API: deliverResult() would route the result to
    // onComplete() instead of the Queue and the caller would block forever.
    const QoreClass* spop_cls = spop_obj->getClass();
    const QoreMethod* on_complete_meth = spop_cls->findMethod("onComplete");
    bool has_qore_on_complete = on_complete_meth
        && on_complete_meth->getClass()->getID() != CID_ABSTRACTPOLLOPERATION;
    if (!has_qore_on_complete) {
        v = info->getKeyValue("has_on_complete");
        has_qore_on_complete = v.getAsBool();
    }
    if (has_qore_on_complete) {
        xsink->raiseException("ASYNC-IO-ERROR",
            "exec() cannot be used with onComplete callback operations");
        return nullptr;
    }

    // The controller's references to the operation are released on this thread, when the wait ends, instead of on a
    // callback worker (see AsyncIoSyncRelease); the guard ends the wait on every return path, after the holders
    // below have released this thread's own references
    std::shared_ptr<AsyncIoSyncRelease> sync_release = std::make_shared<AsyncIoSyncRelease>();
    class SyncReleaseGuard {
    public:
        SyncReleaseGuard(AsyncIoSyncRelease& sync_release, ExceptionSink* xsink)
                : sync_release(sync_release), xsink(xsink) {
        }
        ~SyncReleaseGuard() {
            sync_release.finish(xsink);
        }
    private:
        AsyncIoSyncRelease& sync_release;
        ExceptionSink* xsink;
    } sync_release_guard(*sync_release, xsink);

#ifdef DEBUG
    const void* dbg_sock_target = nullptr;
    if (qore_dbg_sync_exec_hold_armed.load(std::memory_order_relaxed)) {
        QoreValue sv = info->getKeyValue("sock");
        if (sv.getType() == NT_OBJECT) {
            ReferenceHolder<AbstractPollableIoObjectBase> dbg_sock(static_cast<AbstractPollableIoObjectBase*>(
                sv.get<QoreObject>()->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE)), xsink);
            if (dbg_sock) {
                dbg_sock_target = *dbg_sock;
            }
        }
    }
#endif

    // the operation is held until exec() returns, so that it can be canceled by its object (see below)
    spop_obj->ref();
    ReferenceHolder<QoreObject> spop_holder(spop_obj, xsink);
    // what the cancel of the operation needs is allocated here, before the operation is submitted; the thread keeps it
    // for its next call.  A call that this one makes meanwhile (the code of a logger, for example) uses one of its own.
    std::unique_ptr<SyncExecCancel> exec_cancel = std::move(syncExecCancelSlot());
    if (!exec_cancel) {
        exec_cancel = std::make_unique<SyncExecCancel>();
    }
    auto keep_exec_cancel = MakeGuard([&]() {
        syncExecCancelSlot() = std::move(exec_cancel);
    });
    exec_cancel->prepare();
#ifdef DEBUG
    // the controller holds a handle of its own, so that a test can wait until it is done with the operation
    // (dbg_async_io_wait_sync_releases())
    std::shared_ptr<AsyncIoSyncRelease> controller_sync_release = qore_dbg_sync_release_controller_handle(sync_release);
#else
    const std::shared_ptr<AsyncIoSyncRelease>& controller_sync_release = sync_release;
#endif
    // Ends an operation that has no result when exec() returns: the caller can destroy the socket then.  submit() can
    // also raise an exception after it has queued the operation (the I/O thread stopped meanwhile and cannot be
    // started again): the submission is kept for the next start of the thread, which would run it (qore#9678).  A
    // submission that was refused before it was queued is not marked here, and must not cancel another submission of
    // the same object.
    // The guard acts on every way out without a result, also when a C++ exception is thrown, as when memory is short:
    // the cancel allocates nothing before it is queued.  It runs after the holders declared below have released the
    // result Queue, and before the wait for the controller's references ends.
    auto give_up = MakeGuard([&]() {
        if (exec_cancel->thread_idx >= 0) {
            cancelSyncExec(*exec_cancel, spop_obj, xsink);
        }
    });
    ReferenceHolder<QoreObject> queue_obj(submit(self, info_holder.release(), replace, xsink, nullptr,
        exec_cancel.get(), controller_sync_release), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!queue_obj) {
        xsink->raiseException("ASYNC-IO-ERROR", "exec() did not receive a result Queue");
        return nullptr;
    }

    ReferenceHolder<Queue> queue(
        static_cast<Queue*>(queue_obj->getReferencedPrivateData(CID_QUEUE, xsink)), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!queue) {
        xsink->raiseException("ASYNC-IO-ERROR", "exec() received an invalid result Queue");
        return nullptr;
    }

#ifdef DEBUG
    if (dbg_submit_returned) {
        dbg_submit_returned();
    }
    // reports that SubmitOp has been pushed to the I/O thread's command queue (qore#9379)
    if (qore_dbg_sync_exec_hold_armed.load(std::memory_order_relaxed)) {
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::SyncExecSubmitted, dbg_sock_target);
    }
#endif

    bool timed_out = false;
    ValueHolder result(queue->shift(xsink, 0, &timed_out), xsink);
    if (*xsink) {
        // The wait ended without a result: the thread was canceled or its Program interrupted.  The caller gives the
        // operation up, so it must not outlive the call: left on the controller, it keeps its claim on the socket
        // (the next call in its direction fails with SOCKET-NON-BLOCK-ERROR) and a receive that completes later takes
        // data that no caller gets.  It is canceled as a timeout would cancel it (a receive that has taken part of its
        // data closes the socket, as the stream position is lost), and the cancel is waited for.  For an operation
        // whose steps run on the I/O thread (the operations of the synchronous Socket methods), the operation and its
        // claim are gone when the cancel has been processed, so the socket is usable when the error reaches the
        // caller; for an operation whose step is running on a callback worker at that moment, the abort follows when
        // the step returns (pending_aborts), shortly after.  A result that the operation delivered between the
        // interruption and the cancel is dropped with the Queue: the caller gave the call up.  The operation is
        // canceled by its object, as another operation can have taken its key once it completed.  The wait for the
        // cancel is a wait for the I/O thread, which runs no Qore code but for the case that design/async-socket-io.md
        // describes for the Queues registered with HTTP/2 and HTTP/3 server operations.
        return nullptr;
    }
    if (timed_out) {
        xsink->raiseException("ASYNC-IO-ERROR", "timed out waiting for async operation result");
        return nullptr;
    }
#ifdef DEBUG
    if (dbg_result_taken) {
        dbg_result_taken();
    }
#endif
    // the operation has ended, or it has not run, as the I/O thread that keeps its submission cannot be started: it is
    // then taken back (a start that succeeds before that refuses it, see processCommands())
    if (!sync_release->startFailed()) {
        give_up.Dismiss();
    }
    if (result->getType() != NT_HASH) {
        xsink->raiseException("ASYNC-IO-ERROR",
            "expected SocketPollResultInfo hash from async operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }
    return result.releaseAs<QoreHashNode>();
}

bool AsyncIoControllerPriv::pollInfoMatchesSocketHash(const PollInfo& pinfo,
        const std::string& sock_hash) {
    if (pinfo.sock && getSocketHash(pinfo.sock) == sock_hash) {
        return true;
    }
    return !pinfo.cached_sock_hash.empty() && pinfo.cached_sock_hash == sock_hash;
}

int AsyncIoControllerPriv::cancelSocketInContext(IoThreadContext& t,
        const std::string& sock_hash, AsyncOpCompletion*& completion,
        ExceptionSink* xsink) {
    // Join an existing socket-level cancel barrier, if one is already waiting
    // for worker-side continuePoll() calls on this socket to return.
    bool join_existing = t.pending_socket_cancels.find(sock_hash) != t.pending_socket_cancels.end();

    std::vector<std::string> keys;
    for (auto& [key, pinfo] : t.cache) {
        if (pollInfoMatchesSocketHash(pinfo, sock_hash)) {
            keys.push_back(key);
        }
    }

    int local_count = 0;
    int deferred_count = 0;
    for (auto& key : keys) {
        auto it = t.cache.find(key);
        if (it == t.cache.end() || !pollInfoMatchesSocketHash(it->second, sock_hash)) {
            continue;
        }

        ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL_SOCKET key='%s' owner='%s' sock='%s'\n",
            key.c_str(), it->second.owner.c_str(), sock_hash.c_str());
        PollInfo pinfo_copy = retireOp(t, it, xsink);
        bool in_flight = pinfo_copy.continue_poll_in_flight;
        {
            // Sequence-gated tombstone (see CancelInfo): record the current
            // per-thread submit_seq.  A SubmitOp pushed AFTER this cancel
            // (seq_at_push > seq) is a deliberate resubmit on the same key —
            // e.g. a WebSocket reconnect cancelling the HCIO poll op then
            // submitting the WS poll op on the same socket fd — and must be
            // accepted, not rejected as a stale racing resubmit.
            int cseq = t.submit_seq.load(std::memory_order_relaxed);
            auto& ck = t.cancelled_keys[key];
            ck.ttl = 2;
            if (cseq > ck.seq) {
                ck.seq = cseq;
            }
        }
        ++local_count;

        {
            AutoLocker al(m);
            signalCancelLocked(key);
        }

        if (in_flight) {
            uint64_t op_id = pinfo_copy.op_id;
            // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
            // (see applyModuleCleanupCancel())
            applyModuleCleanupCancel(pinfo_copy);
            t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
            if (completion) {
                t.pending_abort_cancel_hash[op_id] = sock_hash;
                ++deferred_count;
            }
        } else {
            doCancelIntern(pinfo_copy, xsink);
            pinfo_copy.cleanup(xsink);
        }
    }

    if (completion) {
        completion->cancel_count.fetch_add(local_count, std::memory_order_relaxed);
        if (deferred_count || join_existing) {
            auto& pending = t.pending_socket_cancels[sock_hash];
            pending.pending_count += deferred_count;
            pending.completions.push_back(completion);
            completion = nullptr;
#ifdef DEBUG
            // a test waits until the socket cancel waits for the operation's step
            if (deferred_count) {
                dbgTakeCancelPause(DBG_CANCEL_SOCKET_BARRIER);
            }
#endif
        }
    }

    return local_count;
}

void AsyncIoControllerPriv::completePendingSocketCancel(IoThreadContext& t,
        uint64_t op_id, ExceptionSink* xsink) {
    auto hit = t.pending_abort_cancel_hash.find(op_id);
    if (hit == t.pending_abort_cancel_hash.end()) {
        return;
    }

    std::string sock_hash = std::move(hit->second);
    t.pending_abort_cancel_hash.erase(hit);

    auto pit = t.pending_socket_cancels.find(sock_hash);
    if (pit == t.pending_socket_cancels.end()) {
        return;
    }

    if (--pit->second.pending_count > 0) {
        return;
    }

    std::vector<AsyncOpCompletion*> completions;
    completions.swap(pit->second.completions);
    std::vector<IoThreadContext::PendingSocketCancel::PendingClose> closes;
    closes.swap(pit->second.closes);
    t.pending_socket_cancels.erase(pit);

    // the last worker continuePoll() of the socket has returned: the sockets of the commands that waited for it are
    // closed before their waiters are signaled; wakeSocketAfterClose() takes m, so this is done before it is held
    for (auto& pc : closes) {
        pc.sock->closeIo(xsink);
        wakeSocketAfterClose(pc.sock_hash, pc.sock);
        releasePollable(pc.sock, xsink);
    }

    AutoLocker al(m);
    for (AsyncOpCompletion* completion : completions) {
        completion->completeOne();
        completion->deref();
    }
}

std::vector<int> AsyncIoControllerPriv::getSocketThreadIndexes(AbstractPollableIoObjectBase* sock,
        const std::string& sock_hash) {
    std::vector<int> rv;
    {
        AutoLocker al(sock_route_lock);
        auto it = sock_to_thread.find(sock_hash);
        if (it != sock_to_thread.end()) {
            rv.push_back(it->second);
        }
    }
    int route_idx = getThreadIndex(getRouteKey(sock));
    if (rv.empty() || rv[0] != route_idx) {
        rv.push_back(route_idx);
    }
    return rv;
}

int AsyncIoControllerPriv::cancelBySocketHash(const std::string& sock_hash,
        ExceptionSink* xsink, const std::vector<int>* targets) {
    int count = 0;

    // true if the I/O thread with the given index is asked: all of them without targets
    auto is_target = [targets](size_t idx) {
        return !targets || std::find(targets->begin(), targets->end(), static_cast<int>(idx)) != targets->end();
    };

    if (on_async_io_thread && !inside_continue_poll_batch) {
        // The calling I/O thread's own operations are canceled directly; other I/O threads get a CancelSocket
        // command and are not waited for: an I/O thread must never wait for another one, as two I/O threads waiting
        // for each other would deadlock.  The returned count therefore only includes the calling thread's
        // operations.  All operations on one socket run on one thread (see getRouteKey()), but that thread cannot
        // be derived from the socket hash: a wrapper around a socket routes with the key of the socket it wraps.
        int my_idx = ownIoThreadIndex();
        AsyncOpCompletion* completion = nullptr;
        if (my_idx >= 0 && is_target(static_cast<size_t>(my_idx))) {
            count += cancelSocketInContext(*io_threads[my_idx], sock_hash, completion, xsink);
        }

        AutoLocker al(m);
        if (anyThreadRunning()) {
            for (size_t i = 0; i < io_threads.size(); ++i) {
                if (static_cast<int>(i) == my_idx || !is_target(i) || !readsCommands(*io_threads[i])) {
                    continue;
                }
                IoThreadContext& tp = *io_threads[i];
                Command cmd;
                cmd.cmd = IoCommand::CancelSocket;
                cmd.sock_hash = sock_hash;
                tp.cmdq.push(std::move(cmd));
                ++submit_seq;
                ++tp.submit_seq;
                // notify() does not block; notifying under m keeps the context alive until it returns
                tp.notifier->notify();
            }
        }
        return count;
    }

    if (on_async_io_thread && inside_continue_poll_batch) {
        // Defer to the next command-processing pass; the current Phase-2
        // batch owns raw pointers captured from the cache.  Broadcast to all
        // live I/O threads: the thread of the socket's operations cannot be
        // derived from the socket hash (see getRouteKey()).
        std::vector<IoThreadContext*> live_targets;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                for (size_t i = 0; i < io_threads.size(); ++i) {
                    auto& tp = io_threads[i];
                    if (!is_target(i) || !readsCommands(*tp)) {
                        continue;
                    }
                    Command cmd;
                    cmd.cmd = IoCommand::CancelSocket;
                    cmd.sock_hash = sock_hash;
                    tp->cmdq.push(std::move(cmd));
                    ++submit_seq;
                    ++tp->submit_seq;
                    live_targets.push_back(tp.get());
                }
            }
        }
        for (auto* tp : live_targets) {
            tp->notifier->notify();
        }
        return 0;
    }

    std::vector<IoThreadContext*> live_targets;
    AsyncOpCompletion* completion = nullptr;
    {
        AutoLocker al(m);
        if (anyThreadRunning()) {
            for (size_t i = 0; i < io_threads.size(); ++i) {
                if (is_target(i) && readsCommands(*io_threads[i])) {
                    live_targets.push_back(io_threads[i].get());
                }
            }
            if (!live_targets.empty()) {
                completion = new AsyncOpCompletion((int)live_targets.size());
                for (auto* tp : live_targets) {
                    Command cmd;
                    cmd.cmd = IoCommand::CancelSocket;
                    cmd.sock_hash = sock_hash;
                    completion->ROreference();
                    cmd.completion = completion;
                    tp->cmdq.push(std::move(cmd));
                    ++submit_seq;
                    ++tp->submit_seq;
                }
            }
        }
    }

    for (auto* tp : live_targets) {
        tp->notifier->notify();
    }

    if (completion) {
        {
            AutoLocker al(m);
            completion->waitForCompletion(m);
            count = completion->cancel_count.load(std::memory_order_relaxed);
        }
        completion->deref();
    }
    return count;
}

bool AsyncIoControllerPriv::cancel(AbstractPollableIoObjectBase* sock, ExceptionSink* xsink) {
    if (checkForked("cancel", xsink)) {
        return false;
    }
    std::string sock_hash = getSocketHash(sock);
    std::vector<int> targets = getSocketThreadIndexes(sock, sock_hash);
    return cancelBySocketHash(sock_hash, xsink, &targets) > 0;
}

bool AsyncIoControllerPriv::cancelAndClose(AbstractPollableIoObjectBase* sock,
        ExceptionSink* xsink) {
    if (checkForked("cancelAndClose", xsink)) {
        return false;
    }
    std::string sock_hash = getSocketHash(sock);
    std::vector<int> targets = getSocketThreadIndexes(sock, sock_hash);
    if (!on_async_io_thread && targets.size() == 1) {
        // one command cancels and closes (see close())
        int rc = 0;
        int cancelled = 0;
        if (cancelAndCloseOnThread(sock, sock_hash, targets[0], xsink, rc, &cancelled)) {
            return cancelled > 0;
        }
    }
    int count = cancelBySocketHash(sock_hash, xsink, &targets);
    if (*xsink) {
        return count > 0;
    }
    closeSocketOnController(sock, sock_hash, xsink);
    return count > 0;
}

int AsyncIoControllerPriv::close(AbstractPollableIoObjectBase* sock, ExceptionSink* xsink) {
    if (checkForked("close", xsink)) {
        return -1;
    }
    std::string sock_hash = getSocketHash(sock);
    std::vector<int> targets = getSocketThreadIndexes(sock, sock_hash);
    if (!on_async_io_thread && targets.size() == 1) {
        // one I/O thread can run operations of the socket, and it is also the thread that closes it: one command
        // cancels and closes
        int rc = 0;
        if (cancelAndCloseOnThread(sock, sock_hash, targets[0], xsink, rc)) {
            return rc;
        }
    }
    cancelBySocketHash(sock_hash, xsink, &targets);
    if (*xsink) {
        return -1;
    }
    return closeSocketOnController(sock, sock_hash, xsink);
}

bool AsyncIoControllerPriv::cancelAndCloseOnThread(AbstractPollableIoObjectBase* sock, const std::string& sock_hash,
        int thread_idx, ExceptionSink* xsink, int& rc, int* cancelled) {
    IoThreadContext* target = nullptr;
    AsyncOpCompletion* completion = nullptr;
    {
        AutoLocker al(m);
        if (shutting_down || qore_shutdown.load(std::memory_order_relaxed) || thread_idx < 0
                || static_cast<size_t>(thread_idx) >= io_threads.size()) {
            // teardown has its own handling in cancelBySocketHash() and closeSocketOnController()
            return false;
        }

        target = io_threads[thread_idx].get();
        if (!target->running.load(std::memory_order_acquire) || target->exiting || !target->tid) {
            startIntern(xsink);
            if (*xsink) {
                if (shutting_down) {
                    xsink->clear();
                    return false;
                }
                rc = -1;
                return true;
            }
            target = io_threads[thread_idx].get();
        }

        completion = new AsyncOpCompletion(1);
        Command cmd;
        cmd.cmd = IoCommand::CancelAndCloseSocket;
        cmd.sock_hash = sock_hash;
        sock->ref();
        cmd.close_sock = sock;
        completion->ROreference();
        cmd.completion = completion;
        target->cmdq.push(std::move(cmd));
        ++submit_seq;
        ++target->submit_seq;
    }

    target->notifier->notify();
#ifdef DEBUG
    // a test that paused the I/O thread before the registration of an operation's wait learns that the close waits
    // for it (qore#8092)
    dbgNoteCloseWaitsForIoThread(thread_idx);
    // reports that CancelAndCloseSocket has been pushed to the I/O thread's command queue (qore#9379)
    if (qore_dbg_sync_exec_hold_armed.load(std::memory_order_relaxed)) {
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::CancelSocketQueued, sock);
    }
#endif

    {
        AutoLocker al(m);
        completion->waitForCompletion(m);
        if (cancelled) {
            *cancelled = completion->cancel_count.load(std::memory_order_relaxed);
        }
    }
    completion->deref();

    rc = *xsink ? -1 : 0;
    return true;
}

int AsyncIoControllerPriv::closeSocketOnController(AbstractPollableIoObjectBase* sock,
        const std::string& sock_hash, ExceptionSink* xsink) {
    // The socket is closed on the I/O thread of its registered operations or, with none, on the thread its
    // operations are routed to (see getRouteKey())
    auto get_target_idx = [&]() {
        AutoLocker al(sock_route_lock);
        auto it = sock_to_thread.find(sock_hash);
        return it != sock_to_thread.end() ? it->second : getThreadIndex(getRouteKey(sock));
    };

    auto close_direct = [&]() -> int {
        sock->closeIo(xsink);
        wakeSocketAfterClose(sock_hash, sock);
        return *xsink ? -1 : 0;
    };

    if (on_async_io_thread) {
        int target_idx = get_target_idx();
        if (!inside_continue_poll_batch && ownIoThreadIndex() == target_idx) {
            return close_direct();
        }

        // We cannot wait on another I/O thread from an I/O callback without
        // risking a controller deadlock.  During a continuePoll batch we also
        // queue same-thread closes behind the deferred cancel command, so the
        // current batch does not close fds while it still owns cached raw
        // operation pointers.
        // Nobody waits for the close, so the command can hold the last reference to the socket: it is released for the
        // submitter of the operation that closes the socket (with a completion, the waiting caller has a reference)
        AsyncIoSandboxContext close_ctx = AsyncIoWorkScope::getContext();
        IoThreadContext* target = nullptr;
        bool do_direct_close = false;
        {
            AutoLocker al(m);
            // During final runtime teardown cancelBySocketHash() has already
            // removed active operations.  Do not restart an idle autostop
            // controller just to close a socket from object destruction.
            if ((shutting_down || qore_shutdown.load(std::memory_order_relaxed))
                    && !inside_continue_poll_batch) {
                do_direct_close = true;
            } else if (shutting_down) {
                xsink->raiseException("ASYNC-IO-ERROR", "controller is shutting down");
                return -1;
            }

            if (!do_direct_close) {
                target = io_threads[target_idx].get();
                if (!target->running.load(std::memory_order_acquire) || target->exiting || !target->tid) {
                    startIntern(xsink);
                    if (*xsink) {
                        if (shutting_down && !inside_continue_poll_batch) {
                            xsink->clear();
                            do_direct_close = true;
                        } else {
                            return -1;
                        }
                    } else {
                        target = io_threads[target_idx].get();
                    }
                }
                if (!do_direct_close) {
                    Command cmd;
                    cmd.cmd = IoCommand::CloseSocket;
                    cmd.sock_hash = sock_hash;
                    sock->ref();
                    cmd.close_sock = sock;
                    cmd.close_ctx = std::move(close_ctx);
                    target->cmdq.push(std::move(cmd));
                    ++submit_seq;
                    ++target->submit_seq;
                }
            }
        }
        if (do_direct_close) {
            return close_direct();
        }
        target->notifier->notify();
        return *xsink ? -1 : 0;
    }

    int target_idx = get_target_idx();
    IoThreadContext* target = nullptr;
    AsyncOpCompletion* completion = nullptr;
    bool do_direct_close = false;
    {
        AutoLocker al(m);
        if (shutting_down || qore_shutdown.load(std::memory_order_relaxed)) {
            while (anyThreadExiting()) {
                io_waiting = true;
                io_cond.wait(m);
                io_waiting = false;
            }
            do_direct_close = true;
        } else {
            target = io_threads[target_idx].get();
            if (!target->running.load(std::memory_order_acquire) || target->exiting || !target->tid) {
                startIntern(xsink);
                if (*xsink) {
                    if (shutting_down) {
                        xsink->clear();
                        do_direct_close = true;
                    } else {
                        return -1;
                    }
                } else {
                    target = io_threads[target_idx].get();
                }
            }
            if (!do_direct_close) {
                completion = new AsyncOpCompletion(1);
                Command cmd;
                cmd.cmd = IoCommand::CloseSocket;
                cmd.sock_hash = sock_hash;
                sock->ref();
                cmd.close_sock = sock;
                completion->ROreference();
                cmd.completion = completion;
                target->cmdq.push(std::move(cmd));
                ++submit_seq;
                ++target->submit_seq;
            }
        }
    }
    if (do_direct_close) {
        return close_direct();
    }

    target->notifier->notify();

    {
        AutoLocker al(m);
        completion->waitForCompletion(m);
    }
    completion->deref();

    return *xsink ? -1 : 0;
}

qore_program_id_t qore_aio_caller_app_id(int sandboxed) {
    return AsyncIoControllerPriv::callerAppId(sandboxed);
}

const qore_program_id_t* qore_aio_callback_app_id() {
    return aio_callback_app_set ? &aio_callback_app_id : nullptr;
}

qore_program_id_t AsyncIoControllerPriv::callerAppId(int sandboxed) {
    // the initialization of library code, and a trusted build, run for no application, also in the callback of an
    // operation of an application
    if (qore_runtime_under_library_init_barrier()) {
        return QORE_NO_PROGRAM_ID;
    }
    // module code that runs for a sandboxed caller runs for the caller's application
    if (qore_program_id_t app_id = runtime_get_sandboxed_module_call_app_id()) {
        return app_id;
    }
    QoreProgram* pgm = getProgram();
    // the trusted code of a Program that is not a module (the host's code) runs for the application of the sandboxed
    // code that it runs for (qore#7148): the sandboxed code that called it, also in the callback of an operation, the
    // sandboxed code that created the object or closure that runs, the operation whose callback runs, or the code that
    // the thread or task runs for, unless it elevated explicitly with SandboxManager::callWithSystemPolicy() or a
    // capability of SandboxManager::createSystemPolicyCall(), and then acts for its own Program's application
    if (pgm && !qore_program_is_module(pgm) && !qore_program_is_sandboxed(pgm)) {
        return qore_host_code_app_id(pgm, sandboxed);
    }
    // module code that the host's code called (where no module call recorded an application) acts for what the host's
    // code acts for (qore#7148), also in the callback of an operation: the sandboxed code that called the host's code
    // there comes before the operation's application
    bool module_sandboxed = false;
    if (pgm && qore_program_is_module(pgm)) {
        module_sandboxed = sandboxed >= 0 ? (bool)sandboxed : qore_caller_is_sandboxed();
        if (module_sandboxed) {
            QoreProgram* caller;
            qore_program_id_t caller_id;
            if (!qore_find_caller_program(caller, caller_id) && caller && !qore_program_is_module(caller)
                    && !qore_program_is_sandboxed(caller)) {
                return qore_module_host_caller_app_id(caller);
            }
        }
    }
    // the code of a callback of an operation runs for the application of the operation, unless it is the code of a
    // sandboxed application Program, which runs for its own application: the callback of an operation that other
    // code submitted with an object of sandboxed code does not act for the submitter (qore#7202).
    // Where only the callback's application is recorded (aio_callback_app_set), elevated code acts for the host,
    // whoever raised the elevation: its work belongs to the host, and it cleans up what it submits, while un-elevated
    // host helpers keep the callback's application; where the module call itself recorded the workspace
    // (runtime_get_sandboxed_module_call_app_id() above, e.g. a timer added by a module called by the workspace),
    // module-initiated elevation keeps the workspace as owner (which may cancel), while host-initiated elevation acts
    // for the host (qore#9225).
    if (aio_callback_app_set && !qore_sandbox_policy_elevated()
            && !(pgm && !qore_program_is_module(pgm) && qore_program_is_sandboxed(pgm))
            && !qore_program_is_sandboxed(qore_foreign_calling_code_program())) {
        return aio_callback_app_id;
    }
    // a module is no application: sandboxed module code that no call and no callback records an application for
    // runs for no application, so that it acts on no operation; such is the code of a thread that module code starts,
    // which can serve every caller of the module, as #6208 has it (giving a call's application to the thread that
    // serves it is issue #6245)
    if (module_sandboxed) {
        return QORE_NO_PROGRAM_ID;
    }
    return pgm ? runtime_get_module_call_app_id(pgm) : QORE_NO_PROGRAM_ID;
}


bool AsyncIoControllerPriv::submitTakesKeyOfOther(bool sandboxed, qore_program_id_t app_id, const PollInfo& pinfo,
        const QoreObject* spop_obj) {
    return KeyRegistry::takesKeyOfOtherApp(sandboxed, app_id, pinfo.app_pgm_id, pinfo.spop_obj, spop_obj);
}

void AsyncIoControllerPriv::cancelKeyedOp(const KeyRegistry::Entry& old, const std::string& key,
        ExceptionSink* xsink) {
    std::vector<PollInfo> kept;
    {
        AutoLocker al(m);
        if (old.thread_idx < 0 || old.thread_idx >= static_cast<int>(io_threads.size())) {
            return;
        }
        IoThreadContext& tp = *io_threads[old.thread_idx];
        if (readsCommands(tp)) {
            // the operation is in the thread's cache, or its submission is in the thread's queue ahead of this
            // command: the submissions were ordered by the lock
            Command cmd;
            cmd.cmd = IoCommand::Cancel;
            cmd.key = key;
            cmd.cancel_key_token = old.token;
            tp.cmdq.push(std::move(cmd));
            ++submit_seq;
            ++tp.submit_seq;
            // notify() does not block; notifying under m keeps the context alive until it returns
            tp.notifier->notify();
            return;
        }
        // a thread past its last command drain, or stopped, cancels the operations in its cache when it exits; the
        // submission that it keeps is taken here, as cancelByKey() does
        takeKeptSubmitsLocked(tp, [&key, &old](const Command& c) {
            return c.key == key && c.submit_key_token == old.token;
        }, kept);
    }
    if (!kept.empty()) {
        cancelTakenSubmits(kept, key, xsink);
    }
}

AioAppRestriction AsyncIoControllerPriv::cancelRestriction(bool& none) {
    AioAppRestriction rv;
    if (!qore_caller_is_sandboxed()) {
        return rv;
    }
    rv.restricted = true;
    rv.app_id = callerAppId(1);
    // fails closed: sandboxed code that runs for no known application acts on no operation
    none = rv.app_id == QORE_NO_PROGRAM_ID || !rv.app_id;
    return rv;
}

AioTimerRestriction AsyncIoControllerPriv::timerCancelRestriction() {
    AioTimerRestriction rv;
    rv.gen = runtime_get_thread_generation();
    AioAppRestriction op_rv = cancelRestriction(rv.none);
    rv.restricted = op_rv.restricted;
    rv.app_id = op_rv.app_id;
    return rv;
}

bool AsyncIoControllerPriv::timerCancelAllowed(const AioTimerRestriction& restrict_app, qore_program_id_t cb_app_id,
        uint64_t adder_gen) {
    if (!restrict_app.restricted) {
        return true;
    }
    // fails closed: sandboxed code that runs for no known application cancels only the timers for no application
    // that its own work added (a module's service thread cancels its own, qore#6208)
    if (restrict_app.none) {
        return (!cb_app_id || cb_app_id == QORE_NO_PROGRAM_ID) && adder_gen
            && adder_gen == restrict_app.gen;
    }
    return cb_app_id == restrict_app.app_id;
}

bool AsyncIoControllerPriv::timerCancelAllowed(const AioTimerRestriction& restrict_app, const TimerInfo& tinfo) {
    return timerCancelAllowed(restrict_app, tinfo.cb_app_id, tinfo.adder_gen);
}

bool AsyncIoControllerPriv::timerCancelPermitted(bool for_app, qore_program_id_t app_pgm_id,
        const AioTimerRestriction& restrict_app, bool timer_for_app, qore_program_id_t timer_app_pgm_id,
        qore_program_id_t cb_app_id, uint64_t adder_gen) {
    if (for_app && (!timer_for_app || timer_app_pgm_id != app_pgm_id)) {
        return false;
    }
    // module code that runs for no application (a thread that module code started, which can serve every caller
    // of the module, qore#6208) cancels only the timers for no application that its own work added: not those
    // of the threads that the module started during the calls of other applications (qore#7010)
    if (for_app && !app_pgm_id && adder_gen != restrict_app.gen) {
        return false;
    }
    return timerCancelAllowed(restrict_app, cb_app_id, adder_gen);
}

bool AsyncIoControllerPriv::cancelByKey(const QoreStringNode* key, ExceptionSink* xsink) {
    if (checkForked("cancelByKey", xsink)) {
        return false;
    }
    std::string uh(key->c_str());

    // sandboxed code cancels only the operations of its own Program (qore#7010)
    bool no_program = false;
    AioAppRestriction restrict_app = cancelRestriction(no_program);
    if (no_program) {
        return false;
    }

    // An operation runs on the I/O thread of its socket, which cannot be derived from its key; with several I/O
    // threads every thread is searched
    int own_idx = ownIoThreadIndex();
    if (own_idx >= 0) {
        return cancelByKeyOnIoThread(uh, own_idx, xsink, restrict_app);
    }

    bool multi;
    {
        AutoLocker al(m);
        multi = io_threads.size() > 1;
    }
    // a restricted cancel waits for its own completion: the condition that waiters on the key share is signaled
    // only by cancels that canceled an operation, or that are not restricted
    if (multi || restrict_app.restricted) {
        return cancelByKeyOnAllThreads(uh, xsink, restrict_app);
    }

    bool rv = false;
    bool do_signal = false;
    //! Refcounted heap holder — see CancelCountRef docs for the UAF
    //! that motivated moving this off the stack.  Allocated lazily
    //! in the branch below; caller's initial refcount is 1 (from
    //! QoreReferenceCounter's ctor), cmd takes one more via
    //! ROreference().
    CancelCountRef* count_ref = nullptr;
    IoThreadContext* target = nullptr;
    // the submission that a thread that reads no commands keeps until it starts again (qore#7311)
    std::vector<PollInfo> kept_pinfos;

    {
        // Send a Cancel command to the I/O thread and wait for the result.  Use count_ref to learn whether the key
        // was actually found.
        AutoLocker al(m);
        target = &ctx();
        if (!readsCommands(*target)) {
            // the thread is past its last command drain or stopped: a submission of the key that it keeps is admitted
            // when it starts again, so it is taken here
            takeKeptSubmitsLocked(*target, [&uh, &restrict_app](const Command& cmd) {
                return cmd.key == uh && submitInProgram(cmd, restrict_app);
            }, kept_pinfos);
        } else {
            auto it = cancel_cond_map.find(uh);
            if (it == cancel_cond_map.end()) {
                // unique_ptr makes this exception-safe: if emplace throws
                // bad_alloc, the CancelCond is destroyed; release() runs only
                // after the map took ownership.
                std::unique_ptr<CancelCond> cc(new CancelCond);
                cc->refs = 1;  // the map holds one ref
                cancel_cond_map.emplace(uh, cc.get());
                cc.release();
            }
            // Allocate the heap holder; initial refcount 1 belongs to the
            // caller (this function).  Bump for the cmd's ref before the
            // push so the cmd's ref is published atomically alongside the
            // cmd on the queue.
            count_ref = new CancelCountRef;
            count_ref->ROreference();
            Command cmd;
            cmd.cmd = IoCommand::Cancel;
            cmd.key = uh;
            cmd.cancel_count = count_ref;
            cmd.restrict_app = restrict_app;
            target->cmdq.push(std::move(cmd));
            // Bump submit_seq so the I/O thread's pre-poll catch-up covers
            // this Cancel; submit() does the same.  Without this, a queued
            // Cancel can be left with no pending notifier byte, leaving the
            // I/O thread blocked in kevent(-1) and waitCancel() hung.
            ++submit_seq;
            ++target->submit_seq;
            do_signal = true;
            // notify() does not block; notifying under m keeps the context alive until it returns
            target->notifier->notify();
        }
    }

    if (do_signal) {
        waitCancel(uh);
        rv = count_ref->count.load(std::memory_order_relaxed) > 0;
    }

    if (count_ref) {
        // Release caller's ref.  The cmd holds the other ref until it's
        // processed or abandoned; whichever side derefs last deletes.
        count_ref->deref();
    }

    if (!kept_pinfos.empty()) {
        rv = true;
        cancelTakenSubmits(kept_pinfos, uh, xsink);
    }

    // Autostop is handled by the I/O thread's main loop (cache is I/O-thread-only).
    // Worker threads must NOT check cache.empty() or send Quit — that's a data race.
    return rv;
}

bool AsyncIoControllerPriv::cancelByKeyOnIoThread(const std::string& uh, int own_idx, ExceptionSink* xsink,
        const AioAppRestriction& restrict_app) {
    // The calling I/O thread's own cache is searched directly unless a continuePoll() batch is running: the batch
    // holds raw spop_base / spop_obj pointers captured from the cache, and erasing + cleaning up an entry now would
    // leave the remaining batch entries with dangling pointers (a UAF on the next iteration's
    // needsWorkerDispatch()), so in that case a Cancel is queued to this thread's own cmdq and runs at the top of the
    // next iteration, after the batch has been discarded.
    //
    // Other I/O threads get a Cancel command and are not waited for: an I/O thread must never wait for another one,
    // as two I/O threads waiting for each other would deadlock (and waitCancel() would deadlock waiting for the
    // calling thread itself).  An operation found locally is canceled before returning; a queued Cancel is
    // fire-and-forget, so then the return value only means that the cancel was requested.
    bool rv = false;
    PollInfo direct_pinfo;
    bool direct_cancel = false;
    // the submission that a thread that reads no commands keeps until it starts again (qore#7311)
    std::vector<PollInfo> kept_pinfos;

    if (!inside_continue_poll_batch) {
        IoThreadContext& t = *io_threads[own_idx];
        auto it = t.cache.find(uh);
        if (it != t.cache.end() && opInProgram(it->second, restrict_app)) {
            rv = true;
            direct_cancel = true;
            ASYNC_IO_TRACE("cache.erase CANCEL_DIRECT key='%s' owner='%s'\n",
                uh.c_str(), it->second.owner.c_str());
            direct_pinfo = retireOp(t, it, xsink);
        }
    }

    {
        AutoLocker al(m);
        {
            for (size_t i = 0; i < io_threads.size(); ++i) {
                if (((int)i == own_idx && !inside_continue_poll_batch) || (direct_cancel && (int)i != own_idx)) {
                    continue;
                }
                IoThreadContext& tp = *io_threads[i];
                if (!readsCommands(tp)) {
                    // a thread past its last command drain, or stopped, admits the submission of the key that it
                    // keeps when it starts again: it is taken here
                    if (takeKeptSubmitsLocked(tp, [&uh, &restrict_app](const Command& cmd) {
                                return cmd.key == uh && submitInProgram(cmd, restrict_app);
                            }, kept_pinfos)) {
                        rv = true;
                    }
                    continue;
                }
                // found_count is not referenced from the cmd, because we return before the cmd is processed
                Command cmd;
                cmd.cmd = IoCommand::Cancel;
                cmd.key = uh;
                cmd.cancel_count = nullptr;
                cmd.restrict_app = restrict_app;
                tp.cmdq.push(std::move(cmd));
                ++submit_seq;
                ++tp.submit_seq;
                // notify() does not block; notifying under m keeps the context alive until it returns
                tp.notifier->notify();
                rv = true;
                ASYNC_IO_TRACE("cancelByKey DEFER key='%s' thread=%d\n", uh.c_str(), (int)i);
            }
        }
    }

    if (direct_cancel) {
        doCancelIntern(direct_pinfo, xsink);
        direct_pinfo.cleanup(xsink);
    }
    if (!kept_pinfos.empty()) {
        cancelTakenSubmits(kept_pinfos, uh, xsink);
    }
    return rv;
}

bool AsyncIoControllerPriv::cancelByKeyOnAllThreads(const std::string& uh, ExceptionSink* xsink,
        const AioAppRestriction& restrict_app) {
    // Send a Cancel command to every live I/O thread and wait until all have processed it.  A stopped thread's
    // cache is empty: a thread only stops by autostop once every cache is empty, or after its exit cleanup has
    // canceled its operations; the submissions that it keeps until it starts again are taken here (qore#7311).
    std::vector<IoThreadContext*> live_targets;
    AsyncOpCompletion* completion = nullptr;
    // the submissions that the threads that read no commands keep until they start again (qore#7311)
    std::vector<PollInfo> kept_pinfos;
    {
        AutoLocker al(m);
        // a thread past its last command drain, or stopped, admits the submission of the key that it keeps when it
        // starts again: it is taken here, also when no thread runs
        for (auto& tp : io_threads) {
            if (!readsCommands(*tp)) {
                takeKeptSubmitsLocked(*tp, [&uh, &restrict_app](const Command& cmd) {
                    return cmd.key == uh && submitInProgram(cmd, restrict_app);
                }, kept_pinfos);
            }
        }
        if (anyThreadRunning()) {
            for (auto& tp : io_threads) {
                if (readsCommands(*tp)) {
                    live_targets.push_back(tp.get());
                }
            }
            if (!live_targets.empty()) {
                completion = new AsyncOpCompletion((int)live_targets.size());
                for (auto* tp : live_targets) {
                    Command cmd;
                    cmd.cmd = IoCommand::Cancel;
                    cmd.key = uh;
                    cmd.restrict_app = restrict_app;
                    completion->ROreference();  // one ref per cmd
                    cmd.completion = completion;
                    tp->cmdq.push(std::move(cmd));
                    ++submit_seq;
                    ++tp->submit_seq;
                }
                // notify() does not block; notifying under m keeps the contexts alive until it returns
                for (auto* tp : live_targets) {
                    tp->notifier->notify();
                }
            }
        }
    }

    bool rv = !kept_pinfos.empty();
    if (!kept_pinfos.empty()) {
        cancelTakenSubmits(kept_pinfos, uh, xsink);
        // a child that a cancellation forked does not wait for the parent's threads (qore#7224)
        if (forked()) {
            return rv;
        }
    }
    if (!completion) {
        return rv;
    }

    {
        AutoLocker al(m);
        completion->waitForCompletion(m);
        if (completion->cancel_count.load(std::memory_order_relaxed) > 0) {
            rv = true;
        }
    }
    // Release the caller's ref outside the lock; an I/O thread may still hold a cmd ref
    completion->deref();
    return rv;
}

void AsyncIoControllerPriv::SyncExecCancel::prepare() {
    thread_idx = -1;
    if (!completion) {
        completion = new AsyncOpCompletion(0);
    }
    kept.reserve(1);
    if (!node) {
        // a command that waits here is no work of the module cleanup (see io_command_placeholder)
        IoCommandPlaceholderHelper placeholder;
        node = std::make_unique<MpscQueue<Command>::Node>();
    }
}

std::unique_ptr<AsyncIoControllerPriv::SyncExecCancel>& AsyncIoControllerPriv::syncExecCancelSlot() {
    static thread_local std::unique_ptr<SyncExecCancel> slot;
    return slot;
}

void AsyncIoControllerPriv::cancelSyncExec(SyncExecCancel& c, const QoreObject* spop_obj, ExceptionSink* xsink) {
    assert(c.thread_idx >= 0);
    AsyncOpCompletion* completion = nullptr;
    // nothing is allocated until the command is queued
    std::vector<PollInfo> kept;
    kept.swap(c.kept);
    // Returns the thread of the operation.  If the threads were replaced after the submission (setMaxIoThreads()), the
    // submission was canceled with its thread, which had stopped, and another thread, if any, has the index: it finds
    // no operation of the object
    auto thread = [&]() -> IoThreadContext* {
        return (size_t)c.thread_idx < io_threads.size() ? io_threads[c.thread_idx].get() : nullptr;
    };
    {
        AutoLocker al(m);
        IoThreadContext* t = thread();
        if (t && readsCommands(*t)) {
            completion = c.completion;
            c.completion = nullptr;
            completion->pending_threads.store(1, std::memory_order_relaxed);
            MpscQueue<Command>::Node* node = c.node.release();
            Command& cmd = node->data;
            cmd.cmd = IoCommand::Cancel;
            cmd.module_cleanup_delegate = commandModuleCleanupDelegation();
            cmd.cancel_spop_obj = spop_obj;
            completion->ROreference();  // the ref of the command
            cmd.completion = completion;
            t->cmdq.pushNode(node);
            ++submit_seq;
            ++t->submit_seq;
            // notify() does not block; notifying under m keeps the context alive until it returns
            t->notifier->notify();
        } else if (t) {
            // the thread would admit the submission that it keeps when it starts again (qore#7311)
            takeKeptSyncSubmitLocked(*t, c.key, spop_obj, kept);
        }
    }
#ifdef DEBUG
    // reports that the interrupted caller has given its operation up and waits for the I/O thread
    if (completion && qore_dbg_sync_exec_hold_armed.load(std::memory_order_relaxed)) {
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::SyncExecCancelQueued);
    }
#endif

    if (!kept.empty()) {
        try {
            cancelTakenSubmits(kept, c.key, xsink);
        } catch (const std::exception&) {
            // out of memory: the operation has never run and cannot run any more; its references are released
            for (PollInfo& pinfo : kept) {
                pinfo.cleanup(xsink);
            }
            if (!c.key.empty()) {
                AutoLocker al(m);
                signalCancelLocked(c.key);
            }
        }
    }
    // a child that a cancellation forked does not wait for the parent's threads (qore#7224)
    if (!forked()) {
        AutoLocker al(m);
        if (completion) {
            // also if the thread is stopping: it completes the command after it has canceled the operation
            completion->waitForCompletion(m);
        }
        // a stopping thread that reads no commands any more has ended the operation when its cancellations have ended
        for (IoThreadContext* t = thread(); t && inExitDrain(*t); t = thread()) {
#ifdef DEBUG
            if (dbg_sync_exec_exit_wait) {
                dbg_sync_exec_exit_wait();
            }
#endif
            exit_drain_cond.wait(m);
        }
    }
    if (completion) {
        // outside the lock; an I/O thread may still hold a cmd ref
        completion->deref();
    }
}

int AsyncIoControllerPriv::cancelByOwner(const QoreStringNode* owner, ExceptionSink* xsink) {
    if (checkForked("cancelByOwner", xsink)) {
        return -1;
    }
    std::string owner_str(owner->c_str());

    // sandboxed code cancels only the operations of its own Program (qore#7010); its cancel records the owner as
    // canceled (which refuses the owner's later submissions) only if it canceled an operation of its own, so that it
    // cannot refuse the submissions of other code with the same owner
    bool no_program = false;
    AioAppRestriction restrict_app = cancelRestriction(no_program);
    if (no_program) {
        return 0;
    }
    return cancelByOwnerIntern(owner_str, restrict_app, xsink);
}

int AsyncIoControllerPriv::cancelByOwnerIntern(const std::string& owner_str, const AioAppRestriction& restrict_app,
        ExceptionSink* xsink) {
    bool do_signal = false;
    int count = 0;
    std::vector<PollInfo> direct_pinfos;

    int cache_count = 0;

    // a thread that reads no commands (past its last command drain, or stopped) would never process the command: its
    // cache, and the submissions that it keeps until it starts again (qore#7311), are walked directly, and the owner
    // is recorded as canceled on it; the caller holds the lock
    auto cancel_on_idle_thread = [&](IoThreadContext& tp) {
        std::vector<std::string> keys;
        for (auto& [key, pinfo] : tp.cache) {
            if ((pinfo.owner == owner_str || pinfo.inherited_owner == owner_str) && opInProgram(pinfo, restrict_app)) {
                keys.push_back(key);
            }
        }
        for (auto& key : keys) {
            auto it = tp.cache.find(key);
            if (it != tp.cache.end() && (it->second.owner == owner_str || it->second.inherited_owner == owner_str)) {
                ASYNC_IO_TRACE("cache.erase CANCEL_BY_OWNER_DEAD_THREAD key='%s' owner='%s'\n", key.c_str(),
                    owner_str.c_str());
                direct_pinfos.push_back(tp.takeUnregisteredOp(it));
                ++cache_count;
            }
        }
        size_t kept = takeKeptSubmitsLocked(tp, [&owner_str, &restrict_app](const Command& cmd) {
            return (cmd.owner == owner_str || cmd.inherited_owner == owner_str) && submitInProgram(cmd, restrict_app);
        }, direct_pinfos);
        cache_count += (int)kept;
        // Record the current per-thread submit_seq so any SubmitOp already pushed (seq_at_push <= this) is
        // tombstoned, while subsequent submits (seq_at_push >) are accepted as fresh.
        // The record of a cancel restricted to the operations of an application is that application's (qore#7010):
        // it refuses only that application's submissions of the owner, also those that the thread keeps
        if (!restrict_app.restricted || !keys.empty() || kept) {
            int dead_seq = tp.submit_seq.load(std::memory_order_relaxed);
            auto& ci = tp.cancelled_owners[QoreCallDispatcher::ownerMarkKey(owner_str, restrict_app)];
            ci.ttl = 2;
            if (dead_seq > ci.seq) {
                ci.seq = dead_seq;
            }
        }
    };

    if (on_async_io_thread) {
        // I/O thread — process our OWN cache directly (I/O-thread-local
        // invariant), and dispatch CancelOwner commands to the other I/O
        // threads for their caches.  Previously this branch iterated and
        // erased from every io_threads[i]->cache without a lock, racing
        // against those threads' Phase 1/2/3 cache access.  Keep the
        // direct path for our own thread to avoid deadlocking on ourselves
        // (our cmdq isn't drained while we're executing this call).
        int my_idx = ownIoThreadIndex();

        // Shared completion for the fan-out.  Heap-allocated and
        // refcounted so it outlives both this caller and any late-
        // completing I/O thread cleanup path — see AsyncOpCompletion
        // docs for the UAF this avoids.  Set pending_threads to 0
        // initially; we bump it to the actual target count before
        // pushing cmds.  Caller holds one ref (the initial ref count);
        // each cmd pushed carries one additional ref.
        AsyncOpCompletion* completion = nullptr;

        // Dispatch CancelOwner to every LIVE remote I/O thread.  Dead
        // slots (tid==0) get their caches walked directly under m — a
        // cmd pushed to a dead cmdq would never be processed and
        // pending_threads would never drain, hanging the waiter.  The
        // current thread handles its own cache below.
        std::vector<IoThreadContext*> live_remote;
        bool wait_remote = false;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                for (size_t i = 0; i < io_threads.size(); ++i) {
                    if ((int)i == my_idx) {
                        continue;
                    }
                    IoThreadContext& tp = *io_threads[i];
                    // a thread past its last command drain has canceled its operations and would never process the
                    // command; its cache is walked like that of a stopped thread
                    if (readsCommands(tp)) {
                        live_remote.push_back(&tp);
                    } else {
                        cancel_on_idle_thread(tp);
                    }
                }
                if (!live_remote.empty()) {
                    completion = new AsyncOpCompletion((int)live_remote.size());
                    for (auto* tp : live_remote) {
                        Command cmd;
                        cmd.cmd = IoCommand::CancelOwner;
                        cmd.owner = owner_str;
                        cmd.restrict_app = restrict_app;
                        completion->ROreference();  // one ref per cmd
                        cmd.completion = completion;
                        ++submit_seq;
                        cmd.seq_at_push = ++tp->submit_seq;
                        tp->cmdq.push(std::move(cmd));
                    }
                    wait_remote = true;
                }
            } else {
                // no I/O thread of this controller runs (this is an I/O thread of another controller): every thread
                // is walked directly, as their kept submissions are admitted when they start again (qore#7311)
                for (size_t i = 0; i < io_threads.size(); ++i) {
                    if ((int)i != my_idx) {
                        cancel_on_idle_thread(*io_threads[i]);
                    }
                }
            }
        }
        if (wait_remote) {
            for (auto* tp : live_remote) {
                tp->notifier->notify();
            }
        }

        // Process our own cache directly — we own it, no lock needed.
        if (my_idx >= 0 && (size_t)my_idx < io_threads.size()) {
            IoThreadContext& tp = *io_threads[my_idx];
            std::vector<std::string> keys;
            for (auto& [key, pinfo] : tp.cache) {
                if ((pinfo.owner == owner_str || pinfo.inherited_owner == owner_str) && opInProgram(pinfo, restrict_app)) {
                    keys.push_back(key);
                }
            }
            for (auto& key : keys) {
                auto it = tp.cache.find(key);
                if (it != tp.cache.end()) {
                    ASYNC_IO_TRACE("cache.erase CANCEL_BY_OWNER_DIRECT key='%s' owner='%s'\n",
                        key.c_str(), owner_str.c_str());
                    direct_pinfos.push_back(retireOp(tp, it, xsink));
                    ++cache_count;
                }
            }
            // Match CancelOwner cmd semantics: record the owner as recently
            // cancelled so a racing SubmitOp on this thread is rejected.
            // Use the current per-thread submit_seq as the tombstone gate;
            // SubmitOps already pushed have seq_at_push <= this value and
            // are rejected, while later submits have seq_at_push > and
            // are accepted as fresh.
            //
            // A cancel restricted to the operations of an application (qore#7010) records the owner only on the
            // threads where it canceled one of them (here, in the command's handler and in the last drain of a
            // stopping thread): a submission of the owner by the same application that is queued to another I/O
            // thread, where it canceled nothing, is not refused.  This is not a refusal across applications (the
            // record is the application's), and it was so before the records were keyed by application
            if (!restrict_app.restricted || !keys.empty()) {
                int own_seq = tp.submit_seq.load(std::memory_order_relaxed);
                auto& ci = tp.cancelled_owners[QoreCallDispatcher::ownerMarkKey(owner_str, restrict_app)];
                ci.ttl = 2;
                if (own_seq > ci.seq) {
                    ci.seq = own_seq;
                }
            }
        }

        // Remote I/O threads' CancelOwner commands are not waited for: an
        // I/O thread must never wait for another one, as two I/O threads
        // waiting for each other would deadlock.  The returned count
        // therefore only includes the operations canceled on this thread
        // (and on stopped threads).  Drop the caller's ref; the commands
        // hold their own until processed or abandoned.
        (void)wait_remote;
        if (completion) {
            completion->deref();
        }
    } else {
        // Worker thread — push CancelOwner to every LIVE I/O thread
        // (tid != 0) and record the owner as cancelled on any dead-thread
        // contexts so a racing resubmit is rejected.  See cancelByProgram
        // for the same pattern / rationale: a blind push to dead slots
        // would strand the cmd in the dead cmdq and hang the waiter.
        AsyncOpCompletion* completion = nullptr;
        std::vector<IoThreadContext*> live_targets;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                for (auto& tp : io_threads) {
                    // a thread past its last command drain has canceled its operations and would never process the
                    // command; its cache is walked like that of a stopped thread (under m: startIntern() also takes
                    // it)
                    if (readsCommands(*tp)) {
                        live_targets.push_back(tp.get());
                    } else {
                        cancel_on_idle_thread(*tp);
                    }
                }
                if (!live_targets.empty()) {
                    completion = new AsyncOpCompletion((int)live_targets.size());
                    for (auto* tp : live_targets) {
                        Command cmd;
                        cmd.cmd = IoCommand::CancelOwner;
                        cmd.owner = owner_str;
                        cmd.restrict_app = restrict_app;
                        completion->ROreference();  // one ref per cmd
                        cmd.completion = completion;
                        // Bump submit_seq so the I/O thread's pre-poll
                        // catch-up covers this CancelOwner —
                        // see Cancel for details.  Capture the post-bump
                        // value so the I/O thread records it as the
                        // tombstone seq for the SubmitOp gate.
                        ++submit_seq;
                        cmd.seq_at_push = ++tp->submit_seq;
                        tp->cmdq.push(std::move(cmd));
                    }
                    do_signal = true;
                }
            } else {
                // no I/O thread runs: every thread is walked directly, as their kept submissions are admitted when
                // they start again (qore#7311)
                for (auto& tp : io_threads) {
                    cancel_on_idle_thread(*tp);
                }
            }
        }

        if (do_signal) {
            for (auto* tp : live_targets) {
                tp->notifier->notify();
            }
            {
                // Wait for all live I/O threads to complete
                AutoLocker al(m);
                completion->waitForCompletion(m);
                cache_count += completion->cancel_count.load(
                    std::memory_order_relaxed);
            }
            completion->deref();  // release caller ref
        } else if (completion) {
            completion->deref();
        }
    }

    count += cache_count;

    if (!direct_pinfos.empty()) {
        // Deliver cancel results directly (I/O thread — we own the cache)
        cancelTakenSubmits(direct_pinfos, std::string(), xsink);
        // a child that a cancellation forked does not take the controller's locks (qore#7224)
        if (forked()) {
            return count;
        }
    }

    // Check autostop
    {
        AutoLocker al(m);
        // Autostop handled by I/O thread main loop (cache is I/O-thread-only)
    }

    return count;
}

int AsyncIoControllerPriv::checkModuleCleanupNewWork(const char* method, bool timer, ExceptionSink* xsink) {
    // the work of an operation that the module cleanup canceled cannot start new asynchronous work: the cleanup would
    // cancel it in turn, and an onComplete() that submits its operation again or a timer that re-arms itself would
    // make the end of the process wait forever; nor can the work that the cleanup handed over add a timer after its
    // deadline (a timer callback that re-arms itself, a heartbeat), which would keep the cleanup waiting for its
    // callbacks; its operations are canceled when they are admitted after the deadline, and its tasks are waited for
    // (the delivery of a message that a connection received), and the cleanup itself can do all of it (a destructor
    // of the data of a module that it deletes after its deadline) (qore#7027)
    // nor can a task of the cleanup start a task after the deadline: a task that submits itself again would keep the
    // cleanup waiting for ever, as the cleanup waits for its tasks and does not cancel them
    if (!module_cleanup_async_callback && !((timer || qore_module_cleanup_task_running)
            && qore_module_cleanup_deadline_passed() && qore_module_cleanup_handed_over_work())) [[likely]] {
        return 0;
    }
    xsink->raiseException("ASYNC-IO-SHUTDOWN-ERROR", "AsyncIoController::%s(): the asynchronous I/O controller "
        "accepts no new work from %s at the end of the process", method, module_cleanup_async_callback
            ? "the work of an operation that the module cleanup canceled"
            : "the work of the module cleanup after its deadline");
    return -1;
}

std::string AsyncIoControllerPriv::moduleCleanupOpName(const PollInfo& pinfo) {
    std::string name = pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "poll operation";
    if (!pinfo.owner.empty()) {
        name += " (owner '";
        name += pinfo.owner;
        name += "')";
    }
    return name;
}

size_t AsyncIoControllerPriv::cancelModuleCleanupUncounted(bool deadline, std::vector<std::string>* names,
        ExceptionSink* xsink) {
    assert(!on_async_io_thread);
    if (forked()) {
        return 0;
    }
    // the destructors that the cancels below run when they release the references of the timers and operations cannot
    // start new asynchronous work, which the cleanup would wait for in turn (see checkModuleCleanupNewWork())
    ModuleCleanupAsyncCallbackHelper canceled_work(true);
    size_t canceled = 0;
    // the timers are canceled first, before the command round-trip below: a timer that fires meanwhile is dispatched
    // by its I/O thread before it processes the next command, so its callback is counted (when it is queued) before
    // the round-trip ends, and the cleanup sees it when it checks its count after this call
    {
        std::vector<int64_t> timer_ids;
        {
            AutoLocker al(m);
            for (auto& [id, tinfo] : timer_info_map) {
                if (async_io_module_cleanup_cancel_match(tinfo.sandbox_ctx, deadline)) {
                    timer_ids.push_back(id);
                }
            }
        }
#ifdef DEBUG
        // a timer that has fired and was held by the test hook is dispatched now, after the scan
        qore_dbg_module_cleanup_drain_point(QDMCDP_AFTER_TIMER_SCAN);
#endif
        for (int64_t id : timer_ids) {
            if (cancelTimerForModuleCleanup(id, xsink)) {
                ++canceled;
            }
        }
    }
#ifdef DEBUG
    // a step result that the test hook held is sent now, before the round-trip below
    qore_dbg_module_cleanup_drain_point(QDMCDP_BEFORE_CANCEL_ROUND);
#endif
    std::vector<PollInfo> cancel_pinfos;
    AsyncOpCompletion* completion = nullptr;
    std::vector<IoThreadContext*> live_targets;
    {
        AutoLocker al(m);
        for (auto& tp : io_threads) {
            if (readsCommands(*tp)) {
                live_targets.push_back(tp.get());
                continue;
            }
            // a thread that does not read commands: its operations are taken here
            std::vector<std::string> keys;
            for (auto& [key, pinfo] : tp->cache) {
                // the cleanup wait in which any prior wake was made ends here (qore#10187)
                pinfo.module_cleanup_woken = false;
                if (async_io_module_cleanup_cancel_match(pinfo.sandbox_ctx, deadline)) {
                    keys.push_back(key);
                }
            }
            for (auto& key : keys) {
                auto it = tp->cache.find(key);
                if (it != tp->cache.end()) {
                    cancel_pinfos.push_back(tp->takeUnregisteredOp(it));
                }
            }
            // and the submissions that it keeps until it starts again, which it would admit then (qore#7311)
            takeKeptSubmitsLocked(*tp, [deadline](const Command& cmd) {
                return async_io_module_cleanup_cancel_match(cmd.submit_sandbox_ctx, deadline);
            }, cancel_pinfos);
        }
        if (!live_targets.empty()) {
            completion = new AsyncOpCompletion((int)live_targets.size());
            for (auto* tp : live_targets) {
                Command cmd;
                cmd.cmd = IoCommand::CancelByProgram;
                // no Program: the operations of work of the cleanup that it does not count, or at its deadline all
                // that it has not canceled
                cmd.pgm = nullptr;
                cmd.module_cleanup_deadline = deadline;
                completion->ROreference();  // one ref per cmd
                cmd.completion = completion;
                tp->cmdq.push(std::move(cmd));
                ++submit_seq;
                ++tp->submit_seq;
            }
        }
    }
    if (completion) {
        for (auto* tp : live_targets) {
            tp->notifier->notify();
        }
        {
            AutoLocker al(m);
            completion->waitForCompletion(m);
            for (auto& p : completion->cancel_pinfos) {
                cancel_pinfos.push_back(std::move(p));
            }
            completion->cancel_pinfos.clear();
            if (names) {
                try {
                    names->insert(names->end(), completion->in_flight_names.begin(),
                        completion->in_flight_names.end());
                } catch (std::bad_alloc&) {
                    // the operations are canceled without their names
                }
            }
        }
        canceled += completion->in_flight_canceled.load(std::memory_order_relaxed);
        completion->deref();
    }
    // canceled on the thread of the cleanup: each operation gets a counted context (applyModuleCleanupCancel()), and
    // its onComplete() is work that the cleanup waits for
    size_t rv = canceled + cancel_pinfos.size();
    if (names) {
        try {
            for (auto& pinfo : cancel_pinfos) {
                names->push_back(moduleCleanupOpName(pinfo));
            }
        } catch (std::bad_alloc&) {
            // the operations are canceled without their names
        }
    }
    for (auto& pinfo : cancel_pinfos) {
        doCancelIntern(pinfo, xsink);
        // a child that an abort() or a destructor forked does not touch the parent's operations (qore#7224)
        if (forked()) {
            return rv;
        }
        pinfo.cleanup(xsink);
        if (forked()) {
            return rv;
        }
    }
    return rv;
}

size_t qore_async_io_cancel_module_cleanup_uncounted(bool deadline, std::vector<std::string>* names) {
    ExceptionSink xsink;
    AsyncIoControllerPriv* ctrl = qore_get_async_io_controller_if_exists();
    if (!ctrl) {
        return 0;
    }
    size_t rv = ctrl->cancelModuleCleanupUncounted(deadline, names, &xsink);
    ctrl->deref(&xsink);
    return rv;
}

AsyncIoControllerPriv::CancelByProgramScope::CancelByProgramScope(AsyncIoControllerPriv* ctrl) : ctrl(ctrl) {
    AutoLocker al(ctrl->m);
    ++ctrl->cancel_by_program_scopes;
}

AsyncIoControllerPriv::CancelByProgramScope::~CancelByProgramScope() {
    // the lock can be held by a thread that does not exist in a forked child, which leaves the controller as it is
    // (see forked())
    if (ctrl->forked()) {
        return;
    }
    // nothing here allocates, as a destructor must not throw; the dispatchers are stopped already, by the stop() that
    // retired them, and their destructor takes no lock
    AutoLocker al(ctrl->m);
    if (--ctrl->cancel_by_program_scopes) {
        return;
    }
    for (QoreCallDispatcher* cd : ctrl->retired_dispatchers) {
        delete cd;
    }
    ctrl->retired_dispatchers.clear();
}

void AsyncIoControllerPriv::markProgramNoFail(QoreProgram* pgm, ExceptionSink* xsink) noexcept {
    remarkProgram(pgm, xsink);
}

bool AsyncIoControllerPriv::isCancelingProgram(QoreProgram* pgm) {
    if (forked()) {
        // the lock can be held by a thread that does not exist in this process
        return false;
    }
    AutoLocker al(m);
    return canceling_programs.count(pgm) > 0;
}

void AsyncIoControllerPriv::cancelByProgram(QoreProgram* pgm, ExceptionSink* xsink) {
    if (forked()) {
        // nothing of the Program runs in this controller in this process (see forked())
        return;
    }
    // a dispatcher that a stop() replaces during this call is deleted when the last call on any thread returns
    CancelByProgramScope cancel_scope(this);

    // a dispatcher made during this call is created marked for the Program (see ensureCallDispatcher()), so that no
    // worker runs an item of the Program that a delivery below queues on a dispatcher that replaced the marked one
    // before the call marks it again (qore#7311); recorded before the first mark below, and for the whole call.  The
    // record cannot fail, as the marks cannot (see markProgramNoFail()): a failure to allocate ends the process
    struct CancelingProgram {
        AsyncIoControllerPriv* ctrl;
        QoreProgram* pgm;

        CancelingProgram(AsyncIoControllerPriv* ctrl, QoreProgram* pgm) noexcept : ctrl(ctrl), pgm(pgm) {
            AutoLocker al(ctrl->m);
            ++ctrl->canceling_programs[pgm];
        }

        ~CancelingProgram() {
            // the lock can be held by a thread that does not exist in a forked child (see forked())
            if (ctrl->forked()) {
                return;
            }
            AutoLocker al(ctrl->m);
            auto i = ctrl->canceling_programs.find(pgm);
            if (i != ctrl->canceling_programs.end() && !--i->second) {
                ctrl->canceling_programs.erase(i);
            }
        }
    } canceling_program(this, pgm);

    // stop() keeps the dispatcher, which holds the Program's mark, until this call has ended (qore#6703)
    struct ProgramCancelGuard {
        AsyncIoControllerPriv* ctrl;
        bool active;
        AsyncIoProgramCancelFrame frame;

        ProgramCancelGuard(AsyncIoControllerPriv* ctrl) : ctrl(ctrl), active(!on_async_io_thread),
                frame{ctrl, program_cancel_top} {
            if (active) {
                AutoLocker al(ctrl->m);
                ++ctrl->active_program_cancels;
                program_cancel_top = &frame;
            }
        }

        ~ProgramCancelGuard() {
            if (active) {
                program_cancel_top = frame.prev;
                // the lock can be held by a thread that does not exist in a forked child (see forked())
                if (ctrl->forked()) {
                    return;
                }
                AutoLocker al(ctrl->m);
                --ctrl->active_program_cancels;
                ctrl->program_cancels_cond.broadcast();
            }
        }
    } program_cancel_guard(this);

    // marks the Program in the current dispatcher, which also discards its queued items.  A discarded step's result is
    // what a deferred cancellation below waits for, so a failure to allocate here ends the process, as it does on a
    // callback worker, and does not leave this call waiting forever (qore#6703)
    auto mark_program = [&](ExceptionSink* mark_xsink) {
        markProgramNoFail(pgm, mark_xsink);
    };

    // Mark the program as shutting down in the call dispatcher FIRST.
    // This ensures any worker that picks up a callback for this program
    // will silently discard it, even if the callback was dispatched after
    // our flush.  This eliminates the race between flushCallbacks() returning
    // and ptid being set in waitForTerminationAndClear().
    //
    // markProgramShuttingDown() also drops already-queued items in the same
    // critical section, so a worker cannot pop a pgm-owned item whose spop_obj
    // is about to be torn down by the program's class-cleanup path (which
    // would crash in the worker's deref sequence at workerLoop+0x3c6).
    mark_program(xsink);
    // the mark releases the items that it drops, whose destructors can fork: the child does not go on with the
    // cancellation, which waits for the parent's threads and takes the controller's locks (qore#7224)
    if (forked()) {
        return;
    }

    // Cancel cache operations whose callbacks belong to this program.
    // The cache is I/O-thread-only state, so we must send a synchronous command
    // to each I/O thread to iterate and collect matching entries.
    // The caller (program cleanup thread) then delivers cancel results while
    // type info is still valid.
    std::vector<PollInfo> cancel_pinfos;
    // the operations whose step was in flight, handed back by their I/O threads
    std::vector<PollInfo> deferred_pinfos;

    if (on_async_io_thread) {
        // I/O thread — process our OWN cache directly and dispatch
        // CancelByProgram commands to other I/O threads for theirs.
        // Previously this branch iterated every io_threads[i]->cache
        // without a lock, racing against those threads' Phase 1/2/3
        // cache access.  Own-cache access is safe (I/O-thread-local
        // invariant); remote caches must go through cmdq.
        int my_idx = ownIoThreadIndex();

        // Shared completion (ref-counted; outlives both this caller
        // and any late cleanup path).  live_remote I/O threads append
        // their pinfos into completion->cancel_pinfos under
        // completion->pinfos_lock.
        AsyncOpCompletion* completion = nullptr;

        // Dispatch CancelByProgram to every LIVE remote I/O thread; walk
        // dead remote caches directly under m.  Mirrors cancelByOwner
        // above — see that comment for the dead-cmdq-hang rationale.
        std::vector<IoThreadContext*> live_remote;
        bool wait_remote = false;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                for (size_t i = 0; i < io_threads.size(); ++i) {
                    if ((int)i == my_idx) {
                        continue;
                    }
                    IoThreadContext& tp = *io_threads[i];
                    // a thread past its last command drain has canceled its operations and would never process the
                    // command; its cache is walked like that of a stopped thread
                    if (readsCommands(tp)) {
                        live_remote.push_back(&tp);
                    } else {
                        std::vector<std::string> keys;
                        for (auto& [key, pinfo] : tp.cache) {
                            if (pinfo.spop_obj
                                    && pinfo.spop_obj->getProgram() == pgm) {
                                keys.push_back(key);
                            }
                        }
                        for (auto& key : keys) {
                            auto it = tp.cache.find(key);
                            if (it != tp.cache.end()) {
                                ASYNC_IO_TRACE("cache.erase CANCEL_BY_PROGRAM_DEAD_THREAD "
                                    "key='%s' owner='%s'\n",
                                    key.c_str(), it->second.owner.c_str());
                                cancel_pinfos.push_back(tp.takeUnregisteredOp(it));
                            }
                        }
                        // and the submissions that it keeps until it is started again (qore#7225)
                        takeProgramSubmitsLocked(tp, pgm, cancel_pinfos);
                    }
                }
                if (!live_remote.empty()) {
                    completion = new AsyncOpCompletion((int)live_remote.size());
                    for (auto* tp : live_remote) {
                        Command cmd;
                        cmd.cmd = IoCommand::CancelByProgram;
                        cmd.pgm = pgm;
                        completion->ROreference();  // one ref per cmd
                        cmd.completion = completion;
                        tp->cmdq.push(std::move(cmd));
                        ++submit_seq;
                        ++tp->submit_seq;
                    }
                    wait_remote = true;
                }
            } else {
                // no I/O thread of this controller runs (this is an I/O thread of another controller): every
                // thread's cache and kept submissions are walked directly, as in the worker branch (qore#7225)
                for (auto& tp : io_threads) {
                    std::vector<std::string> keys;
                    for (auto& [key, pinfo] : tp->cache) {
                        if (pinfo.spop_obj && pinfo.spop_obj->getProgram() == pgm) {
                            keys.push_back(key);
                        }
                    }
                    for (auto& key : keys) {
                        auto it = tp->cache.find(key);
                        if (it != tp->cache.end()) {
                            cancel_pinfos.push_back(tp->takeUnregisteredOp(it));
                        }
                    }
                    takeProgramSubmitsLocked(*tp, pgm, cancel_pinfos);
                }
            }
        }
        if (wait_remote) {
            for (auto* tp : live_remote) {
                tp->notifier->notify();
            }
        }

        if (my_idx >= 0 && (size_t)my_idx < io_threads.size()) {
            IoThreadContext& tp = *io_threads[my_idx];
            std::vector<std::string> keys;
            for (auto& [key, pinfo] : tp.cache) {
                if (pinfo.spop_obj && pinfo.spop_obj->getProgram() == pgm) {
                    keys.push_back(key);
                }
            }
            for (auto& key : keys) {
                auto it = tp.cache.find(key);
                if (it != tp.cache.end()) {
                    ASYNC_IO_TRACE("cache.erase CANCEL_BY_PROGRAM_DIRECT key='%s' owner='%s'\n",
                        key.c_str(), it->second.owner.c_str());
                    PollInfo pinfo_copy = retireOp(tp, it, xsink);
                    bool in_flight = pinfo_copy.continue_poll_in_flight;
                    if (in_flight) {
                        // Worker is currently running continuePoll for this
                        // op — defer doCancelIntern until ContinuePollResult
                        // arrives.  waitForProgramIdle() alone is insufficient
                        // because active_per_program[pgm] only increments when
                        // a worker pops the item, not when it is enqueued, so
                        // a dispatched-but-not-yet-popped continuePoll would
                        // race with the caller's Phase-3 doCancelIntern.
                        uint64_t op_id = pinfo_copy.op_id;
                        // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                        // (see applyModuleCleanupCancel())
                        applyModuleCleanupCancel(pinfo_copy);
                        tp.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                    } else {
                        cancel_pinfos.push_back(std::move(pinfo_copy));
                    }
                }
            }
        }

        if (wait_remote) {
            {
                AutoLocker al(m);
                completion->waitForCompletion(m);
                // Merge remote-thread pinfos into our accumulator.
                // Access is safe here: all live_remote threads have
                // already done their appends (done==true implies last
                // completeOne ran).  No further appenders exist.
                for (auto& p : completion->cancel_pinfos) {
                    cancel_pinfos.push_back(std::move(p));
                }
                completion->cancel_pinfos.clear();
            }
            // the cancellations deferred until the results of the operations' steps are not waited for on an I/O
            // thread: only this thread runs those of its own operations, and the remote I/O thread that runs one can
            // itself wait for this one in a cancellation of its own (the caller on another thread waits for them; see
            // below; qore#6703)
            completion->deref();  // release caller ref
        } else if (completion) {
            completion->deref();
        }
    } else {
        // Worker thread — send CancelByProgram to every LIVE I/O thread
        // (tid != 0) and access the dead-thread caches directly under the
        // main mutex.  With QORE_IO_THREADS > 1, one thread can autostop
        // (tid → 0) while others are still running, so anyThreadRunning()
        // returns true but a blind push to every io_threads[] slot would
        // strand the cmd in the dead slot's cmdq forever — pending_threads
        // would never reach 0 and cancelByProgram would hang indefinitely.
        bool do_signal = false;
        AsyncOpCompletion* completion = nullptr;
        std::vector<IoThreadContext*> live_targets;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                for (auto& tp : io_threads) {
                    // a thread past its last command drain has canceled its operations and would never process the
                    // command; its cache is walked like that of a stopped thread
                    if (readsCommands(*tp)) {
                        live_targets.push_back(tp.get());
                    } else {
                        // Dead thread — scan its cache directly.  Safe while
                        // tid==0 holding m: startIntern() is the only way
                        // for it to come back to life and also takes m.
                        std::vector<std::string> keys;
                        for (auto& [key, pinfo] : tp->cache) {
                            if (pinfo.spop_obj
                                    && pinfo.spop_obj->getProgram() == pgm) {
                                keys.push_back(key);
                            }
                        }
                        for (auto& key : keys) {
                            auto it = tp->cache.find(key);
                            if (it != tp->cache.end()) {
                                ASYNC_IO_TRACE("cache.erase CANCEL_BY_PROGRAM_DEAD_THREAD "
                                    "key='%s' owner='%s'\n",
                                    key.c_str(), it->second.owner.c_str());
                                cancel_pinfos.push_back(tp->takeUnregisteredOp(it));
                            }
                        }
                        // and the submissions that it keeps until it is started again (qore#7225)
                        takeProgramSubmitsLocked(*tp, pgm, cancel_pinfos);
                    }
                }
                if (!live_targets.empty()) {
                    completion = new AsyncOpCompletion((int)live_targets.size());
                    for (auto* tp : live_targets) {
                        Command cmd;
                        cmd.cmd = IoCommand::CancelByProgram;
                        cmd.pgm = pgm;
                        cmd.wait_deferred = true;
                        completion->ROreference();  // one ref per cmd
                        cmd.completion = completion;
                        tp->cmdq.push(std::move(cmd));
                        // Bump submit_seq so the I/O thread's pre-poll
                        // catch-up covers this CancelByProgram —
                        // see Cancel for details.
                        ++submit_seq;
                        ++tp->submit_seq;
                    }
                    do_signal = true;
                }
            } else {
                // I/O thread not running — direct access is safe
                for (auto& tp : io_threads) {
                    std::vector<std::string> keys;
                    for (auto& [key, pinfo] : tp->cache) {
                        if (pinfo.spop_obj && pinfo.spop_obj->getProgram() == pgm) {
                            keys.push_back(key);
                        }
                    }
                    for (auto& key : keys) {
                        auto it = tp->cache.find(key);
                        if (it != tp->cache.end()) {
                            ASYNC_IO_TRACE("cache.erase CANCEL_BY_PROGRAM_STOPPED key='%s' owner='%s'\n",
                                key.c_str(), it->second.owner.c_str());
                            cancel_pinfos.push_back(tp->takeUnregisteredOp(it));
                        }
                    }
                    // and the submissions that it keeps until it is started again (qore#7225)
                    takeProgramSubmitsLocked(*tp, pgm, cancel_pinfos);
                }
            }
        }

        if (do_signal) {
            for (auto* tp : live_targets) {
                tp->notifier->notify();
            }
#ifdef DEBUG
            // a test orders this call's commands against the commands of a stopping thread
            dbgTakeCancelPause(DBG_CANCEL_PROGRAM_SENT);
#endif
#ifdef DEBUG
            // test hook: the commands have been queued
            if (dbg_cancel_by_program_queued) {
                dbg_cancel_by_program_queued();
            }
#endif
            // Wait for all live I/O threads to complete the command
            {
                AutoLocker al(m);
                completion->waitForCompletion(m);
                for (auto& p : completion->cancel_pinfos) {
                    cancel_pinfos.push_back(std::move(p));
                }
                completion->cancel_pinfos.clear();
            }
            // an operation whose step was in flight can be canceled once the step's result reaches its I/O thread,
            // which hands it back here: it is canceled below, while the Program is still marked as shutting down, as
            // the Program's other operations are, and not after the Program is torn down (qore#6703); a dispatcher
            // created since the first mark is marked before the wait, so that no new step of the Program starts
            mark_program(xsink);
            // the mark releases the items that it drops, whose destructors can fork: the child does not go on with the
            // cancellation, which waits for the parent's threads and takes the controller's locks (qore#7224)
            if (forked()) {
                return;
            }
#ifdef DEBUG
            // a worker sends a step's result before it leaves the Program; a test that holds the result lets it go
            // now, as nothing else can end this wait; holding ends first, so that a step that ends later is not held
            if (completion->hasDeferred()) {
                dbgHoldStepResults(false);
                dbgReleaseHeldStepResults(xsink);
            }
#endif
            completion->waitDeferred();
            {
                AutoLocker al2(completion->pinfos_lock);
                deferred_pinfos.swap(completion->deferred_pinfos);
            }
#ifdef DEBUG
            // a test checks what the I/O thread did at the hand-back before this thread cancels the operation
            if (!deferred_pinfos.empty()) {
                dbgTakeCancelPause(DBG_CANCEL_BEFORE_HANDED_BACK);
            }
#endif
            completion->deref();
        } else if (completion) {
            completion->deref();
        }

        // a thread past its last command drain cancels the operations that it held, which no command reaches: this
        // waits for it while the Program is marked, so that what it dispatches for the Program is discarded (qore#6703)
        {
            AutoLocker al(m);
            while (anyThreadInExitDrain()) {
                exit_drain_cond.wait(m);
            }
        }
    }

    // Wait for in-flight callbacks belonging to this program to complete.
    // Uses per-program tracking instead of global waitForIdle() to avoid
    // deadlock when the caller holds a lock that other programs' callbacks need.
    // The I/O thread may have dispatched onComplete/onPollComplete callbacks
    // before cancelByProgram ran; those must complete while ptid is not set.
    {
        QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
        if (cd) {
            cd->waitForProgramIdle(pgm);
        }
    }

    // Re-mark the program if the dispatcher was lazily created by the I/O
    // thread since our initial mark (handles the case where call_dispatcher
    // was null at the start but created during Phase 2 processing).  Also
    // drains any items that were enqueued onto the lazily-created dispatcher
    // before the I/O thread observed the original mark.
    mark_program(xsink);
    // the mark releases the items that it drops, whose destructors can fork: the child does not go on with the
    // cancellation, which waits for the parent's threads and takes the controller's locks (qore#7224)
    if (forked()) {
        return;
    }

    // Deliver cancel results while program type info is still valid.
    // The cleanup callback runs BEFORE ptid is set, so call_dispatcher
    // workers can safely call evalMethod on the Program's objects.
    // an abort() run here can replace the dispatcher, which holds the mark, by calling stop(), and a result delivered
    // after it then goes to a new dispatcher: the Program is marked again on the current one after each cancellation,
    // which also drops what was queued there; no dispatcher is created for this
    // each operation runs with an empty exception sink: an exception pending from the release of one operation would
    // make the call of the next one's abort() return at once.  The exceptions are kept in a sink managed outside of
    // Qore until the operations have been canceled, as an exception counted as active on the thread would change what
    // the next abort() does (a transaction helper would roll back, for one), and given to the caller on every exit
    AsyncIoHeldExceptions held_exceptions(xsink);
    // one sink for all the operations, as assimilating it leaves it empty: no sink is allocated per operation
    ExceptionSink op_xsink;
    for (auto& pinfo : cancel_pinfos) {
        doCancelIntern(pinfo, &op_xsink);
        // a child that the abort() forked does not release the parent's operation (qore#7224)
        if (forked()) {
            held_exceptions.add(op_xsink);
            return;
        }
        pinfo.cleanup(&op_xsink);
        // a forked child has no dispatcher or locks of its own, and does not cancel the parent's operations
        const bool in_child = forked();
        if (!in_child) {
            mark_program(&op_xsink);
        }
        held_exceptions.add(op_xsink);
        if (in_child) {
            return;
        }
    }
    // the module cleanup runs the onComplete() of a module's operation whose step it waited for here, before it
    // destroys the module's data: a worker's would be discarded under the mark, and the result of a cancellation made
    // by the cleanup reaches the module (qore#6510)
    const bool inline_on_complete = !deferred_pinfos.empty() && commandModuleCleanupDelegation()
        && qore_program_has_module_lifetime(pgm);
    for (auto& pinfo : deferred_pinfos) {
        cancelHandedBack(pinfo, inline_on_complete, &op_xsink);
        const bool in_child = forked();
        if (!in_child) {
            mark_program(&op_xsink);
        }
        held_exceptions.add(op_xsink);
        if (in_child) {
            return;
        }
    }

    // Wait again for any callbacks triggered by the cancel delivery above.
    if (!cancel_pinfos.empty() || !deferred_pinfos.empty()) {
        QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
        if (cd) {
            cd->waitForProgramIdle(pgm);
        }
    }

    // Clear the shutting-down mark — after this point, ptid will be set
    // and incThreadCount provides the definitive guard.  Clearing prevents
    // the set from growing unboundedly across many program lifetimes.  The exceptions of the releases that this runs
    // follow those held above, which stay held so that they are not active while the destructors run
    {
        QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
        if (cd) {
            cd->clearProgramShuttingDown(pgm, &op_xsink);
            held_exceptions.add(op_xsink);
        }
    }
}

void AsyncIoControllerPriv::remarkProgram(QoreProgram* pgm, ExceptionSink* xsink) {
    // a dispatcher that replaces the marked one while it is marked (a stop() and a delivery in a destructor that the
    // mark runs) is marked as well; each iteration marks a new dispatcher, which only such a destructor creates
    QoreCallDispatcher* marked = nullptr;
    while (true) {
        QoreCallDispatcher* cd = call_dispatcher.load(std::memory_order_acquire);
        if (!cd || cd == marked) {
            break;
        }
        cd->markProgramShuttingDown(pgm, xsink);
        marked = cd;
    }
}

void AsyncIoControllerPriv::wakeSocketAfterClose(const std::string& sock_hash, AbstractPollableIoObjectBase* sock) {
    // all operations on one socket run on the thread it is registered on or the one its route key selects (see
    // getSocketThreadIndexes()), so no other I/O thread can retain a waiter on the removed descriptor
    std::vector<int> targets;
    if (sock) {
        try {
            targets = getSocketThreadIndexes(sock, sock_hash);
        } catch (const std::bad_alloc&) {
            // no memory: every thread is woken, as without the socket
            sock = nullptr;
        }
    }

    // Cancellation and descriptor close are separate controller commands. An
    // operation submitted between them can already be waiting in epoll/kqueue
    // when close removes its fd. The kernel does not report that removal as
    // readiness, so explicitly schedule the closed socket once more. Existing
    // generation validation then delivers SOCKET-CLOSED to the waiting caller.
    // Only the threads that can run operations of the socket are woken (all of
    // them without the socket); no I/O thread may retain a waiter on the
    // removed descriptor.
    const bool cleanup_wake = commandModuleCleanupDelegation();
    IoThreadContext* self_tp = nullptr;
    {
        AutoLocker al(m);
        if (shutting_down) {
            return; // teardown already completes all outstanding operations
        }
        int tid = q_gettid();
        for (size_t i = 0; i < io_threads.size(); ++i) {
            auto& tp = io_threads[i];
            if (sock && std::find(targets.begin(), targets.end(), static_cast<int>(i)) == targets.end()) {
                continue;
            }
            if (!tp->running.load(std::memory_order_acquire)) {
                continue;
            }
            // Match the actual thread, since another controller can have the same
            // thread index. Only the owning thread may change this set directly.
            if (tp->tid == tid) {
                tp->recordWake(sock_hash);
                self_tp = tp.get();
                continue;
            }
            std::unique_ptr<MpscQueue<Command>::Node> node = makeWakeCommand(sock_hash);
            if (node) {
                node->data.module_cleanup_delegate = cleanup_wake;
            }
            queueWakeLocked(*tp, std::move(node));
        }
    }
    // Note the wake outside lock m: self_tp is owned by the calling I/O thread
    if (self_tp && cleanup_wake) {
        noteModuleCleanupWake(*self_tp, sock_hash);
    }
}

#ifdef DEBUG
bool AsyncIoControllerPriv::dbgWaitWorkersIdle(int timeout_ms, int64_t& on_complete_dispatched) {
    on_complete_dispatched = 0;
    // the controller is referenced so that its dispatcher cannot be deleted while it is waited for (see
    // flushCallbacks())
    ref();
    struct Unref {
        AsyncIoControllerPriv* ctrl;
        ~Unref() {
            ExceptionSink xsink;
            ctrl->deref(&xsink);
        }
    } unref{this};
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (!cd) {
        return true;
    }
    bool idle = cd->dbgWaitAllIdle(timeout_ms);
    on_complete_dispatched = cd->dbgOnCompleteDispatched();
    return idle;
}

int64_t AsyncIoControllerPriv::dbgOnCompleteDispatched() {
    // read under the lock: a stop of the controller deletes its dispatcher after taking it under the lock
    AutoLocker al(m);
    QoreCallDispatcher* cd = call_dispatcher;
    return cd ? cd->dbgOnCompleteDispatched() : 0;
}

size_t AsyncIoControllerPriv::dbgWakeAllSockets() {
    std::vector<std::string> hashes;
    {
        AutoLocker al(sock_route_lock);
        hashes.reserve(sock_to_thread.size());
        for (const auto& [hash, idx] : sock_to_thread) {
            hashes.push_back(hash);
        }
    }
    for (const std::string& hash : hashes) {
        wakeSocket(hash);
    }
    return hashes.size();
}

bool AsyncIoControllerPriv::dbgParkIoThreads(int timeout_ms) {
    {
        AutoLocker al(dbg_park_m);
        dbg_park.store(true, std::memory_order_release);
        // wakes the threads that wait for a park to start (see dbgWaitParkPending())
        dbg_park_cond.broadcast();
    }
    // the threads that run are counted and woken under m, which keeps their contexts alive (see wakeSocket()); a
    // thread that is blocked in its poll wakes and parks at the top of its loop; one that acknowledged the
    // notification with the commands of its iteration sees the flag before it polls (see ioThread())
    int running = 0;
    {
        AutoLocker al(m);
        for (auto& t : io_threads) {
            if (t->running.load(std::memory_order_acquire)) {
                ++running;
                t->notifier->notify();
            }
        }
    }
    int64 deadline_us = q_get_monotonic_us() + (int64)timeout_ms * 1000;
    AutoLocker al(dbg_park_m);
    while (dbg_parked < running) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            break;
        }
        dbg_park_cond.wait2(dbg_park_m, (remaining_us + 999) / 1000);
    }
    if (dbg_parked < running) {
        dbg_park.store(false, std::memory_order_release);
        dbg_park_cond.broadcast();
        return false;
    }
    return true;
}

bool AsyncIoControllerPriv::dbgWaitParkPending(int64 timeout_ms) {
    // a timeout beyond a year is a year, so that the deadline cannot overflow
    int64 deadline_us = q_get_monotonic_us() + std::min(timeout_ms, (int64)365 * 86400 * 1000) * 1000;
    AutoLocker al(dbg_park_m);
    while (!dbg_park.load(std::memory_order_acquire)) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return false;
        }
        dbg_park_cond.wait2(dbg_park_m, (remaining_us + 999) / 1000);
    }
    return true;
}

void AsyncIoControllerPriv::dbgUnparkIoThreads() {
    AutoLocker al(dbg_park_m);
    dbg_park.store(false, std::memory_order_release);
    dbg_park_cond.broadcast();
}

void AsyncIoControllerPriv::dbgParkIoThread() {
    AutoLocker al(dbg_park_m);
    if (!dbg_park.load(std::memory_order_acquire)) {
        return;
    }
    ++dbg_parked;
    dbg_park_cond.broadcast();
    while (dbg_park.load(std::memory_order_acquire)) {
        dbg_park_cond.wait(dbg_park_m);
    }
    --dbg_parked;
}
#endif

#ifdef DEBUG
std::atomic<bool> qore_dbg_close_wake_push_fails{false};
std::atomic<bool> qore_dbg_close_wake_drain_fails{false};
std::atomic<int> qore_dbg_close_wake_all_fails{0};
std::atomic<bool> qore_dbg_wake_command_fails{false};
std::atomic<bool> qore_dbg_wake_record_fails{false};
#endif

std::function<void()> AsyncIoControllerPriv::makeCloseWake(IoThreadContext& t, const std::string& sock_hash) {
    if (!t.close_wakes) {
        t.close_wakes = std::make_shared<CloseWakeQueue>(t.notifier);
    }
    std::shared_ptr<CloseWakeQueue> q = t.close_wakes;
    // a close in a forked child notifies the notifier that it inherited from the parent: the parent's thread wakes
    // and finds nothing to do (harmless)
    return [q, sock_hash]() {
        {
            // a leaf lock (see CloseWakeQueue)
            AutoLocker al(q->l);
            try {
#ifdef DEBUG
                if (qore_dbg_close_wake_push_fails.load(std::memory_order_relaxed)) {
                    throw std::bad_alloc();
                }
#endif
                q->hashes.push_back(sock_hash);
            } catch (...) {
                // no memory: the thread wakes all of its sockets (nothing may leave a close)
                q->all = true;
            }
        }
        if (q->notifier) {
            q->notifier->notify();
        }
    };
}

void AsyncIoControllerPriv::IoThreadContext::recordWake(const std::string& sock_hash) noexcept {
    try {
#ifdef DEBUG
        if (qore_dbg_wake_record_fails.load(std::memory_order_relaxed)) {
            throw std::bad_alloc();
        }
#endif
        wake_socket_hashes.insert(sock_hash);
    } catch (const std::bad_alloc&) {
        wakeAll();
    }
}

std::unique_ptr<MpscQueue<AsyncIoControllerPriv::Command>::Node> AsyncIoControllerPriv::makeWakeCommand(
        const std::string& sock_hash) noexcept {
    try {
#ifdef DEBUG
        if (qore_dbg_wake_command_fails.load(std::memory_order_relaxed)) {
            throw std::bad_alloc();
        }
#endif
        std::unique_ptr<MpscQueue<Command>::Node> node = std::make_unique<MpscQueue<Command>::Node>();
        node->data.cmd = IoCommand::WakeSocket;
        node->data.sock_hash = sock_hash;
        return node;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void AsyncIoControllerPriv::queueWakeLocked(IoThreadContext& t,
        std::unique_ptr<MpscQueue<Command>::Node> node) noexcept {
    if (!node) {
        // many callers run in the step of another operation, where nothing would repeat the wake
        t.wakeAll();
        return;
    }
    t.cmdq.pushNode(node.release());
    ++submit_seq;
    ++t.submit_seq;
    // notify() does not block; notifying under the lock keeps the context alive until it returns
    t.notifier->notify();
}

void AsyncIoControllerPriv::wakeAllSockets() noexcept {
    if (forked()) {
        return;
    }
    AutoLocker al(m);
    for (auto& t : io_threads) {
        if (t->running.load(std::memory_order_acquire)) {
            t->wakeAll();
        }
    }
}

void AsyncIoControllerPriv::wakeSocket(const std::string& sock_hash) noexcept {
    if (forked()) {
        return;
    }
    // Look up which thread owns this socket; without a published route, the socket's operations - if any - are on
    // the thread its I/O identity routes to (see getThreadIndex())
    int thread_idx = -1;
    {
        AutoLocker al(sock_route_lock);
        auto it = sock_to_thread.find(sock_hash);
        if (it != sock_to_thread.end()) {
            thread_idx = it->second;
        }
    }
    // made before the lock is taken
    std::unique_ptr<MpscQueue<Command>::Node> node = makeWakeCommand(sock_hash);
    {
        AutoLocker al(m);
        if (thread_idx < 0 || (size_t)thread_idx >= io_threads.size()) {
            thread_idx = getThreadIndex(sock_hash);
        }
        IoThreadContext& target = *io_threads[thread_idx];
        if (!target.running.load(std::memory_order_acquire)) {
            return;
        }
        queueWakeLocked(target, std::move(node));
    }
    ASYNC_IO_TRACE("wakeSocket: hash='%s' thread=%d\n", sock_hash.c_str(), thread_idx);
}

bool AsyncIoControllerPriv::publishSocketRoute(const std::string& sock_hash, QoreObject* sock_obj,
        int thread_idx, bool preserve_existing) {
    bool provisional_owner = false;
    {
        AutoLocker al(sock_route_lock);
        auto it = sock_to_thread.find(sock_hash);
        if (it == sock_to_thread.end()) {
            sock_to_thread[sock_hash] = thread_idx;
            if (preserve_existing) {
                ++provisional_sock_routes[sock_hash];
                provisional_owner = true;
            }
        } else if (!preserve_existing) {
            it->second = thread_idx;
            provisional_sock_routes.erase(sock_hash);
        } else if (it->second == thread_idx) {
            auto pit = provisional_sock_routes.find(sock_hash);
            if (pit != provisional_sock_routes.end()) {
                ++pit->second;
                provisional_owner = true;
            }
        } else {
            ASYNC_IO_TRACE("socket route preserved sock='%s' existing_thread=%d submit_thread=%d\n",
                sock_hash.c_str(), it->second, thread_idx);
        }
        if (sock_obj) {
            obj_to_sock_hash[sock_obj] = sock_hash;
        }
    }
    return provisional_owner;
}

void AsyncIoControllerPriv::clearProvisionalSocketRoute(const std::string& sock_hash,
        QoreObject* sock_obj, int thread_idx) {
    AutoLocker al(sock_route_lock);
    auto pit = provisional_sock_routes.find(sock_hash);
    if (pit != provisional_sock_routes.end()) {
        if (pit->second <= 1) {
            provisional_sock_routes.erase(pit);
            auto it = sock_to_thread.find(sock_hash);
            if (it != sock_to_thread.end() && it->second == thread_idx) {
                sock_to_thread.erase(it);
            }
        } else {
            --pit->second;
        }
    }
    if (sock_obj) {
        auto oit = obj_to_sock_hash.find(sock_obj);
        if (oit != obj_to_sock_hash.end() && oit->second == sock_hash) {
            obj_to_sock_hash.erase(oit);
        }
    }
}

void AsyncIoControllerPriv::clearSocketRouteIfOwner(const std::string& sock_hash,
        QoreObject* sock_obj, int thread_idx) {
    AutoLocker al(sock_route_lock);
    auto it = sock_to_thread.find(sock_hash);
    if (it != sock_to_thread.end() && it->second == thread_idx) {
        sock_to_thread.erase(it);
    }
    provisional_sock_routes.erase(sock_hash);
    if (sock_obj) {
        auto oit = obj_to_sock_hash.find(sock_obj);
        if (oit != obj_to_sock_hash.end() && oit->second == sock_hash) {
            obj_to_sock_hash.erase(oit);
        }
    }
}

void AsyncIoControllerPriv::wakeSocketByObject(QoreObject* sock_obj, ExceptionSink* xsink) {
    if (checkForked("wakeSocketByObject", xsink)) {
        return;
    }
    // Look up the socket hash from the lock-protected obj_to_sock_hash map.
    // This avoids iterating I/O-thread-only registered_sockets/sock_hash_to_ops
    // from worker threads (data race).  The map is maintained by the I/O thread
    // in updateEventLoopRegistration/unregisterFromEventLoop.
    std::string sock_hash;
    // true if there is no memory for the hash
    bool no_memory = false;
    {
        AutoLocker al(sock_route_lock);
        auto it = obj_to_sock_hash.find(sock_obj);
        if (it != obj_to_sock_hash.end()) {
            try {
                sock_hash = it->second;
            } catch (const std::bad_alloc&) {
                no_memory = true;
            }
        }
    }
    if (!no_memory && sock_hash.empty()) {
        // Fallback: compute from current private data pointer
        AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
            sock_obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, xsink));
        if (s) {
            try {
                sock_hash = getSocketHash(s);
            } catch (const std::bad_alloc&) {
                no_memory = true;
            }
            s->deref(xsink);
        }
    }
    if (no_memory) {
        wakeAllSockets();
        return;
    }
    ASYNC_IO_TRACE("wakeSocketByObject: obj=%p hash='%s' (empty=%d)\n",
        sock_obj, sock_hash.c_str(), (int)sock_hash.empty());
    if (!sock_hash.empty()) {
        wakeSocket(sock_hash);
    }
}

void AsyncIoControllerPriv::start(ExceptionSink* xsink) {
    if (checkForked("start", xsink)) {
        return;
    }
    AutoLocker al(m);
    // starts every I/O thread that is not running; startIntern() skips running threads
    bool all_running = true;
    for (auto& tp : io_threads) {
        if (!tp->tid) {
            all_running = false;
            break;
        }
    }
    if (!all_running || anyThreadExiting()) {
        startIntern(xsink);
    }
}

void AsyncIoControllerPriv::stop(ExceptionSink* xsink) {
    if (forked()) {
        // nothing runs in this process (see forked())
        return;
    }
    // no callback worker is started again for the work that waits for one: stop() releases it (qore#7834)
    aio_unregister_worker_start_wanted(this);
    bool do_signal = false;
    {
        AutoLocker al(m);
        shutting_down = true;
        if (anyThreadRunning()) {
            do_signal = enqueueCmdLocked(IoCommand::Quit);
        }
    }

    if (do_signal) {
        for (auto& tp : io_threads) {
            tp->notifier->notify();
        }
    }

    waitStop(xsink);

    // the submissions kept for a thread that was not started again are released (qore#7225); the cleanup takes the
    // lock itself where it needs it (see cleanupAbandonedCommand())
    {
        std::vector<Command> abandoned;
        {
            AutoLocker al(m);
            for (auto& tp : io_threads) {
                if (tp->preserved_submits.empty()) {
                    continue;
                }
                // the run that kept them for the thread ends with them abandoned: the waits for them return False
                // (qore#8962)
                resolveProcessingTargets(*tp, true);
                for (auto& pcmd : tp->preserved_submits) {
                    abandoned.push_back(std::move(pcmd));
                }
                tp->preserved_submits.clear();
                // no work is left for a start, failed or not, of the thread (qore#8962)
                tp->start_failed = false;
                // its counters, kept for them, are reset as when a run ends
                if (!tp->tid) {
                    tp->submit_seq.store(0, std::memory_order_relaxed);
                    tp->processed_seq.store(0, std::memory_order_relaxed);
                    tp->app_submit_seq.clear();
                }
            }
        }
        if (!abandoned.empty()) {
            // this releases the operations and what they hold, which can be the next link of a chain; code that is
            // called for one of these objects has a helper of its own
            RObject::DestructorCodeHelper dch(true);
            for (auto& cmd : abandoned) {
                cleanupAbandonedCommand(cmd, xsink);
            }
        }
    }

    // Stop and destroy call dispatcher so async callbacks complete before shutdown.
    // A fresh dispatcher will be lazily created on next submit() if needed.
    {
        QoreCallDispatcher* cd = nullptr;
        {
            AutoLocker al(m);
            // a cancelByProgram() in progress holds its Program's mark in this dispatcher (qore#6703)
            const int own_cancels = qore_async_io_own_program_cancels(this);
            program_cancels_in_stop += own_cancels;
            program_cancels_cond.broadcast();
#ifdef DEBUG
            if (active_program_cancels > program_cancels_in_stop) {
                dbgNoteCancelPoint(DBG_CANCEL_STOP_WAITS);
            }
#endif
            // not bounded: the Program and the library must not be torn down under a cancellation in progress
            while (active_program_cancels > program_cancels_in_stop) {
                program_cancels_cond.wait(m);
            }
#ifdef DEBUG
            if (active_program_cancels > program_cancels_in_stop) {
                dbg_stop_detached_during_cancel.fetch_add(1, std::memory_order_acq_rel);
            }
#endif
            program_cancels_in_stop -= own_cancels;
            cd = call_dispatcher;
            call_dispatcher = nullptr;
        }
        if (cd) {
            cd->stop(xsink);
            // while any cancelByProgram() runs, on any thread, one can be using the dispatcher further up its stack (a
            // stop from a destructor that it runs while it releases a work item of the Program): it is deleted when
            // the last of them returns (qore#7226, qore#6703)
            bool retired = false;
            {
                AutoLocker al(m);
                if (cancel_by_program_scopes) {
                    retired_dispatchers.push_back(cd);
                    retired = true;
                }
            }
            if (!retired) {
                delete cd;
            }
        }
    }

    {
        AutoLocker al(m);
        shutting_down = false;
    }
}

void AsyncIoControllerPriv::stopClear(ExceptionSink* xsink) {
    if (forked()) {
        return;
    }
    stop(xsink);
    stopThreadPool(xsink);
}

bool AsyncIoControllerPriv::waitStop(ExceptionSink* xsink) {
    if (forked()) {
        // no I/O thread runs in this process (see forked())
        return true;
    }
    AutoLocker al(m);
    while (anyThreadRunning()) {
        io_waiting = true;
        io_cond.wait(m);
        io_waiting = false;
    }
    return true;
}

bool AsyncIoControllerPriv::waitReady(int timeout_ms, ExceptionSink* xsink) {
    if (checkForked("waitReady", xsink)) {
        return false;
    }
    AutoLocker al(m);
    if (ready_flag) {
        return true;
    }
    while (!ready_flag && anyThreadRunning() && !anyThreadExiting()) {
        if (timeout_ms > 0) {
            int rc = io_cond.wait2(m, (int64)timeout_ms);
            if (rc) {
                return ready_flag;
            }
        } else {
            io_cond.wait(m);
        }
    }
    return ready_flag;
}

void AsyncIoControllerPriv::resolveProcessingTargets(IoThreadContext& t, bool abandoned) {
    bool resolved = false;
    for (ProcessingSnapshot* snap = processing_waiters; snap; snap = snap->next) {
        for (ProcessingTarget& pt : snap->targets) {
            if (pt.t != &t || pt.state != ProcessingState::Pending) {
                continue;
            }
            pt.state = (abandoned && t.processed_seq.load(std::memory_order_acquire) < pt.target)
                ? ProcessingState::Abandoned : ProcessingState::Processed;
            resolved = true;
        }
    }
    if (resolved) {
        processed_cond.broadcast();
    }
}

void AsyncIoControllerPriv::noteIoThreadStartFailed(ExceptionSink* xsink) {
    for (auto& tp : io_threads) {
        if (tp->tid) {
            continue;
        }
        tp->start_failed = true;
        for (auto& cmd : tp->preserved_submits) {
            if (!cmd.submit_sync_release || !cmd.submit_queue || cmd.submit_sync_release->startFailed()) {
                continue;
            }
            // noted first: the caller reads it when it has the error
            cmd.submit_sync_release->noteStartFailed();
            // the push does not wait, and what it adds has no destructor, so it can be done with m held
            ExceptionSink push_xsink;
            try {
                ReferenceHolder<QoreHashNode> ex(new QoreHashNode(autoTypeInfo), &push_xsink);
                ex->setKeyValue("err", new QoreStringNode("ASYNC-IO-ERROR"), &push_xsink);
                ReferenceHolder<QoreStringNode> desc(new QoreStringNode("the I/O thread of the operation has stopped "
                    "and cannot be started again"), &push_xsink);
                if (*xsink) {
                    QoreStringValueHelper start_desc(xsink->getExceptionDesc());
                    desc->sprintf(": %s", start_desc->c_str());
                }
                ex->setKeyValue("desc", desc.release(), &push_xsink);
                ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), &push_xsink);
                result->setKeyValue("ex", ex.release(), &push_xsink);
                cmd.submit_queue->pushAndTakeRef(result.release());
            } catch (const std::bad_alloc&) {
                cmd.submit_sync_release->clearStartFailed();
                printd(0, "AsyncIoControllerPriv::noteIoThreadStartFailed(): no memory for the error\n");
            }
            push_xsink.clear();
        }
    }
    // the waits for the work of these threads return False
    processed_cond.broadcast();
}

bool AsyncIoControllerPriv::processingDone(ProcessingSnapshot& snap, bool& stopped) const {
    stopped = false;
    bool rv = true;
    for (ProcessingTarget& pt : snap.targets) {
        if (pt.state == ProcessingState::Pending
                && pt.t->processed_seq.load(std::memory_order_acquire) >= pt.target) {
            // kept, so that the end of the thread's run cannot undo it
            pt.state = ProcessingState::Processed;
        }
        switch (pt.state) {
            case ProcessingState::Processed:
                break;
            case ProcessingState::Abandoned:
                rv = false;
                stopped = true;
                break;
            case ProcessingState::Pending:
                rv = false;
                // a thread that is not running is started for its work (by the submission, or by the end of its last
                // run, with m released in between), unless its start failed
                if (!pt.t->tid && pt.t->start_failed) {
                    stopped = true;
                }
                break;
        }
    }
    return rv;
}

bool AsyncIoControllerPriv::waitForProcessingLocked(ProcessingSnapshot& snap, int timeout_ms) {
    bool stopped;
    if (processingDone(snap, stopped)) {
        return true;
    }
    if (stopped) {
        return false;
    }
    // registered while the call waits, with m held since the snapshot was taken
    ProcessingWaitRegistration reg(*this, snap);
    if (timeout_ms > 0) {
        int64 deadline_us = get_epoch_us() + (int64)timeout_ms * 1000;
        while (true) {
            int64 remaining_us = deadline_us - get_epoch_us();
            if (remaining_us <= 0) {
                return false;
            }
            int remaining_ms = (int)((remaining_us + 999) / 1000);
            if (processed_cond.wait2(m, remaining_ms)) {
                return processingDone(snap, stopped);
            }
            if (processingDone(snap, stopped)) {
                return true;
            }
            if (stopped) {
                return false;
            }
        }
    }
    // no timeout: until the result cannot change
    while (true) {
        processed_cond.wait(m);
        if (processingDone(snap, stopped)) {
            return true;
        }
        if (stopped) {
            return false;
        }
    }
}

bool AsyncIoControllerPriv::waitForProcessing(int timeout_ms, ExceptionSink* xsink) {
    if (checkForked("waitForProcessing", xsink)) {
        return false;
    }
    if (qore_on_async_io_thread()) {
        xsink->raiseException("ASYNC-IO-ERROR",
            "waitForProcessing() cannot be called from the async I/O thread");
        return false;
    }
    // sandboxed code waits only for the submissions of its own application (qore#6750); resolved before the lock, as
    // it takes the sandbox's own locks
    bool none = false;
    AioAppRestriction restrict_app = cancelRestriction(none);

    AutoLocker al(m);
    if (none) {
        // sandboxed code that runs for no known application has submitted nothing that it can wait for
        return true;
    }
    // each thread's target is its submit counter at call time (or that of the application's last submission to it),
    // so the wait covers every operation submitted to it before the call; whether a thread is running does not decide
    // the result: a thread that stopped as it was idle processed its work (qore#8962)
    ProcessingSnapshot snap;
    snap.targets.reserve(io_threads.size());
    for (auto& tp : io_threads) {
        int target;
        if (restrict_app.restricted) {
            auto it = tp->app_submit_seq.find(restrict_app.app_id);
            target = it == tp->app_submit_seq.end() ? 0 : it->second;
        } else {
            target = tp->submit_seq.load(std::memory_order_acquire);
        }
        snap.targets.push_back(ProcessingTarget{tp.get(), target});
    }
    return waitForProcessingLocked(snap, timeout_ms);
}

bool AsyncIoControllerPriv::waitForProcessing(const std::set<int>& thread_idxs, int timeout_ms,
        ExceptionSink* xsink) {
    if (checkForked("waitForProcessing", xsink)) {
        return false;
    }
    if (qore_on_async_io_thread()) {
        xsink->raiseException("ASYNC-IO-ERROR",
            "waitForProcessing() cannot be called from the async I/O thread");
        return false;
    }

    AutoLocker al(m);
    // each thread's target is its submit counter at call time, so the wait covers every operation submitted to it
    // before the call (see processingDone())
    ProcessingSnapshot snap;
    snap.targets.reserve(thread_idxs.size());
    for (int idx : thread_idxs) {
        if (idx < 0 || (size_t)idx >= io_threads.size()) {
            continue;
        }
        IoThreadContext& t = *io_threads[idx];
        snap.targets.push_back(ProcessingTarget{&t, t.submit_seq.load(std::memory_order_acquire)});
    }
    return waitForProcessingLocked(snap, timeout_ms);
}

bool AsyncIoControllerPriv::running() const {
    if (forked()) {
        return false;
    }
    for (auto& tp : io_threads) {
        if (tp->running.load(std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

int AsyncIoControllerPriv::getCacheSize() const {
    if (forked()) {
        return 0;
    }
    int total = 0;
    for (auto& tp : io_threads) {
        total += tp->cache_size.load(std::memory_order_relaxed);
    }
    return total;
}

void AsyncIoControllerPriv::setAutostop(bool autostop) {
    if (forked()) {
        return;
    }
    AutoLocker al(m);
    autostop_flag = autostop;
}

bool AsyncIoControllerPriv::getAutostop() const {
    if (forked()) {
        return false;
    }
    AutoLocker al(m);
    return autostop_flag;
}

QoreHashNode* AsyncIoControllerPriv::getInfo(ExceptionSink* xsink) {
    if (checkForked("getInfo", xsink)) {
        return nullptr;
    }
    // Build the non-cache fields under lock (safe — these are mutex-protected state)
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    {
        AutoLocker al(m);
        rv->setKeyValue("running", anyThreadActive(), xsink);
        rv->setKeyValue("autostop", autostop_flag, xsink);
        rv->setKeyValue("shutting_down", shutting_down, xsink);
        rv->setKeyValue("tid", (int64)ctx().tid, xsink);
    }

    // Use atomic cache_size for lock-free read
    rv->setKeyValue("cache_size", (int64)getCacheSize(), xsink);

    if (on_async_io_thread) {
        // I/O thread — access our own cache directly; other I/O threads are not waited for
        ReferenceHolder<QoreListNode> keys(new QoreListNode(stringTypeInfo), xsink);
        ReferenceHolder<QoreListNode> threads(new QoreListNode(autoTypeInfo), xsink);
        int own_idx = ownIoThreadIndex();
        if (own_idx >= 0) {
            IoThreadContext& t = *io_threads[own_idx];
            for (auto& it : t.cache) {
                keys->push(new QoreStringNode(it.first), xsink);
            }
            ReferenceHolder<QoreHashNode> entry(new QoreHashNode(autoTypeInfo), xsink);
            entry->setKeyValue("index", (int64)own_idx, xsink);
            entry->setKeyValue("tid", (int64)t.tid, xsink);
            entry->setKeyValue("cache_keys", keys->listRefSelf(), xsink);
            entry->setKeyValue("timeouts", (int64)t.timeout_heap.size(), xsink);
            setRegistrationInfo(*entry, t, xsink);
            threads->push(entry.release(), xsink);
        }
        rv->setKeyValue("cache_keys", keys.release(), xsink);
        rv->setKeyValue("threads", threads.release(), xsink);
    } else {
        // Worker thread — send synchronous GetInfo command to each I/O
        // thread.  Shared completion is heap-allocated and ref-counted
        // (one ref per cmd, one for the caller); last holder destroys.
        QoreHashNode* info_result = nullptr;
        AsyncOpCompletion* completion = nullptr;
        {
            AutoLocker al(m);
            if (anyThreadRunning()) {
                int live_count = 0;
                for (auto& tp : io_threads) {
                    if (readsCommands(*tp)) {
                        ++live_count;
                    }
                }
                completion = live_count ? new AsyncOpCompletion(live_count) : nullptr;
                for (auto& tp : io_threads) {
                    if (!readsCommands(*tp)) {
                        continue;
                    }
                    Command cmd;
                    cmd.cmd = IoCommand::GetInfo;
                    completion->ROreference();  // one ref per cmd
                    cmd.completion = completion;
                    tp->cmdq.push(std::move(cmd));
                    ++submit_seq;
                    ++tp->submit_seq;
                    // Notify under m only if the thread is waiting in poll() so a late notify cannot
                    // wake the thread a second time after it already drained GetInfo (qore#10195)
                    notifyIoThreadLocked(*tp);
                }
                if (completion) {
                    completion->waitForCompletion(m);
                    // Move info_result out of the completion before we
                    // release our ref — the last-completing I/O thread
                    // populated it under m.
                    info_result = completion->info_result;
                    completion->info_result = nullptr;
                }
            }
            // If I/O not running, skip cache keys (empty)
        }
        if (completion) {
            completion->deref();
        }

        // merge the keys of all I/O threads and report each thread's entry, ordered by thread index
        ReferenceHolder<QoreListNode> keys(new QoreListNode(stringTypeInfo), xsink);
        ReferenceHolder<QoreListNode> threads(new QoreListNode(autoTypeInfo), xsink);
        if (info_result) {
            QoreValue tv = info_result->getKeyValue("threads");
            if (tv.getType() == NT_LIST) {
                const QoreListNode* tl = tv.get<const QoreListNode>();
                std::vector<const QoreHashNode*> entries;
                for (size_t i = 0, e = tl->size(); i < e; ++i) {
                    QoreValue ev = tl->retrieveEntry(i);
                    if (ev.getType() == NT_HASH) {
                        entries.push_back(ev.get<const QoreHashNode>());
                    }
                }
                std::sort(entries.begin(), entries.end(), [](const QoreHashNode* a, const QoreHashNode* b) {
                    return a->getKeyValue("index").getAsBigInt() < b->getKeyValue("index").getAsBigInt();
                });
                for (const QoreHashNode* entry : entries) {
                    QoreValue kv = entry->getKeyValue("cache_keys");
                    if (kv.getType() == NT_LIST) {
                        const QoreListNode* kl = kv.get<const QoreListNode>();
                        for (size_t i = 0, e = kl->size(); i < e; ++i) {
                            keys->push(kl->retrieveEntry(i).refSelf(), xsink);
                        }
                    }
                    threads->push(entry->hashRefSelf(), xsink);
                }
            }
            info_result->deref(xsink);
        }
        rv->setKeyValue("cache_keys", keys.release(), xsink);
        rv->setKeyValue("threads", threads.release(), xsink);
    }

    {
        AutoLocker al(m);
        rv->setKeyValue("io_threads", (int64)io_threads.size(), xsink);
    }

    return rv.release();
}

QoreHashNode* AsyncIoControllerPriv::getSettingsInfo(ExceptionSink* xsink) {
    if (checkForked("getInfo", xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    AutoLocker al(m);
    rv->setKeyValue("running", anyThreadActive(), xsink);
    rv->setKeyValue("autostop", autostop_flag, xsink);
    rv->setKeyValue("shutting_down", shutting_down, xsink);
    rv->setKeyValue("io_threads", (int64)io_threads.size(), xsink);
    return rv.release();
}

void AsyncIoControllerPriv::clearCrossModuleRefs(ExceptionSink* xsink) {
    if (forked()) {
        return;
    }
    ResolvedCallReferenceNode* tcb;
    AsyncIoRuntimeOptions tcb_po;
    std::unordered_map<int64_t, TimerInfo> stolen_timers;
    {
        AutoLocker al(m);
        tcb = timer_callback;
        timer_callback = nullptr;
        // released after the lock with the callback (qore#6208)
        tcb_po.swap(timer_callback_po);
        stolen_timers.swap(timer_info_map);
    }
    if (tcb) {
        tcb->deref(xsink);
    }
    for (auto& [id, tinfo] : stolen_timers) {
        tinfo.udata.discard(xsink);
        tinfo.cancel_cb.discard(xsink);
    }
}

void AsyncIoControllerPriv::setLogger(QoreObject* logger_obj, ExceptionSink* xsink) {
    if (checkForked("setLogger", xsink)) {
        return;
    }
    // Type safety is enforced at the Qore level via *LoggerInterfaceBase parameter type
    QoreLoggerBridge* old_logger;
    {
        AutoLocker al(m);
        old_logger = logger;
        logger = logger_obj ? new QoreLoggerBridge(logger_obj) : nullptr;
        qore_async_io_note_logger_change(old_logger, logger);
    }
    // Deref old bridge outside lock — destructor may call Qore user code
    if (old_logger) {
        old_logger->deref(xsink);
    }
}

// process-wide registry getter (qore#8245)
QoreObject* AsyncIoControllerPriv::getLogger() const {
    AutoLocker al(m);
    if (!logger) {
        return nullptr;
    }
    QoreObject* obj = logger->getObject();
    obj->ref();
    return obj;
}

int64_t AsyncIoControllerPriv::addTimer(const DateTimeNode* deadline, QoreValue udata,
        ExceptionSink* xsink, const std::string& owner, ResolvedCallReferenceNode* cancel) {
    // an absolute deadline in microseconds since the epoch, compared with the system clock
    return addTimerIntern(deadline->getEpochMicrosecondsUTC(), false, "addTimer", udata, xsink, owner, cancel);
}

int64_t AsyncIoControllerPriv::addTimerDelay(int64_t delay_us, QoreValue udata, ExceptionSink* xsink,
        const std::string& owner, ResolvedCallReferenceNode* cancel) {
    // the deadline is taken now, on the monotonic clock, so that a step of the system clock does not move it
    return addTimerIntern(q_get_monotonic_us() + (delay_us > 0 ? delay_us : 0), true, "addTimerDelay", udata, xsink,
        owner, cancel);
}

int64_t AsyncIoControllerPriv::addTimerIntern(int64_t deadline_us, bool monotonic, const char* method,
        QoreValue udata, ExceptionSink* xsink, const std::string& owner, ResolvedCallReferenceNode* cancel) {
    if (checkForked(method, xsink)) {
        return -1;
    }
    // Pre-allocate ID from atomic counter (no lock needed)
    int64_t id = next_ctrl_timer_id.fetch_add(1);

    // captured outside the lock: capturing resolves the sandbox through the thread's Program context
    AsyncIoSandboxContext sandbox_ctx = capture_async_io_sandbox_context(owner.c_str());
    // the place of the timer among those of its sandbox: that of the timer whose callback adds it, or a new one, which
    // the limit of the sandbox can refuse; the former goes back if the timer is not added
    struct TimerSlotHolder {
        QoreAsyncQueueSlotPtr slot;
        QoreAsyncQueueSlotPtr* from = nullptr;

        ~TimerSlotHolder() {
            if (slot && from) {
                *from = std::move(slot);
            }
        }
    } slot_holder;
    if (sandbox_ctx && sandbox_ctx->manager) {
        const bool had_slot = running_timer_slot && *running_timer_slot;
        slot_holder.slot = QoreAsyncQueueSlot::take(*sandbox_ctx, QAQK_TIMER, method, running_timer_slot,
            xsink);
        if (*xsink) {
            return -1;
        }
        if (had_slot && !*running_timer_slot) {
            slot_holder.from = running_timer_slot;
        }
    }
    // the options of the code that adds the timer, which its callback runs with (qore#6208); none are kept for code
    // that restricts nothing, as the callback worker runs with no options installed, which restrict nothing either,
    // so that adding a timer allocates nothing and takes no references for it
    AsyncIoRuntimeOptions timer_po;
    if (!QoreThreadRuntimeParseOptions::currentRestrictsNothing()) {
        // a one-shot timer runs as part of the lent Program call that adds it, if any (qore#7693)
        timer_po = std::make_shared<const QoreThreadRuntimeParseOptions>(
            QoreThreadRuntimeParseOptions::captureWithLentCall());
    }
    // the application that module code adds the timer for, if it runs for one with restrictions
    qore_program_id_t app_pgm_id = 0;
    bool for_app = runtime_get_module_caller_app(app_pgm_id);
    // the application that the timer's code runs for (qore#7010), computed before the controller's lock is taken
    // (a context captured with a sandbox manager means that a sandbox governs the code: no second lookup)
    qore_program_id_t cb_app_id = callerAppId(sandbox_ctx && (sandbox_ctx->manager || sandbox_ctx->policy_manager)
        ? 1 : -1);
    // the generation of the work that adds the timer, for the timers that sandboxed code with no application may
    // cancel (timerCancelAllowed()); none for a timer of the initialization of library code, which runs for no
    // application on the thread of the code that loads the library (a tenant's thread, for example), so that no
    // sandboxed code can cancel it, not even later work of that thread (qore#7010)
    const uint64_t adder_gen = qore_runtime_under_library_init_barrier() ? 0 : runtime_get_thread_generation();

    {
        AutoLocker al(m);

        if (shutting_down) {
            xsink->raiseException("ASYNC-IO-ERROR", "controller is shutting down");
            return -1;
        }

        // Enqueue command
        Command cmd;
        cmd.cmd = IoCommand::AddTimer;
        cmd.timer_deadline_us = deadline_us;
        cmd.timer_monotonic = monotonic;
        cmd.timer_id = id;
        // (completion is nullptr by default — AddTimer/CancelTimer have no waiter)

        // Timers are spread over the I/O threads by ID; cancelTimer() finds the same thread (the thread count cannot
        // change while an I/O thread runs, and a stopped controller discards its timers)
        IoThreadContext* target = &getThreadForTimer(id);
        if (target->exiting || !target->tid) {
            startIntern(xsink);
            if (*xsink) {
                return -1;
            }
            target = &getThreadForTimer(id);
        }

        // Store user data under lock AFTER startIntern() — the exiting I/O thread's
        // cleanup iterates timer_info_map and discards entries for its thread; inserting
        // before startIntern() lets the exit cleanup destroy our callback while we wait
        // for the old thread to finish, causing the timer to fire with no callback.
        // What can fail (std::bad_alloc) comes first: the entry holds no references and no place among the timers of
        // its sandbox until the command is queued, and it is removed again if it is not, as it would never fire
        struct EntryGuard {
            std::unordered_map<int64_t, TimerInfo>& map;
            int64_t id;
            bool queued = false;

            ~EntryGuard() {
                if (!queued) {
                    map.erase(id);
                }
            }
        };
        TimerInfo& tinfo = timer_info_map[id];
        EntryGuard entry_guard{timer_info_map, id};
        tinfo.owner = owner;
#ifdef DEBUG
        if (dbg_fail_timer_add) {
            throw std::bad_alloc();
        }
#endif
        target->cmdq.push(std::move(cmd));
        entry_guard.queued = true;

        // nothing below fails; the I/O thread looks at the entry under m
        tinfo.udata = udata.refSelf();
        if (cancel) {
            tinfo.cancel_cb = cancel->refRefSelf();
        }
        // the sandbox of the code that adds the timer governs its callback
        tinfo.sandbox_ctx = std::move(sandbox_ctx);
        tinfo.runtime_po = std::move(timer_po);
        tinfo.for_app = for_app;
        tinfo.cb_app_id = cb_app_id;
        tinfo.adder_gen = adder_gen;
        tinfo.app_pgm_id = app_pgm_id;
        tinfo.queue_slot = std::move(slot_holder.slot);
        ++submit_seq;
        ++target->submit_seq;
        // notify() does not block; notifying under m keeps the context alive until it returns
        notifyIoThreadLocked(*target);
    }

    return id;
}

bool AsyncIoControllerPriv::claimDispatchedTimer(int64_t id) {
    AutoLocker al(m);
    return dispatched_timers.erase(id) > 0;
}

bool AsyncIoControllerPriv::cancelTimer(int64_t id, ExceptionSink* xsink) {
    if (checkForked("cancelTimer", xsink)) {
        return false;
    }
    bool found = false;
    QoreValue discard_udata;
    QoreValue discard_cancel;
    // the timer's options, released after the lock, as their references to Programs can be the last ones (qore#6208)
    AsyncIoRuntimeOptions discard_po;
    // module code running for an application with restrictions can cancel only the timers added for it
    qore_program_id_t app_pgm_id = 0;
    bool for_app = runtime_get_module_caller_app(app_pgm_id);
    // code that is sandboxed cancels only the timers of the application that it runs for, as for operations (see
    // cancelRestriction()); computed before the lock (qore#7010)
    AioTimerRestriction restrict_app = timerCancelRestriction();

    {
        AutoLocker al(m);

        auto it = timer_info_map.find(id);
        if (it == timer_info_map.end()) {
            // The timer may have already fired on the I/O thread and been dispatched to a callback worker without
            // starting yet: cancel it there under the same caller/sandbox restrictions so the worker skips invoking
            // the callback (qore#8925)
            auto dit = dispatched_timers.find(id);
            if (dit == dispatched_timers.end()) {
                return false;
            }
            if (!timerCancelPermitted(for_app, app_pgm_id, restrict_app, dit->second.for_app,
                    dit->second.app_pgm_id, dit->second.cb_app_id, dit->second.adder_gen)) {
                return false;
            }
            dispatched_timers.erase(dit);
            return true;
        }
        if (!timerCancelPermitted(for_app, app_pgm_id, restrict_app, it->second.for_app,
                it->second.app_pgm_id, it->second.cb_app_id, it->second.adder_gen)) {
            return false;
        }
        found = true;

        // Always remove from timer_info_map immediately (so a second cancel returns False)
        discard_udata = it->second.udata;
        // the owner cancels the timer itself: its cancel callback is not run (see TimerInfo::cancel_cb)
        discard_cancel = it->second.cancel_cb;
        discard_po = std::move(it->second.runtime_po);
        timer_info_map.erase(it);

        // the timer's I/O thread removes it from its event loop; a stopped thread has already discarded it
        IoThreadContext& target = getThreadForTimer(id);
        if (readsCommands(target)) {
            Command cmd;
            cmd.cmd = IoCommand::CancelTimer;
            cmd.timer_id = id;
            // (completion is nullptr by default — AddTimer/CancelTimer have no waiter)
            cmd.timer_deadline_us = 0;
            target.cmdq.push(std::move(cmd));
            ++submit_seq;
            ++target.submit_seq;
            // notify() does not block; notifying under m keeps the context alive until it returns
            notifyIoThreadLocked(target);
        }
    }

    discard_udata.discard(xsink);
    discard_cancel.discard(xsink);

    return found;
}

bool AsyncIoControllerPriv::cancelTimerForModuleCleanup(int64_t id, ExceptionSink* xsink) {
    QoreValue discard_udata;
    QoreValue cancel_cb;
    AsyncIoSandboxContext ctx;
    std::string owner;
    AsyncIoRuntimeOptions po;
    {
        AutoLocker al(m);
        auto it = timer_info_map.find(id);
        if (it == timer_info_map.end()) {
            return false;
        }
        discard_udata = it->second.udata;
        cancel_cb = it->second.cancel_cb;
        ctx = std::move(it->second.sandbox_ctx);
        owner = std::move(it->second.owner);
        po = std::move(it->second.runtime_po);
        timer_info_map.erase(it);

        IoThreadContext& target = getThreadForTimer(id);
        if (readsCommands(target)) {
            Command cmd;
            cmd.cmd = IoCommand::CancelTimer;
            cmd.timer_id = id;
            cmd.timer_deadline_us = 0;
            target.cmdq.push(std::move(cmd));
            ++submit_seq;
            ++target.submit_seq;
            notifyIoThreadLocked(target);
        }
    }
    discard_udata.discard(xsink);
    if (!cancel_cb.hasNode()) {
        return true;
    }
    // the owner is told that its timer will not fire: the cancel callback runs as the work of an operation that the
    // cleanup canceled, which it counts and waits for, and which cannot start new asynchronous work (qore#7116)
    try {
        ctx = std::make_shared<const QoreSandboxContext>(ctx.get(), QoreSandboxContext::ModuleCleanupWork::Canceled);
    } catch (std::bad_alloc&) {
        // the callback runs with the timer's own context: it is counted when it is queued (enqueue())
    }
    ensureCallDispatcher();
    try {
        call_dispatcher.load(std::memory_order_acquire)->dispatchAsync(cancel_cb.get<ResolvedCallReferenceNode>(),
            nullptr, owner, std::move(ctx), std::move(po));
    } catch (std::bad_alloc&) {
        // the callback is not run: its reference is released
        cancel_cb.discard(xsink);
    }
    return true;
}

void AsyncIoControllerPriv::setTimerCallback(ResolvedCallReferenceNode* cb, ExceptionSink* xsink) {
    if (checkForked("setTimerCallback", xsink)) {
        return;
    }
    // the options of the code that sets the callback, which it runs with (qore#6208); the old ones are released
    // after the lock, as their references to Programs can be the last ones, and so is the old callback: the last
    // reference to a closure releases its captured values, whose destructors can use the controller
    AsyncIoRuntimeOptions po = cb ? std::make_shared<const QoreThreadRuntimeParseOptions>(
        QoreThreadRuntimeParseOptions::capture()) : AsyncIoRuntimeOptions();
    {
        AutoLocker al(m);
        // Takes ownership of the caller's reference
        std::swap(timer_callback, cb);
        timer_callback_po.swap(po);
    }
    if (cb) {
        cb->deref(xsink);
    }
}

void AsyncIoControllerPriv::setMaxCallbackWorkers(int max_workers) {
    if (forked()) {
        return;
    }
    AutoLocker al(m);
    max_callback_workers = max_workers;
}

void AsyncIoControllerPriv::setMaxIoThreads(int num_threads, ExceptionSink* xsink) {
    if (checkForked("setMaxIoThreads", xsink)) {
        return;
    }
    // released after the lock
    std::vector<std::unique_ptr<IoThreadContext>> new_threads;
    SafeLocker sl(m);
    // Cannot change while running
    for (auto& tp : io_threads) {
        if (tp->tid) {
            xsink->raiseException("ASYNC-IO-ERROR",
                "cannot change I/O thread count while controller is running");
            return;
        }
    }
    if (num_threads <= 0) {
        num_threads = getDefaultIoThreadCount();
    }
    if (num_threads == num_io_threads) {
        return;
    }
    // Prepare the replacement before changing the usable controller. Context
    // destructors release both resources if any allocation/setup fails.
    new_threads.reserve(num_threads);
    for (int i = 0; i < num_threads; ++i) {
        std::unique_ptr<IoThreadContext> tp;
        {
            // the command queue's placeholder is not work of the module cleanup
            IoCommandPlaceholderHelper placeholder;
            tp = std::make_unique<IoThreadContext>();
        }
        tp->thread_idx = i;
        tp->cache.setRegistry(&key_registry);
        tp->loop = new QoreEventLoop(xsink);
        if (*xsink) {
            return;
        }
        tp->notifier = new QoreEventNotifier(xsink);
        if (*xsink) {
            return;
        }
        new_threads.push_back(std::move(tp));
    }
    // the replaced contexts end the runs of their threads, which have all stopped: work that they did not process is
    // abandoned, and no waiting call refers to them afterwards (see resolveProcessingTargets(), qore#8962)
    for (auto& tp : io_threads) {
        resolveProcessingTargets(*tp, true);
    }
    io_threads.swap(new_threads);
    num_io_threads = num_threads;
    sock_to_thread.clear();
    obj_to_sock_hash.clear();
    sl.unlock();
    // the submissions kept for a replaced thread, whose start failed, are canceled as in stop(): no thread admits them
    // any more, so none of them runs after an exec() that has given it up (qore#9678; see cancelSyncExec() for what
    // such a call does not wait for); the cleanup takes the lock itself where it needs it (see
    // cleanupAbandonedCommand())
    for (auto& tp : new_threads) {
        for (auto& cmd : tp->preserved_submits) {
            cleanupAbandonedCommand(cmd, xsink);
        }
    }
}

// --- Internal methods ---

void AsyncIoControllerPriv::ensureCallDispatcher() {
    if (call_dispatcher.load(std::memory_order_acquire)) {
        return;  // fast path: already created, no lock
    }
    AutoLocker al(m);
    if (!call_dispatcher.load(std::memory_order_relaxed)) {
        // a dispatcher made while Programs are canceled is marked for them before it is visible (qore#7311)
        call_dispatcher.store(new QoreCallDispatcher(max_callback_workers, this,
            canceling_programs.empty() ? nullptr : &canceling_programs), std::memory_order_release);
    }
}

struct IoThreadStartInfo {
    AsyncIoControllerPriv* ctrl;
    int thread_idx;
};

void AsyncIoControllerPriv::startIntern(ExceptionSink* xsink) {
    // Caller must hold lock
    // Wait for any exiting thread to finish: a stopping thread cannot be started again before it has stopped
    while (anyThreadExiting()) {
        io_waiting = true;
        io_cond.wait(m);
        io_waiting = false;
    }

    // A concurrent stop() may have set shutting_down while we waited above; do not
    // spawn new I/O threads during shutdown or stop()'s waitStop() will hang forever.
    if (shutting_down) {
        xsink->raiseException("ASYNC-IO-ERROR", "controller is shutting down");
        return;
    }

    // Another thread may have already restarted all I/O threads while we were waiting
    // in the loop above (both threads released the lock via io_cond.wait,
    // and the first one to re-acquire it after the broadcast restarted the threads).
    bool all_threads_running = true;
    for (auto& tp : io_threads) {
        if (!tp->tid) {
            all_threads_running = false;
            break;
        }
    }
    if (all_threads_running) {
        return;
    }

    ready_flag = false;

    // an I/O thread runs the operations of every submitter, each step under the sandbox the operation captured when
    // it was submitted (AsyncIoSandboxContext), so it does not inherit the sandbox of the code that starts it
    int thread_flags = QTF_NO_SANDBOX_INHERIT | (external_lifecycle_threads ? QTF_EXTERNAL_LIFECYCLE : 0);

    // Start all I/O threads
    for (int i = 0; i < num_io_threads; ++i) {
        IoThreadContext& t = *io_threads[i];

        if (t.tid) {
            continue;  // Already running
        }
        // a thread that has stopped processes commands again once started
        t.commands_closed = false;
        t.exit_cancel_done = false;

        if (!t.loop || !t.loop->isValid()) {
            xsink->raiseException("ASYNC-IO-ERROR", "event loop %d is not valid", i);
            noteIoThreadStartFailed(xsink);
            return;
        }
        if (!t.notifier || !t.notifier->isValid()) {
            xsink->raiseException("ASYNC-IO-ERROR", "event notifier %d is not valid", i);
            noteIoThreadStartFailed(xsink);
            return;
        }

        // Register notifier with event loop.  Use the notifier fd on all platforms:
        // the macOS EVFILT_USER fast path is edge-triggered and can strand queued
        // socket operations if a trigger is lost under virtualization.
        int rc = t.loop->add(t.notifier->fd(), QORE_EV_READ, nullptr, xsink);
        if (rc < 0) {
            noteIoThreadStartFailed(xsink);
            return;
        }

        ref();  // Reference for each I/O thread
        IoThreadStartInfo* start_info = new IoThreadStartInfo{this, i};
#ifdef DEBUG
        // test hook: the start of the thread fails, with an exception as in q_start_thread()
        if (dbg_fail_io_thread_start) {
            xsink->raiseErrnoException("THREAD-CREATION-FAILURE", EAGAIN, "could not create thread");
            t.tid = -1;
        } else {
            t.tid = q_start_thread(xsink, ioThreadEntry, start_info, thread_flags);
        }
#else
        t.tid = q_start_thread(xsink, ioThreadEntry, start_info, thread_flags);
#endif
        if (t.tid == -1) {
            t.tid = 0;
            delete start_info;
            ROdereference();
            ExceptionSink cleanup_xsink;
            t.loop->remove(t.notifier->fd(), &cleanup_xsink);
            cleanup_xsink.clear();
            noteIoThreadStartFailed(xsink);
            return;
        }
        t.start_failed = false;
        // the submissions kept for the thread are processed by it, in their order, now that it has started
        // (qore#7225): they stay where cancelByProgram() and stop() see them if it cannot start; submitters queue
        // commands only with the lock held, which this call holds, so none is queued before them
        if (!t.preserved_submits.empty()) {
            for (auto& pcmd : t.preserved_submits) {
                t.cmdq.push(std::move(pcmd));
            }
            t.preserved_submits.clear();
            t.notifier->notify();
        }
    }
    // NOTE: do not call log() here — caller holds the lock.
}

// Read the capacity of std::priority_queue's hidden underlying container.
// The `c` member is protected; exposing it via a derived struct is the
// standard friend-struct trick and is well-defined — we never instantiate
// the derived type, only form a pointer-to-member through it.
template<class T, class C, class Cmp>
static size_t timeout_heap_capacity(const std::priority_queue<T, C, Cmp>& pq) {
    struct Exposed : std::priority_queue<T, C, Cmp> {
        static size_t cap(const std::priority_queue<T, C, Cmp>& q) {
            return (q.*&Exposed::c).capacity();
        }
    };
    return Exposed::cap(pq);
}

void AsyncIoControllerPriv::ioThreadEntry(ExceptionSink* xsink, void* arg) {
    // the I/O thread runs no Qore code of its own: outside a work item, nothing is attested on it (qore#8257)
    qore_set_thread_worker_root();
    on_async_io_thread = true;
    IoThreadStartInfo* start_info = static_cast<IoThreadStartInfo*>(arg);
    AsyncIoControllerPriv* self = start_info->ctrl;
    current_io_thread_idx = start_info->thread_idx;
    current_io_controller = self;
    IoThreadContext& t = *self->io_threads[start_info->thread_idx];
    delete start_info;
    // the thread does not keep a child process without a main thread alive (qore#10408)
    const bool service = thread_list.forkChildWithoutMain() && self->hasServiceThreads();
    if (service && thread_list.addServiceThreads(1)) {
        // the last thread that runs code ended while this one was started
        thread_list.afterLastRelease();
    }
    {
        // the exceptions that the C++ code of the library raises here are raised for the code that submitted the
        // operations, with its text: they are not the host's (qore#9181)
        QoreAsyncIoLibraryTextScope library_text;
        self->ioThread(t, xsink);
    }
    if (*xsink) {
        // Log exception
        self->log(QORE_LOG_LEVEL_ERROR, "I/O thread exception");
        xsink->clear();
    }
    current_io_thread_idx = -1;
    current_io_controller = nullptr;
    if (service) {
        // before the release of the controller, which can run code
        (void)thread_list.addServiceThreads(-1);
    }
    self->deref(xsink);
}

void AsyncIoControllerPriv::ioThread(IoThreadContext& t, ExceptionSink* xsink) {
    // Signal ready and enable lock-free command acceptance
    t.running.store(true, std::memory_order_release);
    {
        AutoLocker al(m);
        ready_flag = true;
        io_cond.broadcast();
    }

    log(QORE_LOG_LEVEL_DEBUG, "I/O thread ready");

    // ready_socket_hashes must persist across iterations:
    // Phase 1 checks this set to decide which operations to continuePoll();
    // it is populated at the bottom of each iteration after EventLoop::poll(),
    // and cleared by the Phase 1 that reports its events.
    std::unordered_set<std::string> ready_socket_hashes;
    std::unordered_map<std::string, int> ready_socket_events;
    //! the events of extra fds that became ready, by operation ID
    std::unordered_map<uint64_t, int> ready_key_events;

    // Deferred SSL pending set — nginx pattern: after continuePoll reads from an
    // SSL socket and returns poll_info (not completed), SSL-buffered data may remain
    // invisible to epoll.  Instead of checking hasPendingData() in Phase 1 (which
    // causes a busy loop when leftover bytes don't form a complete protocol frame),
    // we defer the re-check to the NEXT iteration — after epoll_wait runs and other
    // connections are serviced.  This prevents starvation while still detecting
    // SSL-buffered data within one extra event loop pass.
    std::unordered_set<std::string> ssl_deferred_hashes;

    // the events of each poll; kept from one iteration to the next, so that a poll does not allocate them
    std::vector<QoreEventInfo> poll_events;

#if defined(__linux__) && defined(HAVE_IO_URING)
    // delivers the io_uring file reads that completed to their HTTP/2 sessions, and marks the sockets of those
    // sessions ready, so that their operations run in the next Phase 1 and send the data that was read: a session
    // whose streams wait only for a read in flight asks for no other event (Http2Session::needsInputStreamPass()),
    // so a completion delivered without this mark would leave the data unsent (qore#7435); called for the
    // io_uring event of a poll and at the end of each iteration, which can take a completion that arrives after the
    // poll returned
    auto deliver_uring_completions = [&](QoreIoUring& uring) {
        std::vector<QoreIoUring::CompletedRead> completions;
        uring.processCompletions(completions);
        if (completions.empty()) {
            return;
        }
        // the descriptors are taken before the completions are delivered, as a delivery can end the session's
        // connection
        std::unordered_set<int> affected_fds;
        for (auto& cr : completions) {
            if (cr.session) {
                int fd = cr.session->getSocketFd();
                if (fd >= 0) {
                    affected_fds.insert(fd);
                }
            }
        }
        for (auto& cr : completions) {
            if (!cr.session) {
                continue;
            }
            ExceptionSink uring_xsink;
            // the data pointer is taken before the buffer is moved: cr.data points into it, and the order in which
            // the arguments are evaluated is unspecified
            const char* data = cr.data;
            cr.session->handleAsyncReadCompletion(cr.stream_id, data, cr.length, cr.error, std::move(cr.buffer),
                &uring_xsink);
            if (uring_xsink) {
                // logged and cleared: one stream's error does not end the loop
                QoreStringValueHelper err(uring_xsink.getExceptionErr());
                QoreStringValueHelper desc(uring_xsink.getExceptionDesc());
                log(QORE_LOG_LEVEL_ERROR, "io_uring completion error (stream %d): %s: %s", cr.stream_id,
                    *err ? err->c_str() : "?", *desc ? desc->c_str() : "?");
                uring_xsink.clear();
            }
        }
        for (int afd : affected_fds) {
            // the sockets registered for the descriptor
            t.loop->forEachRegistration(afd, [&](uint64_t key, int) {
                if (key & ExtraRegKeyBit) {
                    return;
                }
                auto hit = t.key_hashes.find(key);
                if (hit != t.key_hashes.end()) {
                    ready_socket_events[hit->second] |= QORE_EV_READ;
                }
            });
        }
    };
#endif

    while (true) {
#ifdef DEBUG
        // between two iterations, no step of an operation runs on the thread: the QUIC test clock parks the threads
        // here while it checks that no packet is in flight and advances (qore#8472)
        if (dbg_park.load(std::memory_order_acquire)) {
            dbgParkIoThread();
        }
#endif
        // Process commands
        if (processCommands(t, xsink)) {
            break;  // Quit command received
        }
        // An exception left pending here (ex: an object destructor run while a canceled command's PollInfo is
        // cleaned up) would otherwise persist for the rest of this iteration, where helpers that report failure
        // through the sink - typed-hash key assignment above all - cannot tell it apart from their own failure
        logAndClearStrayException("command processing", xsink);

        // Snapshot THIS THREAD'S submit_seq AFTER processCommands drained the
        // cmdq: this is the number of submits actually delivered to this thread
        // and processed this iteration.  Any submit that arrives during
        // Phase 1/2/3 below will be drained on the NEXT iteration — we must
        // NOT advance t.processed_seq past it, or waitForProcessing() will wake
        // up before the late submit is in cache.
        //
        // Per-thread (not global) is required: under multi-thread mode, the
        // global submit_seq counts submits to ALL threads' cmdqs, so a
        // post-drain snapshot of global submit_seq could include submits
        // pending on a sibling thread's cmdq, and advancing this thread's
        // processed view to that snapshot would let waitForProcessing return
        // before the sibling has installed the cache entry — the cache cleanup
        // test flake (test#2 in pipeline 49637) is the canonical symptom.
        int processed_target_this_iter = t.submit_seq.load(std::memory_order_acquire);

#ifdef DEBUG
        // the microseconds that the dbg_phase1_time_offset test hook adds to this iteration's time (qore#7480)
        int64 dbg_time_offset_us = 0;
#endif
        // Re-check cmdq after processCommands returns.  Producers mutate cmdq
        // while holding m, so taking the same lock here gives a reliable view
        // before we do normal I/O work or go back to kqueue/epoll.
        {
            AutoLocker al(m);
            if (!t.cmdq.empty()) {
                continue;
            }
#ifdef DEBUG
            if (t.dbg_phase1_time_offset) {
                bool has_ready = !ready_socket_hashes.empty() || !ready_socket_events.empty()
                    || !ready_key_events.empty() || !ssl_deferred_hashes.empty() || !t.wake_socket_hashes.empty()
                    || !t.woken_op_ids.empty();
                dbg_time_offset_us = t.dbg_phase1_time_offset(t, has_ready);
            }
#endif
        }

        // --- PHASE 1: Snapshot under lock ---
        // An operation is identified by its ID (see OpCache): Phase 2 and 3 look it up again by ID, so they never
        // apply its result to another operation that took over its key, and no copy of its key or owner is made
        struct OpToPoll {
            uint64_t op_id;
            QoreObject* spop_obj;  // Not refed - just pointer for Phase 2
            SocketPollOperationBase* spop_base; // Not refed - direct C++ poll op (or nullptr)
            bool timed_out;
            bool was_ready;  // true if this op was triggered by a ready event (kqueue/epoll)
            int ready_events;  // QORE_EV_* mask that triggered this op
            // true if the event loop reported this op's descriptor ready (not a wake or an SSL-deferred recheck)
            bool event_ready;
            // true if this op's step runs on this thread (a C++ poll operation without needsWorkerDispatch()), as
            // determined when it was queued; Phase 2 runs the step where this says, so that an op given a last
            // attempt cannot be dispatched to a callback worker (qore#7480)
            bool io_thread_step;
            // true if this op opted in to a last attempt (QoreLastAttemptPollOperation) and its
            // positive deadline has passed: its step is its last attempt, and it times out if the step asks to wait
            // again (qore#7480)
            bool last_attempt;
        };
        std::vector<OpToPoll> ops_to_poll;
        int64 poll_deadline_us = 0;

        // Consume targeted wakeup set (populated by WakeSocket commands)
        std::unordered_set<std::string> woken_hashes;

        // Merge deferred SSL hashes into ready set — these were posted by the
        // previous iteration's Phase 3 when continuePoll left SSL-buffered data.
        if (!ssl_deferred_hashes.empty()) {
            ready_socket_hashes.insert(ssl_deferred_hashes.begin(), ssl_deferred_hashes.end());
            ssl_deferred_hashes.clear();
        }

        // true if there was no memory to queue or record a wake (see wakeAll()), or, below, a close wake: every
        // operation of the thread runs again
        bool wake_all = t.wake_all.exchange(false, std::memory_order_acq_rel);
        // the sockets that closes made by other threads woke (see CloseWakeQueue)
        if (t.close_wakes) {
            AutoLocker al(t.close_wakes->l);
            try {
#ifdef DEBUG
                if (!t.close_wakes->hashes.empty() && qore_dbg_close_wake_drain_fails.load(std::memory_order_relaxed)) {
                    throw std::bad_alloc();
                }
#endif
                for (std::string& h : t.close_wakes->hashes) {
                    t.wake_socket_hashes.insert(std::move(h));
                }
            } catch (...) {
                wake_all = true;
            }
            t.close_wakes->hashes.clear();
            if (t.close_wakes->all) {
                t.close_wakes->all = false;
                wake_all = true;
            }
        }

        // Consume wake_socket_hashes (I/O-thread-only, no lock needed)
        if (!t.wake_socket_hashes.empty()) {
            woken_hashes = std::move(t.wake_socket_hashes);
            t.wake_socket_hashes.clear();
        }

        {
            // Event-driven Phase 1: only process entries that are ready, new,
            // or have expired timeouts.  O(ready + new + expired) instead of O(n).
            int64 now_us = get_epoch_us();
#ifdef DEBUG
            now_us += dbg_time_offset_us;
#endif
            ++t.phase1_gen;

            // Helper lambda: queue an entry if not already queued this generation
            // event_ready: the event loop reported the op's descriptor ready; a ready op without it was woken (a
            // WakeSocket command, a close wake) or is rechecked for SSL-buffered data
            //
            // An op whose positive deadline has passed (timed_out: Step C) times out without a step, so that
            // readiness cannot keep it alive past its deadline (level-triggered readiness, as of macOS kqueue
            // connect-ready, would otherwise do so forever).  The only exception is an op that opted in to a last
            // attempt (QoreLastAttemptPollOperation: a plain TCP accept), whose step completes
            // it or asks to wait again without starting anything: it gets exactly one last step at the expiry of its
            // deadline, whether or not the poll before this iteration reported its descriptor ready (the loop can go
            // round without polling, when a command arrives before the poll, and a capped batch of events can leave
            // the descriptor out), so that a result that is available at the deadline is delivered (ex: a connection
            // in a listener's backlog when the I/O thread gets to the listener only after the deadline); a step that
            // asks to wait again ends the op with the timeout (see Phase 2).  It gets none if it was woken in this
            // iteration (a WakeSocket command, a close wake, an SSL-deferred recheck), if its ready event carries an
            // error or hang-up flag (as of a closed descriptor, which is not usable for a clean step), or if its step
            // does not run on this thread (a step on a callback worker returns as a command, which cannot end the op
            // with its timeout) (qore#7480).  Do not apply this to timeout_us == 0: those are nonblocking probes,
            // whose first step is their probe.
            auto last_attempt_allowed = [&](const PollInfo& pinfo, bool io_thread_step) -> bool {
                return pinfo.timeout_us > 0 && pinfo.last_woken_gen != t.phase1_gen && io_thread_step
                    && qore_poll_op_completes_in_last_attempt(pinfo.spop_base);
            };
            // woken: the operation's socket was woken (a WakeSocket command, a close wake), which is kept for an
            // operation whose step runs on a worker (see PollInfo::woken_in_flight)
            auto try_queue = [&](PollInfo& pinfo, bool timed_out,
                    bool ready = false, int ready_events = 0, bool event_ready = false, bool woken = false) -> bool {
                if (ready && !event_ready) {
                    // a woken op gets no last attempt at its deadline, also if its descriptor was reported ready
                    // in this iteration as well (qore#7480)
                    pinfo.last_woken_gen = t.phase1_gen;
                }
                if (pinfo.last_queued_gen == t.phase1_gen) {
                    if (timed_out && pinfo.timeout_us > 0) {
                        // A ready fd can queue an op before Step C sees its expired operation timeout: the op gets
                        // its one last attempt with its ready event, or times out without a step (see above)
                        for (auto& queued : ops_to_poll) {
                            if (queued.op_id == pinfo.op_id && queued.was_ready) {
                                if (queued.event_ready && !(queued.ready_events & QORE_EV_ERROR)
                                        && last_attempt_allowed(pinfo, queued.io_thread_step)) {
                                    queued.last_attempt = true;
                                } else {
                                    queued.timed_out = true;
                                    queued.was_ready = false;
                                    queued.ready_events = 0;
                                    queued.event_ready = false;
                                }
                                return true;
                            }
                        }
                    }
                    return false;  // already queued this iteration
                }
                if (pinfo.continue_poll_in_flight) {
                    // dispatched to worker: the result of the step decides on the next one, and as the wake may have
                    // come after the step looked at its state, the result queues the operation again if it still
                    // waits; an operation that waits for no event would otherwise never run again
                    if (woken) {
                        pinfo.woken_in_flight = true;
                    }
                    return false;
                }
                bool io_thread_step = pinfo.spop_base && !pinfo.spop_base->needsWorkerDispatch();
                pinfo.last_queued_gen = t.phase1_gen;
                if (timed_out && last_attempt_allowed(pinfo, io_thread_step)) {
                    // Step C: the op's descriptor was not reported ready in this iteration; its last attempt is a
                    // probe of the descriptor (see above) (qore#7480)
                    ops_to_poll.push_back({pinfo.op_id, pinfo.spop_obj, pinfo.spop_base, false, false, 0, false,
                        true, true});
                    return true;
                }
                ops_to_poll.push_back({pinfo.op_id, pinfo.spop_obj, pinfo.spop_base, timed_out, ready,
                    ready_events, event_ready, io_thread_step, false});
                return true;
            };
            // queues the operation with the given ID, if it is still in the cache
            auto try_queue_id = [&](uint64_t op_id, bool timed_out, bool ready = false,
                    int ready_events = 0, bool event_ready = false, bool woken = false) -> bool {
                OpCache::node_t* node = t.cache.findId(op_id);
                return node ? try_queue(node->second, timed_out, ready, ready_events, event_ready, woken) : false;
            };

            // --- Step A: New entries (need first continuePoll) ---
            for (uint64_t op_id : t.new_entry_ids) {
                OpCache::node_t* node = t.cache.findId(op_id);
                if (!node) {
                    continue;
                }
                PollInfo& pinfo = node->second;
                // Initialize timeout and push to heap
                if (pinfo.timeout_date_us == 0 && pinfo.timeout_us >= 0) {
                    pinfo.timeout_date_us = qore_io_timeout_date_us(now_us, pinfo.timeout_us);
#ifdef DEBUG
                    dbgNoteArmedDeadline(pinfo.owner, pinfo.timeout_date_us);
#endif
                    armTimeoutHeap(t, pinfo);
                }
                try_queue(pinfo, false);
            }
            t.new_entry_ids.clear();

            // --- Step B: Ready sockets (epoll) and woken sockets (WakeSocket) ---
            auto expand_hashes = [&](const std::unordered_set<std::string>& hashes,
                    bool ready = false, bool woken = false) {
                for (auto& sock_hash : hashes) {
                    auto sit = t.sock_hash_to_ops.find(sock_hash);
                    if (sit != t.sock_hash_to_ops.end()) {
                        for (uint64_t op_id : sit->second) {
                            try_queue_id(op_id, false, ready, 0, false, woken);
                        }
                        continue;
                    }

                    // A WakeSocket command can arrive while the target operation
                    // is in the cache but before updateEventLoopRegistration()
                    // has populated sock_hash_to_ops.  Do not drop that wake:
                    // scan the cache once on the miss and queue matching ops.
                    //
                    // Match against cached_sock_hash (the current poll socket,
                    // updated each ContinuePollResult) — not pinfo.sock, which
                    // is frozen at SubmitOp time and goes stale as soon as the
                    // first continuePoll() returns a different poll socket
                    // (e.g., EventNotifier-based waits that allocate a fresh
                    // notifier each cycle).  During the submit→first-result
                    // window cached_sock_hash is empty; fall back to the
                    // submit-time socket's hash in that case so the original
                    // race that motivated the fallback is still covered.
                    for (auto& [key, pinfo] : t.cache) {
                        if (pollsSocket(pinfo, sock_hash)) {
                            try_queue(pinfo, false, ready, 0, false, woken);
                        }
                    }
                }
            };
            auto expand_ready_events = [&](const std::unordered_map<std::string, int>& ready_events) {
                for (auto& [sock_hash, event_mask] : ready_events) {
                    auto queue_if_matching = [&](PollInfo& pinfo) {
                        auto eit = t.key_events.find(pinfo.op_id);
                        if (eit == t.key_events.end()) {
                            try_queue(pinfo, false, true, event_mask, true);
                            return;
                        }
                        int matched_events = eit->second & event_mask;
                        if (event_mask & QORE_EV_ERROR) {
                            matched_events |= QORE_EV_ERROR;
                        }
                        if (matched_events) {
                            try_queue(pinfo, false, true, matched_events, true);
                        }
                    };

                    auto sit = t.sock_hash_to_ops.find(sock_hash);
                    if (sit != t.sock_hash_to_ops.end()) {
                        for (uint64_t op_id : sit->second) {
                            OpCache::node_t* node = t.cache.findId(op_id);
                            if (node) {
                                queue_if_matching(node->second);
                            }
                        }
                        continue;
                    }

                    for (auto& [key, pinfo] : t.cache) {
                        if (pollsSocket(pinfo, sock_hash)) {
                            queue_if_matching(pinfo);
                        }
                    }
                }
            };
            auto expand_ready_key_events = [&](const std::unordered_map<uint64_t, int>& ready_events) {
                for (auto& [op_id, event_mask] : ready_events) {
                    try_queue_id(op_id, false, true, event_mask, true);
                }
            };
            expand_ready_key_events(ready_key_events);
            expand_ready_events(ready_socket_events);
            expand_hashes(ready_socket_hashes, true);
            expand_hashes(woken_hashes, true, true);
            // the operations whose wake came while their step ran on a worker, and that still wait
            for (uint64_t op_id : t.woken_op_ids) {
                try_queue_id(op_id, false, true);
            }
            t.woken_op_ids.clear();
            if (t.woken_op_scan) {
                t.woken_op_scan = false;
                for (auto& [key, pinfo] : t.cache) {
                    if (pinfo.woken_in_flight && !pinfo.continue_poll_in_flight) {
                        pinfo.woken_in_flight = false;
                        try_queue(pinfo, false, true);
                    }
                }
            }
            if (wake_all) {
                // every operation of the thread runs again, as for a wake of its socket, also one whose own socket has
                // no registered descriptor (one that waits only for extra descriptors, such as another Socket's): the
                // walk records nothing; the list of the operations to run is reserved for all of them first, so that
                // queuing one cannot fail, and if the reservation fails, the fallback runs again at the next iteration
                // (nothing may leave the I/O thread)
                try {
#ifdef DEBUG
                    if (qore_dbg_close_wake_all_fails.load(std::memory_order_relaxed) > 0) {
                        qore_dbg_close_wake_all_fails.fetch_sub(1, std::memory_order_relaxed);
                        throw std::bad_alloc();
                    }
#endif
                    ops_to_poll.reserve(ops_to_poll.size() + t.cache.size());
                    for (auto& [key, pinfo] : t.cache) {
                        try_queue(pinfo, false, true, 0, false, true);
                    }
                } catch (...) {
                    t.wakeAll();
                }
            }
            // the events of the last poll have now been reported to their operations; they must not be reported
            // again when the loop goes round without polling (when a command arrives before the poll, or the poll
            // fails): an operation continued for an event may have consumed it, and would be continued again for an
            // event that is no longer there
            ready_socket_hashes.clear();
            ready_socket_events.clear();
            ready_key_events.clear();

            // --- Step C: Expired timeouts ---
            while (!t.timeout_heap.empty()) {
                auto& top = t.timeout_heap.top();
                if (top.deadline_us > now_us) {
                    // Future deadline — but check if the key is still in the
                    // cache.  Stale entries (for connections that were removed
                    // between the deadline push and now) must be skipped;
                    // otherwise poll_deadline_us is set to a stale deadline and
                    // the I/O thread sleeps until it expires, ignoring
                    // intermediate work.  Confirmed as the root cause of the
                    // scenario 4 intermittent 15-second delay in the
                    // HttpServer.qtest asyncModeH1KeepAliveServerCloseTest.
                    if (!t.cache.findId(top.op_id)) {
                        ASYNC_IO_TRACE("StepC SKIP-STALE-FUTURE op=%llu "
                            "deadline=%lld\n",
                            (unsigned long long)top.op_id, (long long)top.deadline_us);
                        t.timeout_heap.pop();
                        continue;
                    }
                    // Earliest unexpired non-stale timeout → sets poll_deadline_us
                    if (poll_deadline_us == 0 || top.deadline_us < poll_deadline_us) {
                        poll_deadline_us = top.deadline_us;
                    }
                    break;
                }
                auto te = t.timeout_heap.top();
                t.timeout_heap.pop();

                OpCache::node_t* node = t.cache.findId(te.op_id);
                if (!node) {
                    continue;  // canceled — stale heap entry
                }
                PollInfo& pinfo = node->second;
                // the operation's earliest entry has been consumed; see armTimeoutHeap()
                if (te.deadline_us == pinfo.heap_deadline_us) {
                    pinfo.heap_deadline_us = 0;
                }

                // Operation-level timeout
                if (pinfo.timeout_us >= 0 && pinfo.timeout_date_us > 0
                        && pinfo.timeout_date_us <= now_us) {
                    // a queued operation re-arms its deadlines in Phase 3; one that cannot be queued (its
                    // continuePoll() is in flight) gets them back with its result; an operation that opted in to a
                    // last attempt gets it here (see try_queue()) (qore#7480)
                    try_queue(pinfo, true);
                    continue;
                }

                // Protocol-level poll timeout (QUIC timers, heartbeat, stale detect)
                if (pinfo.poll_timeout_deadline_us > 0
                        && pinfo.poll_timeout_deadline_us <= now_us) {
                    if (try_queue(pinfo, false)) {
                        pinfo.poll_timeout_deadline_us = 0;
                    } else {
                        // Could not queue (continuePoll in flight or already queued).
                        // Re-arm with short delay so we retry on the next iteration
                        // instead of losing the timeout permanently.
                        int64 retry_us = now_us + 10000;  // 10ms retry
                        pinfo.poll_timeout_deadline_us = retry_us;
                        armTimeoutHeap(t, pinfo);
                    }
                    continue;
                }

                // An entry for a deadline that has since moved later: re-arm the operation's current deadline, which
                // armTimeoutHeap() only pushed when it was earlier than this entry
                int64 next = armTimeoutHeap(t, pinfo);
                if (next && (poll_deadline_us == 0 || next < poll_deadline_us)) {
                    poll_deadline_us = next;
                }
            }

            // Update this thread's processed counter (lock for condition
            // broadcast).  Use the value captured AFTER processCommands —
            // NOT the live t.submit_seq — so waitForProcessing() doesn't wake
            // up before a SubmitOp that arrived during Phase 1/2/3 has been
            // processed.
            {
                AutoLocker al(m);
                if (t.processed_seq.load(std::memory_order_relaxed)
                        < processed_target_this_iter) {
                    t.processed_seq.store(processed_target_this_iter,
                        std::memory_order_release);
                    processed_cond.broadcast();
                }
            }
        }

        // --- timeout_heap compaction ---
        // Entries are removed lazily: an operation that completes or is
        // canceled leaves its entries in the heap until they reach the top,
        // which for a 30 s operation timeout takes 30 s, so a busy thread
        // collects one stale entry per operation.
        // Once the heap holds more than twice as many entries as there are
        // operations, rebuild it from the cache with one entry per operation
        // that has a deadline armed (PollInfo::heap_deadline_us; see
        // armTimeoutHeap()).  An operation queued for continuePoll() in this
        // iteration has none and is re-armed with its result, so the rebuild
        // loses no deadline.  Amortized over the pushes since the last
        // rebuild, this costs O(log n) per push.
        if (t.timeout_heap.size() > 2 * t.cache.size() + TIMEOUT_HEAP_COMPACT_SLACK) {
            using TE = std::decay_t<decltype(t.timeout_heap.top())>;
            std::vector<TE> live;
            live.reserve(t.cache.size());
            for (auto& [key, pinfo] : t.cache) {
                if (pinfo.heap_deadline_us) {
                    live.push_back({pinfo.heap_deadline_us, pinfo.op_id});
                }
            }
            t.timeout_heap = std::priority_queue<TE, std::vector<TE>, std::greater<TE>>(
                std::greater<TE>(), std::move(live));
        }

        // --- timeout_heap capacity repack ---
        // std::vector doesn't shrink on pop, so priority_queue's backing vector
        // retains the peak allocation forever.  Rebuild into a fresh queue when
        // size is well below retained capacity so the old container's vector can
        // be freed.  Gated on real slack to avoid thrash; rebuild is O(n log n)
        // with n bounded by current active size (by construction small — that's
        // why we're rebuilding).  Steady-state iterations see size==capacity and
        // skip in two loads + a branch.
        {
            size_t sz = t.timeout_heap.size();
            size_t cap = timeout_heap_capacity(t.timeout_heap);
            using TE = std::decay_t<decltype(t.timeout_heap.top())>;
            if (cap > 16 && sz < cap / 4
                    && (cap - sz) * sizeof(TE) >= 1024) {
                std::priority_queue<TE, std::vector<TE>, std::greater<TE>> fresh;
                while (!t.timeout_heap.empty()) {
                    fresh.push(std::move(
                        const_cast<TE&>(t.timeout_heap.top())));
                    t.timeout_heap.pop();
                }
                t.timeout_heap = std::move(fresh);
            }
        }

        // Phase 1 registers/unregisters fds with the EventLoop, which raises EVENT-LOOP-ERROR when a socket has
        // been closed concurrently; drain it here so it cannot corrupt Phase 3's result hashes
        logAndClearStrayException("the Phase 1 snapshot", xsink);

        // --- PHASE 2: continuePoll outside lock ---
        // Pure C++ poll operations run directly on the I/O thread via
        // spop_base->continuePoll(). Qore-language poll operations and C++
        // wrappers that may call Qore, block, or perform sync I/O declare
        // needsWorkerDispatch() and are dispatched to the worker pool.
        struct PollResult {
            uint64_t op_id;
            QoreObject* spop_obj;         // Not refed - identifies the poll operation of the result
            QoreHashNode* new_poll_info;  // Refed or nullptr
            QoreHashNode* ex_hash;        // Refed or nullptr
            bool timed_out;
            bool completed;
            bool socket_wait_generation_changed;
            //! the controller's step was refused (the operation ended, or another caller runs its step): the result
            //! reports the refusal without ending the operation or releasing its claim (qore#8298)
            bool step_rejected;
            //! the exception for the code of the operation's object, which its onComplete() converts where it runs;
            //! ex_hash is the exception for the submitter's receivers (qore#9181)
            AsyncIoExceptionRef op_ex;
            //! the context of the operation's submitter, for the release of the result of an operation that is gone
            AsyncIoSandboxContext sandbox_ctx;
        };
        std::vector<PollResult> poll_results;

        // Mark the I/O thread as inside the continuePoll batch so that
        // any cancelByKey() invoked from within a poll op's continuePoll
        // is deferred via cmdq rather than taking the direct cache-erase
        // path — the direct path would invalidate the raw spop_base /
        // spop_obj pointers that ops_to_poll still holds for remaining
        // entries, producing a UAF on the next iteration.  Cleared in an
        // RAII guard so exceptions don't leave the flag dangling.
        struct BatchGuard {
            BatchGuard() { inside_continue_poll_batch = true; }
            ~BatchGuard() { inside_continue_poll_batch = false; }
        } batch_guard;

        // returns the cache entry of a queued operation, or nullptr if an earlier continuePoll() in this batch has
        // removed it or replaced it with another poll operation (a direct submit with the same key): its poll
        // operation may have been released, and a result could only be dropped
        auto find_queued = [&t](const OpToPoll& op) -> OpCache::node_t* {
            OpCache::node_t* node = t.cache.findId(op.op_id);
            return node && node->second.spop_obj == op.spop_obj ? node : nullptr;
        };

        for (auto& op : ops_to_poll) {
            OpCache::node_t* node = find_queued(op);
            if (!node) {
                continue;
            }
            // an operation whose object was deleted is not continued: the deletion sent a CancelDeletedOp command,
            // which cancels it at the next command pass; one is sent again, in case it did not reach this thread
            if (op.spop_base && isOpDeleted(op.spop_base)) {
                postDeletedOpCancel(op.spop_base, t.thread_idx);
                continue;
            }
            // likewise an operation without a C++ poll operation whose object was deleted (qore#6531)
            if (!op.spop_base && node->second.qop_registered
                    && isQoreOpDeleted(op.spop_obj, node->second.qop_gen)) {
                postDeletedObjCancel(op.spop_obj, t.thread_idx);
                continue;
            }
            // only an op whose step runs on this thread gets a last attempt (see Phase 1) (qore#7480)
            assert(!op.last_attempt || (op.spop_base && op.io_thread_step));
            PollResult result;
            result.op_id = op.op_id;
            result.spop_obj = op.spop_obj;
            result.sandbox_ctx = node->second.sandbox_ctx;
            result.new_poll_info = nullptr;
            result.ex_hash = nullptr;
            result.timed_out = op.timed_out;
            result.completed = false;
            result.socket_wait_generation_changed = false;
            result.step_rejected = false;

            result.ex_hash = makeSocketWaitGenerationException(node->second, xsink);
            if (result.ex_hash) {
                // The stale-fd guard is the terminal reason.  If the
                // operation timeout also expired, do not run timeout
                // abort/cleanup against the current socket fd.
                result.timed_out = false;
                result.socket_wait_generation_changed = true;
                poll_results.push_back(std::move(result));
                continue;
            }
            if (node->second.descriptorless_waits > 1) {
                // the operation ran again after its object was closed, and waited for the closed object again: it
                // would only run again and again
                result.ex_hash = makeDescriptorlessWaitException(node->second, xsink);
                if (result.ex_hash) {
                    // the close is the terminal reason, also if the operation's timeout expired meanwhile
                    result.timed_out = false;
                    poll_results.push_back(std::move(result));
                    continue;
                }
            }

            if (op.timed_out) {
                // Create timeout exception hash
                result.ex_hash = makeOperationTimeoutException(xsink);
            } else if (op.spop_base) {
                // C++ poll operation.  Ops that call Qore evalMethod(), block, or do
                // synchronous I/O must signal this via needsWorkerDispatch() == true;
                // those are dispatched to the worker pool just like Qore-only ops.
                // The answer was taken when the op was queued in Phase 1, which decided
                // on its last attempt with it (qore#7480)
                if (!op.io_thread_step) {
                    // C++ base delegates to Qore inner op — dispatch to worker thread
                    ensureCallDispatcher();
                    {
                        AutoLocker al(m);
                        node->second.continue_poll_in_flight = true;
                    }
                    // Remove socket from epoll while the worker is processing.
                    // Without this, level-triggered epoll keeps firing on the
                    // socket fd every iteration, causing a CPU busy loop until
                    // the worker returns; the same goes for its extra fds.
                    // Re-registration happens in ContinuePollResult handler
                    // (updateEventLoopRegistration, updateExtraFds).
                    unregisterOp(t, op.op_id, node->second.sandbox_ctx, xsink);
                    // Clear cached state so ContinuePollResult forces a full
                    // updateEventLoopRegistration (the fast path would skip
                    // re-registration if hash/events/fd-gen are unchanged)
                    node->second.cached_sock_hash.clear();
                    node->second.cached_sock_obj = nullptr;
                    this->ref();
                    op.spop_obj->ref();
                    call_dispatcher.load(std::memory_order_acquire)->dispatchContinuePollAsync(
                        op.spop_obj, this, node->first, op.op_id, t.thread_idx, node->second.owner,
                        node->second.sandbox_ctx, node->second.state_queue != nullptr, node->second.app_pgm_id,
                        node->second.hasDataReadyStreams(), node->second.receiver_view);
                    continue;  // do NOT add to poll_results
                }

                // Pure C++ — safe to call directly on the I/O thread
                ExceptionSink poll_xsink;
                ASYNC_IO_TRACE("Phase2 C++ continuePoll key='%s'\n", node->first.c_str());
                printd(5, "AsyncIoController Phase2: C++ continuePoll key='%s'\n",
                    node->first.c_str());
                if (op.was_ready && op.ready_events) {
                    op.spop_base->setReadyEvents(
                        qore_socket_poll_events_from_controller_events(op.ready_events));
                }
#ifdef DEBUG
                // a test holds the I/O thread here, committed to the step, while another thread deletes the operation
                if (qore_dbg_continue_poll_hold_armed.load(std::memory_order_relaxed)) {
                    qore_dbg_http_hold(QoreDbgHttpHoldPoint::ContinuePoll, op.spop_obj);
                }
#endif
                QoreHashNode* new_info;
                {
                    // the result replaces the operation's poll info, so a previous hash that only the operation
                    // references is lent to the call for reuse (see SocketPollInfoLender)
                    SocketPollInfoLender lender(node->second.poll_info, xsink);
                    // the exceptions and errors of the step are raised for the operation's submitter, which no sandbox
                    // context on this thread records (qore#7232)
                    AsyncIoWorkScope origin(node->second.sandbox_ctx, node->second.access_refusals);
                    // the step boundary of every caller (qore#8298); a refused step is an outcome of this submission,
                    // not a step of the operation, which another caller can be driving
#ifdef DEBUG
                    dbgRunStepSocketDrop(op.spop_base);
#endif
                    new_info = qore_socket_poll_op_continue(op.spop_base, &poll_xsink, &result.step_rejected);
                }
#ifdef DEBUG
                qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint::ControllerStepped, op.spop_base);
#endif
                // the step can have removed or replaced its own operation (a direct submit with its key), which may
                // have been released: nothing of the operation is read before its entry is found again
                node = find_queued(op);
#ifdef DEBUG
                // a test runs code here as an operation stepped later in this batch would (qore#9617); it is given
                // the operation only while its entry (which holds a reference to it) is still queued, and the entry is
                // found again afterwards, as the code can submit or cancel operations
                if (node) {
                    if (qore_dbg_controller_step_hook_t step_hook
                            = qore_dbg_controller_step_hook.load(std::memory_order_acquire)) {
                        step_hook(node->second.spop_base);
                        node = find_queued(op);
                    }
                }
#endif
                // the poll info of a step that is not used is released off the I/O thread, as it can hold the last
                // references to objects; with a reference to the operation, whose Program the release runs in
                auto release_step_info = [&](QoreHashNode* info) {
                    AsyncIoDeferredRelease refs;
                    refs.poll_info = info;
                    if (node) {
                        node->second.spop_base->ref();
                        refs.spop_base = node->second.spop_base;
                        refs.setContext(node->second.sandbox_ctx);
                    }
                    releaseOffIoThread(refs, xsink);
                };
                if (!node || isOpDeleted(node->second.spop_base)) {
                    // the result is dropped, as Phase 3 would drop it; an operation whose object was deleted while
                    // the step ran is canceled by the CancelDeletedOp command that the deletion sent
                    poll_xsink.clear();
                    if (new_info) {
                        release_step_info(new_info);
                    }
                    continue;
                }
                ASYNC_IO_TRACE("Phase2 C++ continuePoll op=%llu -> %s goal=%d\n",
                    (unsigned long long)op.op_id, new_info ? "poll_info" : "null",
                    op.spop_base->goalReached());
                printd(5, "AsyncIoController Phase2: C++ continuePoll op=%llu -> %s goalReached=%d\n",
                    (unsigned long long)op.op_id, new_info ? "poll_info" : "null",
                    op.spop_base->goalReached());
                if (poll_xsink) {
                    QoreException* ex_obj = qore_exception_sink_ops(poll_xsink).getException();
                    if (ex_obj) {
                        // also kept for onComplete(), if the operation has one (qore#9181)
                        result.ex_hash = async_io_step_exception(*ex_obj, node->second.receiver_view,
                            node->second.has_qore_on_complete,
                            node->second.spop_obj ? node->second.spop_obj->getProgram() : nullptr,
                            node->second.sandbox_ctx, result.op_ex);
                    }
                    poll_xsink.clear();
                    if (new_info) {
                        // a step can return its poll info with an exception; the exception ends the operation
                        release_step_info(new_info);
                    }
                } else if (!new_info) {
                    result.completed = true;
                } else if (qore_extra_poll_entries_check(new_info, &poll_xsink)) {
                    // an extra pollable object that the I/O thread cannot read ends the operation, as it does after a
                    // step on a callback worker; the check runs no Qore code, and the poll info, which can hold the
                    // last reference to the object, is released off the I/O thread
                    QoreException* ex_obj = qore_exception_sink_ops(poll_xsink).getException();
                    if (ex_obj) {
                        // also kept for onComplete(), if the operation has one (qore#9181)
                        result.ex_hash = async_io_step_exception(*ex_obj, node->second.receiver_view,
                            node->second.has_qore_on_complete,
                            node->second.spop_obj ? node->second.spop_obj->getProgram() : nullptr,
                            node->second.sandbox_ctx, result.op_ex);
                    }
                    poll_xsink.clear();
                    release_step_info(new_info);
                } else if (op.last_attempt) {
                    // the last attempt of an operation that opted in to one (its deadline has passed) asks to wait
                    // again: the operation times out, and readiness cannot keep it alive past its deadline
                    // (qore#7480)
                    release_step_info(new_info);
                    result.timed_out = true;
                    result.ex_hash = makeOperationTimeoutException(xsink);
                } else {
                    result.new_poll_info = new_info;
                }
                const std::string& op_owner = node->second.owner;
                const AsyncIoSandboxContext& op_sandbox_ctx = node->second.sandbox_ctx;
                qore_program_id_t op_app_id = node->second.app_pgm_id;

                // the state is read here, on the thread that ran the step, whatever its outcome; an event pushed
                // now precedes the result, which Phase 3 delivers
                if (node->second.state_queue) {
                    noteOperationState(node->second, node->second.spop_base->getStateImpl());
                }

                // the notifications of the streams of HTTP/2 and HTTP/3 operations (see dispatchStreamNotifications())
                dispatchStreamNotifications(op.spop_base, op.spop_obj, op_owner, op_sandbox_ctx, op_app_id);

                // Generic notification for any C++ op that pushed items to queues (WebSocket frame I/O, PollPipeline
                // PUSH_QUEUE, etc.), if its class has an onPollComplete() method (qore#6804)
                {
                    int pushed = op.spop_base->getAndClearItemsPushed();
                    if (pushed > 0) {
                        // an operation is told only if it has the method: a PollPipeline, whose steps push items to
                        // its queues, has none (qore#6804); looked up once, the first time it pushed items
                        int8_t& poll_complete = node->second.poll_complete;
                        if (poll_complete < 0) {
                            poll_complete = op.spop_obj->getClass()->findMethod("onPollComplete") ? 1 : 0;
                        }
                        if (poll_complete) {
                            ensureCallDispatcher();
                            op.spop_obj->ref();
                            call_dispatcher.load(std::memory_order_acquire)->dispatchPollCompleteAsync(
                                op.spop_obj, op_owner, op_sandbox_ctx, op_app_id);
                        }
                    }
                }
            } else {
                // Qore poll operation — always dispatch to worker thread.
                // The I/O thread must remain clean: no Qore-language callbacks,
                // no blocking calls (e.g. waitForReady(), Condition::wait()),
                // and no synchronous I/O on the I/O thread.  Dispatching to a
                // worker satisfies all three constraints regardless of whether
                // the Qore program is trusted or sandboxed.
                // getAndClearDataReadyStreams(), if the operation has it, is called by the
                // worker after continuePoll() (see DT_CONTINUE_POLL handler) and dispatched
                // via enqueueStreamDataDispatch() without returning to the I/O thread.
                ensureCallDispatcher();
                {
                    AutoLocker al(m);
                    node->second.continue_poll_in_flight = true;
                }
                // Remove socket and extra fds from epoll while the worker is processing
                // (same rationale as the C++ needsWorkerDispatch path above)
                unregisterOp(t, op.op_id, node->second.sandbox_ctx, xsink);
                // Clear cached state so ContinuePollResult forces re-registration
                node->second.cached_sock_hash.clear();
                node->second.cached_sock_obj = nullptr;
                this->ref();  // keep controller alive until worker delivers result
                op.spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchContinuePollAsync(
                    op.spop_obj, this, node->first, op.op_id, t.thread_idx, node->second.owner,
                    node->second.sandbox_ctx, node->second.state_queue != nullptr, node->second.app_pgm_id,
                    node->second.hasDataReadyStreams(), node->second.receiver_view);
                continue;  // do NOT add to poll_results
            }

            poll_results.push_back(std::move(result));
        }

        // Phase 2 collects per-operation exceptions into each PollResult's ex_hash; anything left in the shared
        // sink belongs to no operation and must not follow us into Phase 3's result-hash construction
        logAndClearStrayException("a Phase 2 continuePoll()", xsink);

        // --- PHASE 3: Update cache (I/O-thread-only) + deferred delivery ---
        std::vector<DeferredDelivery> deferred_deliveries;
        // the abort() calls dispatched to workers, each with the delivery of its result; see AbortThenDeliverTask
        std::vector<DeferredAbort> deferred_aborts;
        bool do_autostop = false;

        {
            for (auto& result : poll_results) {
                // one operation's teardown (socket close, PollInfo cleanup, Qore destructors) must not leave an
                // exception pending for the operations processed after it in this same batch
                logAndClearStrayException("a completed operation's teardown", xsink);
                OpCache::node_t* node = t.cache.findId(result.op_id);
                if (!node || node->second.spop_obj != result.spop_obj) {
                    // Operation was canceled (or replaced by another poll operation) during Phase 2; the result
                    // must not keep what is freed here
                    releaseStepResult(result.new_poll_info, result.ex_hash, result.sandbox_ctx, xsink);
                    // its values can have destructors (see AsyncIoHeldException; qore#9181)
                    releaseHeldException(result.op_ex, AsyncIoSandboxContext(), xsink);
                    continue;
                }

                PollInfo& pinfo = node->second;
                // valid until the operation is removed from the cache below
                const std::string& key = node->first;

                if (result.ex_hash || result.timed_out || result.completed) {
                    ASYNC_IO_TRACE("Phase3 REMOVE key='%s' ex=%p timeout=%d completed=%d\n",
                        key.c_str(), (void*)result.ex_hash, (int)result.timed_out,
                        (int)result.completed);
                    // Operation finished (error, timeout, or completed): it is processed in place below, without
                    // registrations (see retireOp())
                    unregisterOp(t, result.op_id, node->second.sandbox_ctx, xsink);

                    // an abort() dispatched to a worker is dispatched below, with the delivery of the result,
                    // which must follow it (see AbortThenDeliverTask)
                    bool async_abort = false;
                    // Promote an operation woken during module cleanup only now that it has actually completed,
                    // so long-lived operations woken to send data are not counted as cleanup work (qore#10187)
                    applyModuleCleanupWokenCompletion(pinfo);

                    // the abort(), the completion and the result of the operation are raised for its submitter, as its
                    // steps are (qore#7286)
                    AsyncIoWorkScope origin(pinfo.sandbox_ctx, pinfo.access_refusals);
                    if (result.timed_out) {
                        bool worker_abort = pinfo.has_qore_abort
                            || (pinfo.spop_base && pinfo.spop_base->needsWorkerDispatch());
                        if (worker_abort && on_async_io_thread) {
                            async_abort = true;
                        } else if (pinfo.spop_base && !pinfo.has_qore_abort) {
                            // the shared abort entry: it never overlaps a step of another caller (qore#8311)
                            qore_socket_poll_op_abort(pinfo.spop_base, xsink);
                        } else {
                            callAbort(pinfo.spop_obj, xsink);
                        }
                    }

                    if (result.step_rejected) {
                        // the controller's step was refused: the operation ended already, or another caller runs its
                        // step; the refusal is reported to the submitter, and neither ends the operation nor releases
                        // its claim (qore#8298)
                    } else if (result.socket_wait_generation_changed) {
                        // the operation is ended without abort(), which can close the descriptor that the socket
                        // has now; its claim on the socket is released before its result is delivered, as the
                        // operation object can outlive the delivery (its last references can be released on a
                        // callback worker).  A socket operation cannot release it in handleCompletion(): abort()
                        // decides whether its socket is closed, and one dispatched to a callback worker runs after
                        // handleCompletion().  Other operations that claim a socket release it in handleCompletion().
                        // The operation has ended: it is marked so, and is not continued again against the
                        // descriptor that the socket has now (qore#8298)
                        if (pinfo.spop_base) {
                            qore_socket_poll_op_end_with_error(pinfo.spop_base);
                        }
                    } else if (!result.timed_out && pinfo.spop_base) {
                        // an operation that ended with an error or reached its goal releases its claim on the socket
                        // now, before its result is delivered: the code that still references it (until its object is
                        // released, which can be much later) can start a new operation on the socket at once
                        // (qore#8298); an operation that timed out was aborted above, which released it and decided
                        // whether the socket is closed
                        qore_socket_poll_op_release_claim_if_ended(pinfo.spop_base, result.ex_hash != nullptr);
                    }

                    // a refused step completes only the submission: the operation's completion is left to the caller
                    // that drives it (qore#8298)
                    bool handled = pinfo.spop_base && !result.step_rejected
                        ? pinfo.spop_base->handleCompletion(false, result.ex_hash, xsink)
                        : false;
                    // the streams that the operation ended there for an error of the controller are told, as after a
                    // poll step or an abort: no further step runs for the operation (qore#9096)
                    if (result.ex_hash && !result.step_rejected && pinfo.spop_base && pinfo.spop_obj) {
                        dispatchStreamNotifications(pinfo.spop_base, pinfo.spop_obj, pinfo.owner, pinfo.sandbox_ctx,
                            pinfo.app_pgm_id);
                    }
                    bool deliver_result = pinfo.queue || pinfo.has_qore_on_complete || !handled;

                    // Build result hash (buildResultHash does refSelf on ex_hash)
                    QoreHashNode* result_hash = deliver_result
                        ? buildResultHash(pinfo, false, result.ex_hash, xsink)
                        : nullptr;
                    // Deref our copy of ex_hash — buildResultHash already refSelf'd it when used; the last reference
                    // can hold objects with destructors
                    if (result.ex_hash && result_hash && !result.ex_hash->is_unique()) {
                        result.ex_hash->deref(xsink);
                        result.ex_hash = nullptr;
                    } else if (result.ex_hash) {
                        QoreHashNode* no_poll_info = nullptr;
                        releaseStepResult(no_poll_info, result.ex_hash, pinfo.sandbox_ctx, xsink);
                    }

                    // the exception for onComplete(), which converts it for the code of the operation's object
                    // (qore#9181)
                    AsyncIoExceptionRef op_ex;
                    if (pinfo.has_qore_on_complete && deliver_result) {
                        op_ex = std::move(result.op_ex);
                    }
                    // one that is not delivered is released off this thread (see AsyncIoHeldException)
                    releaseHeldException(result.op_ex, pinfo.sandbox_ctx, xsink);
                    if (async_abort) {
                        // dispatched with the deliveries below, so that the result follows the operation's last state
                        // event and the update of the cache, as the results delivered there do
                        pinfo.spop_obj->ref();
                        deferred_aborts.push_back(DeferredAbort{pinfo.spop_obj, pinfo.owner, pinfo.sandbox_ctx,
                            deliver_result
                                ? new AbortThenDeliverTask(this, makeDeferredDelivery(key, pinfo, result_hash,
                                    std::move(op_ex)))
                                : nullptr,
                            deliver_result && pinfo.has_qore_on_complete && result_hash, pinfo.app_pgm_id});
                    } else if (deliver_result) {
                        // Prepare deferred delivery
                        deferred_deliveries.push_back(makeDeferredDelivery(key, pinfo, result_hash,
                            std::move(op_ex)));
                    }

                    // Terminal completion (error/timeout/completed) committed
                    // for this op (or consumed by C++ handleCompletion when
                    // deliver_result is false, in which case there is no
                    // queue): the cleanup() backstop below must not
                    // synthesize a duplicate.
                    pinfo.completion_delivered = true;

                    // Signal any cancel waiter for this key.
                    {
                        AutoLocker al(m);
                        signalCancelLocked(key);
                    }

                    // Close the socket when the operation indicates the connection
                    // is dead.  Controller-level timeouts cancel the operation, but
                    // do not by themselves prove the socket is unusable; sync wrappers
                    // depend on timeout preserving the fd.
                    // This prevents fd accumulation when the remote closes and the
                    // Qore-level cleanup forgets to call close().
                    //
                    // For QUIC (UDP) sockets: client operations return
                    // needsCloseOnComplete()=true (dedicated socket per connection);
                    // server operations return false (shared socket, many sessions).
                    bool should_close = false;
                    // a refused step closes nothing: the operation and its socket belong to the caller that drives
                    // its step (qore#8298)
                    if (result.step_rejected) {
                    } else if (result.ex_hash && !result.timed_out) {
                        // Error path: close unless this is only the controller's
                        // operation timeout or fd-generation guard.  The guard
                        // means the wait observed a stale fd; closing here could
                        // close a replacement fd owned by the socket.
                        should_close = !result.socket_wait_generation_changed;
                    }
                    if (!should_close && !result.step_rejected && pinfo.spop_base
                            && pinfo.spop_base->needsCloseOnComplete()) {
                        // C++ operation declares the connection is terminal
                        should_close = true;
                    }
                    if (should_close && pinfo.sock) {
                        int fd = pinfo.sock->getPollableDescriptor();
                        if (fd >= 0) {
                            ASYNC_IO_TRACE("Phase3 CLOSE fd=%d key='%s'\n", fd,
                                key.c_str());
                            pinfo.sock->closeIo(xsink);
                        }
                    }

                    // Clean up and remove from cache
                    pinfo.cleanup(xsink);
                    t.removeUnregisteredOp(result.op_id);
                } else {
                    // Operation still pending - update poll_info
                    releaseOpPollInfo(pinfo, xsink);
                    pinfo.poll_info = result.new_poll_info;

                    // Update EventLoop registration and cache sock_hash for O(1) Phase 1 lookup
                    if (!result.new_poll_info) {
                        // No poll_info — needs unconditional polling next iteration
                        pinfo.cached_sock_hash.clear();
                        pinfo.socket_wait_generation_valid = false;
                        pinfo.cached_sock_obj = nullptr;
                        t.new_entry_ids.push_back(result.op_id);
                    } else {
                        // Extract events from poll_info (single hash lookup)
                        int events = (int)result.new_poll_info->getKeyValue("events").getAsBigInt();

                        // Fast path: if socket identity, events, AND fd generation
                        // are unchanged, skip updateEventLoopRegistration entirely —
                        // no getReferencedPrivateData, no epoll_ctl/kqueue, no hash
                        // lookups.  This is the steady-state path for echo/streaming.
                        //
                        // The cached_sock_obj pointer-compare catches the case where
                        // a single poll op transitions to polling a different socket
                        // — e.g. SocketAcceptPollOperation moving from the listener
                        // fd to the accepted client fd when SSL_accept returns
                        // WANT_READ.  Without this check the listener and client
                        // share the same cached events (POLLIN), so the events-only
                        // check would wrongly skip registration and the client fd
                        // would never enter epoll/kqueue.
                        //
                        // The fd generation check is essential for QUIC connection
                        // migration: the socket object and events stay the same, but
                        // migrateConnection() swaps the fd and bumps the generation.
                        // On macOS, closing a kqueue-monitored fd silently removes
                        // the filter without delivering an event.  Without this check,
                        // the new fd is never registered and the connection hangs.
                        QoreValue sock_v = result.new_poll_info->getKeyValue("socket");
                        QoreObject* new_sock_obj = sock_v.getType() == NT_OBJECT
                            ? sock_v.get<QoreObject>() : nullptr;
                        // an operation that waited for an object without a descriptor waits for it again: it is
                        // seen again if the object still has none (see updateEventLoopRegistration())
                        bool needs_full_update = pinfo.cached_sock_hash.empty()
                            || events != pinfo.cached_events
                            || new_sock_obj != pinfo.cached_sock_obj
                            || pinfo.descriptorless_waits;
                        // also takes the fd snapshot for the next wait; nothing below changes the socket's fd
                        bool force_fd_reregister = refreshSocketWaitGeneration(pinfo,
                            result.new_poll_info);
                        if (force_fd_reregister) {
                            needs_full_update = true;
                        }
                        if (pinfo.spop_base) {
                            uint32_t gen = pinfo.spop_base->getFdGeneration();
                            if (gen != pinfo.cached_fd_gen) {
                                pinfo.cached_fd_gen = gen;
                                needs_full_update = true;
                                force_fd_reregister = true;
                            }
                        } else if (pinfo.spop_obj
                                && pinfo.spop_obj->getClass()->getClass(CID_SOCKETPOLLOPERATIONBASE)) {
                            SocketPollOperationBase* spop =
                                static_cast<SocketPollOperationBase*>(
                                    pinfo.spop_obj->getReferencedPrivateData(
                                        CID_SOCKETPOLLOPERATIONBASE, xsink));
                            if (spop) {
                                uint32_t gen = spop->getFdGeneration();
                                if (gen != pinfo.cached_fd_gen) {
                                    pinfo.cached_fd_gen = gen;
                                    needs_full_update = true;
                                    force_fd_reregister = true;
                                }
                                releasePollOperation(spop, xsink, pinfo.sandbox_ctx);
                            }
                        }

                        std::string sock_hash;
                        if (needs_full_update) {
#ifdef DEBUG
                            // a test can delete the object waited for here (qore#8092)
                            dbgTakeWaitRegistrationPause(key, t.thread_idx);
#endif
                            QoreObject* poll_sock = getSocketFromPollInfo(result.new_poll_info,
                                sock_hash, events, pinfo.sandbox_ctx, xsink);
                            if (!*xsink && poll_sock && sock_hash.empty()) {
                                // the object was deleted after the step: the operation runs again, and is ended for
                                // it (see makeSocketWaitGenerationException()), as no event comes for it (qore#8092)
                                t.new_entry_ids.push_back(result.op_id);
                            } else if (!*xsink && poll_sock) {
                                pinfo.cached_sock_hash = sock_hash;
                                pinfo.cached_events = events;
                                pinfo.cached_sock_obj = poll_sock;
                                ASYNC_IO_TRACE("Phase3 UPDATE key='%s' sock='%s' events=%d\n",
                                    key.c_str(), sock_hash.c_str(), events);
                                auto registration = updateEventLoopRegistration(t, result.op_id, poll_sock,
                                    sock_hash, events, force_fd_reregister, pinfo.sandbox_ctx, xsink);
                                if (!finishWaitRegistration(t, *node, registration, xsink)) {
                                    // The cache owned this reference. The ready-socket pass below must skip it.
                                    result.new_poll_info = nullptr;
                                    continue;
                                }
                                pinfo.submit_route_sock_hash.clear();
                                pinfo.submit_route_thread_idx = -1;
                                updateExtraFds(t, result.op_id, poll_sock, result.new_poll_info,
                                    pinfo.sandbox_ctx, xsink);
#if defined(__linux__) && defined(HAVE_IO_URING)
                                if (t.loop->getIoUring()) {
                                    ExceptionSink uring_xsink;
                                    // looked up without raising: the object can be a pollable that is not a Socket
                                    // (an EventNotifier, a File), or deleted meanwhile (qore#8116)
                                    QoreSocketObject* so =
                                        static_cast<QoreSocketObject*>(
                                            poll_sock->getReferencedPrivateDataIfExists(CID_SOCKET));
                                    if (so) {
                                        Http2SessionPtr h2s =
                                            so->priv->socket->priv->h2_session;
                                        if (h2s && !h2s->hasIoUring()) {
                                            h2s->setIoUring(t.loop->getIoUring());
                                        }
                                        releasePollable(so, &uring_xsink, &pinfo.sandbox_ctx);
                                    }
                                    if (uring_xsink) {
                                        uring_xsink.clear();
                                    }
                                }
#endif
                            }
                            sock_hash = pinfo.cached_sock_hash;
                        } else {
                            sock_hash = pinfo.cached_sock_hash;
                            // The primary registration is unchanged, but the
                            // operation's auxiliary fd set can still change
                            // underneath it.  Happy Eyeballs (RFC 8305) starts an
                            // additional racing connect fd when the 250ms stagger
                            // fires: the socket object, the events and the tracked
                            // operation's fd generation all stay the same (the
                            // generation is bumped on the *inner* connect poll
                            // operation, which is not what the controller tracks
                            // for wrapped ops such as the HTTP/1.1 and HTTP/2
                            // client poll operations).  Without this the new fd is
                            // never added to the event loop, so its connect
                            // completion delivers no event.
                            if (new_sock_obj
                                    && extraFdsChanged(t, result.op_id, result.new_poll_info,
                                        pinfo.sandbox_ctx)) {
                                ASYNC_IO_TRACE("Phase3 EXTRA-FDS key='%s' sock='%s'\n",
                                    key.c_str(), sock_hash.c_str());
                                // use a private sink: extra fd registration failures are
                                // already non-fatal inside updateExtraFds(), and leaving a
                                // dirty sink here would silently skip the typed-container
                                // assignments made further down this loop iteration
                                ExceptionSink extra_xsink;
                                updateExtraFds(t, result.op_id, new_sock_obj,
                                    result.new_poll_info, pinfo.sandbox_ctx, &extra_xsink);
                                if (extra_xsink) {
                                    extra_xsink.clear();
                                }
                            }
                            // an operation that waits again for its object, which is a regular file (a File), has
                            // consumed its readiness without reaching its goal (Socket::poll()'s operation, for
                            // example, before its caller is ready for the result): the file is reported ready again,
                            // as poll(2) reports it to every wait, instead of the operation waiting until its timeout
                            rearmIfAlwaysReady(t, sock_hash);
                        }

                        // Defer SSL pending check to next iteration (nginx pattern).
                        // We always re-defer when hasPendingData() is true — the
                        // previous `already_deferred` guard was too aggressive:
                        // it blocked re-deferring after a single extra iteration,
                        // but HTTP/2 sessions can have pending protocol work
                        // (WINDOW_UPDATE, SETTINGS_ACK that nghttp2 has yet to
                        // produce: Http2Session::wantWriteNow()) that requires
                        // multiple iterations to flush.  Without re-deferring,
                        // the peer stalls waiting for flow control credits and
                        // the connection deadlocks.  Output that the socket
                        // refused is not such work: the operation waits for
                        // SOCK_POLLOUT for it (qoretechnologies/qore#7641).
                        //
                        // Busy-loop prevention: ssl_deferred_hashes triggers
                        // poll(timeout_ms=0), but hasPendingData() returns false
                        // as soon as the pending work is flushed, so the loop is
                        // self-terminating.  For true partial-TLS-record scenarios
                        // (SSL_pending>0 but not enough for a complete H2 frame),
                        // continuePoll will read the remaining bytes, clearing
                        // SSL_pending, and subsequent iterations won't re-defer.
                        if (pinfo.sock && pinfo.sock->hasPendingData()) {
                            ssl_deferred_hashes.insert(sock_hash);
                        }

                        // an operation that serves more than one request without completing renews its timeout,
                        // which covers one request
                        if (pinfo.timeout_us >= 0 && pinfo.timeout_date_us > 0) {
                            bool renew = false;
                            if (pinfo.spop_base) {
                                renew = pinfo.spop_base->renewsTimeout();
                            } else if (pinfo.spop_obj
                                    && pinfo.spop_obj->getClass()->getClass(CID_SOCKETPOLLOPERATIONBASE)) {
                                SocketPollOperationBase* spop = static_cast<SocketPollOperationBase*>(
                                    pinfo.spop_obj->getReferencedPrivateData(CID_SOCKETPOLLOPERATIONBASE, xsink));
                                if (spop) {
                                    renew = spop->renewsTimeout();
                                    releasePollOperation(spop, xsink, pinfo.sandbox_ctx);
                                }
                            }
                            if (renew) {
                                pinfo.timeout_date_us = qore_io_timeout_date_us(get_epoch_us(), pinfo.timeout_us);
                            }
                        }

                        // Arm the operation timeout in the heap for Phase 1 Step C
                        if (pinfo.timeout_us >= 0 && pinfo.timeout_date_us > 0) {
                            armTimeoutHeap(t, pinfo);
                            // Ensure poll wakes in time for this deadline.
                            // Phase 1 Step C computed poll_deadline_us BEFORE this
                            // re-push.  For a timeout=0 op (or any already-expired
                            // deadline), Step A pushed the deadline, Step C popped it
                            // and called try_queue(timed_out=true) which returned
                            // false because Step A had already queued with
                            // timed_out=false — the heap entry was dropped.  Without
                            // this update poll_deadline_us stays 0 and poll() blocks
                            // indefinitely, so Step C never gets a chance to fire the
                            // timeout on the next iteration.  Observed as
                            // immediateTimeoutTest hanging with QORE_IO_THREADS>=2
                            // when the assigned I/O thread has no other work to
                            // drive its poll deadline.
                            if (poll_deadline_us == 0
                                    || pinfo.timeout_date_us < poll_deadline_us) {
                                poll_deadline_us = pinfo.timeout_date_us;
                            }
                        }

                        // Protocol-level poll timeout (QUIC timers, heartbeat)
                        {
                            QoreValue ptv = result.new_poll_info->getKeyValue("poll_timeout_ms");
                            if (!ptv.isNullOrNothing()) {
                                int64 deadline = getPollTimeoutDeadline(ptv.getAsBigInt());
                                pinfo.poll_timeout_deadline_us = deadline;
                                armTimeoutHeap(t, pinfo);
                                // Ensure the event loop wakes in time for this
                                // deadline — poll_deadline_us was computed in
                                // Phase 1 before this entry existed.
                                if (poll_deadline_us == 0
                                        || deadline < poll_deadline_us) {
                                    poll_deadline_us = deadline;
                                }
                            } else {
                                pinfo.poll_timeout_deadline_us = 0;
                            }
                        }
                    }
                }
            }

            // A result that waits again is not re-queued here: the event loop's readiness is level-triggered on
            // every platform (epoll without EPOLLET; kqueue filters without EV_CLEAR, see QoreEventLoop), so it
            // reports the descriptor again for as long as it is ready, also the writability of a socket whose
            // non-blocking connect completed, whose check reads the pending error (SO_ERROR) and confirms the
            // connection with a zero-byte send (qore_socket_check_connect_ready()).  A re-queue of a wait for
            // writability stepped a send to a peer that does not read continuously: a woken operation counts as
            // ready, so its step, which found the buffer still full, was re-queued in turn (qore#7721)

            // Check autostop (only if no deliveries pending — recheck after delivery)
            do_autostop = checkAutostop(t, !deferred_deliveries.empty() || !deferred_aborts.empty(),
                poll_deadline_us);
        }

        // Deliver results outside lock — onComplete dispatched to worker threads
        for (auto& dd : deferred_deliveries) {
            deliverDeferred(dd, xsink);
        }
        if (!deferred_aborts.empty()) {
            ensureCallDispatcher();
            for (auto& da : deferred_aborts) {
                call_dispatcher.load(std::memory_order_acquire)->dispatchAbortAsync(da.spop_obj, da.owner,
                    std::move(da.sandbox_ctx), da.after_abort, da.after_abort_on_complete, da.app_pgm_id);
            }
        }

        // Re-check autostop after deliveries (callbacks may have submitted new ops)
        if (!do_autostop && (!deferred_deliveries.empty() || !deferred_aborts.empty())) {
            do_autostop = checkAutostop(t, false, poll_deadline_us);
        }

        if (do_autostop) {
            log(QORE_LOG_LEVEL_DEBUG, "all operations completed; exiting I/O thread (autostop)");
            break;
        }

        // Phase 3's cache updates and result deliveries report failures through the iteration sink
        // (event loop registration above all).  An exception left pending here would survive into
        // the poll below, where the post-poll check cannot tell it apart from a poll failure and
        // reports it as one - the "EventLoop::poll() error: ... epoll_ctl(DEL) failed"
        // misattribution
        logAndClearStrayException("a Phase 3 cache update or result delivery", xsink);

        // Calculate poll timeout
        int timeout_ms = -1;  // Wait indefinitely by default
        if (!ssl_deferred_hashes.empty() || !t.wake_socket_hashes.empty() || !t.new_entry_ids.empty()
                || !t.woken_op_ids.empty() || t.woken_op_scan) {
            // Deferred data discovered in Phase 3 — don't block in
            // kqueue/epoll, just check for new kernel events and return
            // immediately so the next iteration processes the deferred
            // hashes.  wake_socket_hashes is set by WakeSocket commands,
            // close wakes and the results of steps on workers that left
            // application-level data buffered (hasPendingData()).
            // new_entry_ids is set in this iteration by a submit made on the I/O thread (a continuePoll() of Phase 2)
            // or by a result with no poll info: no event comes for such an operation before its first step;
            // woken_op_ids by the result of a step during which the operation was woken (PollInfo::woken_in_flight)
            timeout_ms = 0;
        } else if (poll_deadline_us > 0) {
            int64 now_us = get_epoch_us();
            timeout_ms = qore_async_io_deadline_to_poll_timeout_ms(poll_deadline_us, now_us);
        }

        // Catch up t.processed_seq before blocking in poll.  Worker-thread
        // cancel/cancelByOwner/cancelByProgram push commands and bump
        // t.submit_seq under lock m, but the I/O thread's Phase 1 snapshot may
        // have already read t.submit_seq before the bump.  This re-check
        // under lock provides happens-before ordering with the worker's
        // push+bump sequence.  Without this re-check, poll(-1) would block
        // indefinitely and waitForProcessing() would time out.
        {
            AutoLocker al(m);
            int current_submit = t.submit_seq.load(std::memory_order_acquire);
            int current_processed = t.processed_seq.load(std::memory_order_relaxed);
            if (current_processed < current_submit && t.cmdq.empty()) {
                ASYNC_IO_TRACE("advance t.processed_seq[%d]: %d -> %d (pre-poll recheck)\n",
                    t.thread_idx, current_processed, current_submit);
                t.processed_seq.store(current_submit, std::memory_order_release);
                processed_cond.broadcast();
            } else if (current_processed < current_submit) {
                ASYNC_IO_TRACE("BLOCKED t.processed_seq[%d]=%d t.submit_seq=%d "
                    "cmdq-nonempty\n", t.thread_idx, current_processed,
                    current_submit);
            }
        }

        // Final pre-poll cmdq re-check.  A worker may have pushed a command
        // between the post-processCommands re-check and here, while we were
        // doing Phase 1/2/3 + deferred deliveries.  Reading cmdq.empty() under
        // the same mutex used by producers provides happens-before for the
        // push, so a command completed before this point cannot be hidden by
        // the MPSC queue's producer visibility window.
        {
            AutoLocker al(m);
#ifdef DEBUG
            // test hook: a command can be pushed at this point, as by another thread
            if (t.dbg_before_poll) {
                t.dbg_before_poll(t);
            }
            // test hook: a thread to hold goes back to the top of its loop, where it is held before its command queue
            // (see dbgHoldIoCommands()); checked under the lock with which the hook is set, as the notification of
            // the hook can have been acknowledged with the commands of the iteration
            if (t.dbg_hold_commands) {
                continue;
            }
            // the same for the QUIC test clock's park (see dbgParkIoThreads()): it sets the flag before it notifies
            // the threads under this lock, so a thread that does not see the flag here gets the notification after
            // it acknowledged those of this iteration, and its poll returns (qore#8472)
            if (dbg_park.load(std::memory_order_acquire)) {
                continue;
            }
#endif
            if (!t.cmdq.empty()) {
                continue;
            }
            // Mark that this thread is committed to entering poll() so producers wake it only when needed
            t.waiting_in_poll = true;
        }

        // Poll for events
        ASYNC_IO_TRACE("poll: timeout_ms=%d deadline=%lld registered_fds=%d cache_size=%d\n",
            timeout_ms, (long long)poll_deadline_us,
            (int)t.registered_fds.size(), (int)t.cache.size());
        // counted for getInfo() (qoretechnologies/qore#7641)
        ++t.polls;
        if (!timeout_ms) {
            ++t.immediate_polls;
        }
        int count = t.loop->poll(poll_events, timeout_ms, xsink);
        if (*xsink) {
            QoreStringValueHelper err(xsink->getExceptionErr());
            QoreStringValueHelper desc(xsink->getExceptionDesc());
            log(QORE_LOG_LEVEL_ERROR, "EventLoop::poll() error: %s: %s",
                *err ? err->c_str() : "?", *desc ? desc->c_str() : "?");
            xsink->clear();
            continue;
        }

        // Build ready socket hash set: always clear first, then populate from poll results
        ASYNC_IO_TRACE("poll returned: count=%d (timeout_ms=%d)\n",
            count, timeout_ms);
        ready_socket_hashes.clear();
        ready_socket_events.clear();
        ready_key_events.clear();

        // Collect timer events and socket events from poll results
        struct TimerEvent {
            int64_t id;
            QoreValue udata;
            std::string owner;
            AsyncIoSandboxContext sandbox_ctx;
            AsyncIoRuntimeOptions runtime_po;
            qore_program_id_t cb_app_id;
            QoreAsyncQueueSlotPtr queue_slot;
        };
        std::vector<TimerEvent> timer_events;
        //! the cancel callbacks of the timers that fired, released after the lock (qore#7116)
        std::vector<AsyncIoDeferredRelease> fired_cancel_refs;
        ResolvedCallReferenceNode* cb_snapshot = nullptr;
        // the options of the code that set the timer callback, taken with it
        AsyncIoRuntimeOptions cb_snapshot_po;

        // Process poll results in two passes:
        // Pass 1: socket events (I/O-thread-only state, no lock needed)
        // Pass 2: timer events (need lock for timer_info_map + timer_callback)
        if (count > 0) {
            size_t timer_event_count = 0;
            for (int i = 0; i < count; ++i) {
                if (poll_events[i].events & QORE_EV_TIMER) {
                    ++timer_event_count;
#if defined(__linux__) && defined(HAVE_IO_URING)
                } else if (poll_events[i].events & QORE_EV_IOURING) {
                    // io_uring completions — I/O thread only
                    QoreIoUring* uring = t.loop->getIoUring();
#ifdef DEBUG
                    // a test leaves the completions to the drain at the end of the iteration, as when they arrive
                    // after the poll returned (qore#7435)
                    if (qore_dbg_io_uring_completions_deferred()) {
                        uring = nullptr;
                    }
#endif
                    if (uring) {
                        deliver_uring_completions(*uring);
                    }
#endif
                } else if (poll_events[i].fd >= 0) {
                    // each event is for one registration of the descriptor (I/O thread only, no lock): an
                    // operation's extra fd, or a socket
                    int event_mask = poll_events[i].events & (QORE_EV_READ | QORE_EV_WRITE | QORE_EV_ERROR);
                    uint64_t key = poll_events[i].key;
                    if (key & ExtraRegKeyBit) {
                        uint64_t op_id = key & ~ExtraRegKeyBit;
                        if (t.cache.findId(op_id)) {
                            ready_key_events[op_id] |= event_mask;
                        } else {
                            removeOrphanRegistration(t, poll_events[i].fd, key);
                        }
                    } else if (key) {
                        // key 0 is the thread's notifier (QoreEventLoop::add()); the keys of sockets start at 1
                        auto hit = t.key_hashes.find(key);
                        if (hit != t.key_hashes.end() && socketHasOperation(t, hit->second)) {
                            ready_socket_events[hit->second] |= event_mask;
                        } else {
                            removeOrphanRegistration(t, poll_events[i].fd, key);
                        }
                    }
                }
            }
            // Pass 2: timer events under lock (only when timers actually fired)
            if (timer_event_count > 0) {
                AutoLocker al(m);
                // Pre-reserve so push_back cannot throw after dispatched_timers.emplace()
                timer_events.reserve(timer_events.size() + timer_event_count);
                fired_cancel_refs.reserve(fired_cancel_refs.size() + timer_event_count);
                for (int i = 0; i < count; ++i) {
                    if (poll_events[i].events & QORE_EV_TIMER) {
                        int64_t tid_val = poll_events[i].timer_id;
                        auto it = timer_info_map.find(tid_val);
                        if (it != timer_info_map.end()) {
                            // Record dispatched timer under the same lock before erasing from timer_info_map so
                            // cancelTimer() has no gap between armed and dispatched states (qore#8925)
                            dispatched_timers.emplace(tid_val, DispatchedTimerInfo{
                                it->second.cb_app_id, it->second.for_app,
                                it->second.adder_gen, it->second.app_pgm_id});
                            if (it->second.cancel_cb.hasNode()) {
                                // the timer fires: its cancel callback is not run (see TimerInfo::cancel_cb), and it
                                // is released off the I/O thread below
                                AsyncIoDeferredRelease cancel_refs;
                                cancel_refs.udata = it->second.cancel_cb;
                                cancel_refs.setContext(it->second.sandbox_ctx);
                                it->second.cancel_cb = QoreValue();
                                fired_cancel_refs.push_back(cancel_refs);
                            }
                            timer_events.push_back({tid_val, it->second.udata, std::move(it->second.owner),
                                std::move(it->second.sandbox_ctx), std::move(it->second.runtime_po),
                                it->second.cb_app_id, std::move(it->second.queue_slot)});
                            timer_info_map.erase(it);
                        }
                    }
                }
                if (!timer_events.empty() && timer_callback) {
                    cb_snapshot = timer_callback;
                    cb_snapshot->ref();
                    cb_snapshot_po = timer_callback_po;
                }
            }
        }

        for (auto& refs : fired_cancel_refs) {
            releaseOffIoThread(refs, xsink);
        }
        fired_cancel_refs.clear();

        // Deliver timer events outside lock — dispatch to worker threads
        {
            // Ensure call_dispatcher exists for async dispatch
            if (!timer_events.empty()) {
                ensureCallDispatcher();
            }
        }
        for (auto& te : timer_events) {
            // the references of the callback to dispatch, taken before the controller's reference is handed over
            ReferenceHolder<ResolvedCallReferenceNode> code_ref(xsink);
            ReferenceHolder<QoreListNode> args(xsink);
            bool is_code = te.udata.getType() == NT_RUNTIME_CLOSURE || te.udata.getType() == NT_FUNCREF;
            if (is_code) {
                // udata is a code reference — dispatch it asynchronously, tagged with
                // the timer's owner (if any) so a teardown path can drain a
                // fired-but-not-yet-run callback via flushCallbacksByOwner()
                code_ref = te.udata.get<ResolvedCallReferenceNode>()->refRefSelf();
            } else if (cb_snapshot) {
                // Fall back to the registered timer callback for non-code udata
                ReferenceHolder<QoreHashNode> timer_hash(
                    new QoreHashNode(hashdeclTimerEventInfo, xsink), xsink);
                if (!*xsink) {
                    timer_hash->setKeyValue("id", te.id, xsink);
                    // any user data, also a value without a node (an integer, a float, a boolean); only a timer
                    // added without data has no udata key
                    if (!te.udata.isNothing()) {
                        timer_hash->setKeyValue("udata", te.udata.refSelf(), xsink);
                    }
                    args = new QoreListNode(autoTypeInfo);
                    args->push(timer_hash.release(), xsink);
                    cb_snapshot->ref();
                    code_ref = cb_snapshot;
                }
            }
            // the controller's reference is handed over before the callback is dispatched: the dispatched callback
            // holds its own reference, but it can finish first, and a closure can hold the last references to
            // arbitrary objects; a thread that sees the callback's work done and then flushes the callbacks
            // (flushCallbacks()) thus sees the reference released
            {
                AsyncIoDeferredRelease refs;
                refs.udata = te.udata;
                refs.setContext(te.sandbox_ctx);
                te.udata = QoreValue();
                releaseOffIoThread(refs, xsink);
            }
            if (!code_ref) {
                claimDispatchedTimer(te.id);
                continue;
            }
#ifdef DEBUG
            if (is_code) {
                // a test can hold the callback of a fired timer and run it later (see dbgHoldTimerCallbacks())
                if (dbgHoldTimerCallback(*code_ref, te.owner, te.sandbox_ctx, te.runtime_po, te.cb_app_id, te.id)) {
                    code_ref.release();
                    continue;
                }
            }
            // taken before the dispatch, so that a thread that sees the callback's work done sees that it was taken
            const bool dbg_pause = dbgTakeDeliveryPause(DBG_PAUSE_DELIVERY);
#endif
            // a code reference is tagged with the timer's owner (if any); see above
            // the timer's own code runs with the options of the code that added the timer, the timer callback with
            // those of the code that set it (qore#6208)
            // the timer's own code runs in the sandbox of the code that added the timer, and continues its work (its
            // generation); the timer callback is the host's code (sandboxed code cannot set it), which runs in the
            // host's context, as work of its own, also for the timer of sandboxed code (qore#7010): for a timer of
            // work that the module cleanup handed over, with only the cleanup's flags of the timer's context, which
            // make the callback part of the cleanup (see QoreModuleCleanupDelegateHelper), as it can enter the
            // Programs of the modules that the cleanup closed; the callback's arguments, which hold the timer's data,
            // are released in the timer's context, as their destructors are the code's that added the timer
            AsyncIoSandboxContext item_ctx;
            AsyncIoSandboxContext release_ctx;
            if (is_code) {
                item_ctx = std::move(te.sandbox_ctx);
            } else {
                if (async_io_module_cleanup_delegate(te.sandbox_ctx)) {
                    // one of the contexts that carry only the cleanup's flags, which exist for the life of the
                    // library: nothing is allocated, and the callback never gets the timer's context, whose work
                    // generation would make what it creates the timer's code's
                    item_ctx = te.sandbox_ctx->module_cleanup_canceled ? aio_cleanup_flags_canceled.get()
                        : aio_cleanup_flags_live.get();
                }
                release_ctx = std::move(te.sandbox_ctx);
            }
            call_dispatcher.load(std::memory_order_acquire)->dispatchAsync(code_ref.release(), args.release(),
                is_code ? te.owner : std::string(), std::move(item_ctx),
                is_code ? std::move(te.runtime_po) : cb_snapshot_po, is_code ? te.cb_app_id : 0,
                std::move(release_ctx), te.id, std::move(te.queue_slot));
#ifdef DEBUG
            if (dbg_pause) {
                dbgWaitAfterDelivery(DBG_PAUSE_DELIVERY);
            }
#endif
        }
        if (cb_snapshot) {
            {
                AutoLocker al(m);
                // not the last reference while the controller has it
                if (cb_snapshot == timer_callback) {
                    cb_snapshot->deref(xsink);
                    cb_snapshot = nullptr;
                }
            }
            // the callback was replaced meanwhile: the last reference releases the values that the closure captured
            if (cb_snapshot) {
                AsyncIoDeferredRelease refs;
                refs.udata = cb_snapshot;
                try {
                    releaseOffIoThread(refs, xsink);
                } catch (const std::bad_alloc&) {
                    // as in releaseObject()
                }
            }
        }

#if defined(__linux__) && defined(HAVE_IO_URING)
        // Process io_uring completions for async file reads
        // NOTE: always call processCompletions() when uring exists, not just when
        // getPendingCount() > 0 — cancel operations (cancelStream) reset the weak_ptr
        // in PendingRead but don't erase the entry or decrement pending_count until
        // processCompletions() sees the CQE.  Cancel SQEs and expired-session CQEs
        // still fire the eventfd.  If we skip draining the eventfd, epoll_wait returns
        // immediately on every iteration, causing a busy loop.
        if (QoreIoUring* uring = t.loop->getIoUring()) {
            deliver_uring_completions(*uring);
        }
#endif
    }

#ifdef DEBUG
    // a test sends a command that this thread finds in its last drain
    dbgTakeCancelPause(DBG_CANCEL_BEFORE_EXIT_DRAIN);
#endif

#ifdef DEBUG
    {
        // test hook: holds the stopping thread while it still accepts commands, which its last drain finds
        AutoLocker al(m);
        if (t.dbg_hold_before_close) {
            t.dbg_held_before_close = true;
            t.dbg_cond.broadcast();
            while (t.dbg_hold_before_close) {
                t.dbg_cond.wait(m);
            }
            t.dbg_held_before_close = false;
        }
    }
#endif

    // Stop accepting new commands before draining
    t.running.store(false, std::memory_order_release);

    // Cleanup on exit — cancel results are collected under lock and delivered outside
    std::vector<PollInfo> exit_cancel_pinfos;
    // the operations that a socket cancel waits for: see handBackDeferredCancel()
    std::unordered_map<uint64_t, std::string> exit_abort_cancel_hash;
    // commands that will not be processed and the references of the remaining timers: they are cleaned up and
    // released after the lock below, as the cleanup takes it (see cleanupAbandonedCommand())
    std::vector<Command> abandoned_cmds;
    std::vector<AsyncIoDeferredRelease> exit_timer_refs;
    // the options of the remaining timers, released after the lock with their references (qore#6208)
    std::vector<AsyncIoRuntimeOptions> exit_timer_pos;
    decltype(t.generation_holds) exit_generation_holds;
    decltype(t.open_socket_holds) exit_open_socket_holds;
    std::unordered_map<std::string, std::shared_ptr<void>> exit_holds;
    // sockets that waited for a barrier and the completions waiting for them: closed and signaled after the lock is
    // released, as closing a socket can run its destructor and other code that must not run under the controller lock
    std::vector<IoThreadContext::PendingSocketCancel::PendingClose> exit_closes;
    std::vector<AsyncOpCompletion*> exit_completions;
    // the sockets registered with the event loop: released after the lock, as the last reference to a socket object
    // runs its destructor
    decltype(t.registered_sockets) exit_registered_sockets;
    // the kept submissions in exit_cancel_pinfos that a Cancel command canceled, by index, with the command's module
    // cleanup delegation
    std::vector<std::pair<size_t, bool>> exit_canceled_submits;
    std::map<std::pair<uint64_t, int>, std::shared_ptr<void>> exit_extra_holds;
    bool restart_after_exit = false;
    // true if this run of the thread ends with work that it did not finish: submissions that it did not process, or
    // operations or timers that it cancels as it stops (see processingDone(), qore#8962)
    bool exit_abandoned = false;
    {
        AutoLocker al(m);
#ifdef DEBUG
        // test hook: holds the stopping thread before its last command drain, which finds the commands queued
        // meanwhile
        if (t.dbg_hold_before_drain) {
            t.dbg_held_before_drain = true;
            t.dbg_cond.broadcast();
            while (t.dbg_hold_before_drain) {
                t.dbg_cond.wait(m);
            }
            t.dbg_held_before_drain = false;
        }
#endif

        // Remove notifier from event loop
        t.loop->remove(t.notifier->fd(), xsink);

        // Clear all registrations.  Build this from the I/O-thread-owned reverse
        // index instead of calling getReferencedPrivateData() during shutdown.
        std::unordered_map<uint64_t, std::string> op_to_sock_hash;
        op_to_sock_hash.reserve(t.registered_sockets.size());
        for (const auto& [sock_hash, op_ids] : t.sock_hash_to_ops) {
            for (uint64_t op_id : op_ids) {
                op_to_sock_hash.emplace(op_id, sock_hash);
            }
        }
        for (auto& [op_id, sock_obj] : t.registered_sockets) {
            if (sock_obj) {
                auto kit = op_to_sock_hash.find(op_id);
                if (kit != op_to_sock_hash.end()) {
                    clearSocketRouteIfOwner(kit->second, sock_obj, t.thread_idx);
                }
            }
        }
        // the event loop outlives this run of the thread: its registrations are removed (the descriptors are still
        // held open), so a descriptor that stays open does not wake the next run with events nothing waits for
        for (auto& [sock_hash, fd] : t.registered_fds) {
            auto kit = t.reg_keys.find(sock_hash);
            if (kit != t.reg_keys.end()) {
                t.loop->removeRegistration(fd, kit->second, xsink);
            }
        }
        for (auto& [op_id, fds] : t.key_extra_fds) {
            for (int fd : fds) {
                t.loop->removeRegistration(fd, extraRegKey(op_id), xsink);
            }
        }
        if (*xsink) {
            xsink->clear();
        }
        exit_registered_sockets.swap(t.registered_sockets);
        t.registered_hashes.clear();
        t.registered_events.clear();
        t.registered_fds.clear();
        t.reg_keys.clear();
        t.key_hashes.clear();
        // no descriptor is registered any more: the holds are released after the lock below (the last reference to a
        // socket can go with its hold), which closes the descriptors that other threads closed meanwhile
        exit_generation_holds.swap(t.generation_holds);
        exit_open_socket_holds.swap(t.open_socket_holds);
        exit_holds.swap(t.fd_holds);
        exit_extra_holds.swap(t.extra_fd_holds);
        t.key_events.clear();
        t.key_extra_fds.clear();
        t.extra_fd_to_key_events.clear();
        t.sock_hash_to_ops.clear();
        t.socket_refcounts.clear();

        // Clean up any remaining timers owned by this I/O thread only (qore#9851):
        // timers are sharded across I/O threads by ID, so in multi-thread mode another
        // live I/O thread may have accepted a new timer after this thread set exiting=true.
        for (auto it = timer_info_map.begin(); it != timer_info_map.end(); ) {
            if (getThreadForTimer(it->first).thread_idx != t.thread_idx) {
                ++it;
                continue;
            }
            exit_abandoned = true;
            int64_t id = it->first;
            TimerInfo& tinfo = it->second;
            t.loop->cancelTimer(id);
            AsyncIoDeferredRelease refs;
            refs.udata = tinfo.udata;
            refs.setContext(tinfo.sandbox_ctx);
            tinfo.udata = QoreValue();
            exit_timer_refs.push_back(refs);
            if (tinfo.cancel_cb.hasNode()) {
                // the controller stops: the cancel callback is not run (see TimerInfo::cancel_cb)
                AsyncIoDeferredRelease cancel_refs;
                cancel_refs.udata = tinfo.cancel_cb;
                cancel_refs.setContext(tinfo.sandbox_ctx);
                tinfo.cancel_cb = QoreValue();
                exit_timer_refs.push_back(cancel_refs);
            }
            exit_timer_pos.push_back(std::move(tinfo.runtime_po));
            it = timer_info_map.erase(it);
        }

        // Deliver cancel results to all remaining cache entries so that
        // callers blocked on callback delivery are unblocked during shutdown.
        // Collect entries under lock, deliver outside lock to avoid deadlock.
        for (auto& [key, pinfo] : t.cache) {
            exit_cancel_pinfos.push_back(pinfo);
            pinfo = PollInfo();
        }
        t.cache.clear();
        t.cache_size.store(0, std::memory_order_relaxed);

        // Deferred aborts whose worker's ContinuePollResult never came back
        // must still be delivered on exit — otherwise their abort() never
        // fires and callers blocked on the poll op's Future hang forever.
        // We pay the concurrent-SSL-access risk here (worker may still be
        // running) but exit is already a best-effort teardown path, and the
        // TCP-shutdown in close_internal() still terminates any in-flight
        // SSL operations at the transport layer.
        for (auto& [key, pinfo] : t.pending_aborts) {
            exit_cancel_pinfos.push_back(pinfo);
            pinfo = PollInfo();
        }
        t.pending_aborts.clear();
        if (!exit_cancel_pinfos.empty()) {
            exit_abandoned = true;
        }
        exit_abort_cancel_hash.swap(t.pending_abort_cancel_hash);
        for (auto& [sock_hash, pending] : t.pending_socket_cancels) {
            // a socket that waited for the barrier is closed all the same: its waiter expects it closed
            for (auto& pc : pending.closes) {
                exit_closes.push_back(pc);
            }
            for (AsyncOpCompletion* completion : pending.completions) {
                exit_completions.push_back(completion);
            }
        }
        t.pending_socket_cancels.clear();

        // Drain the MPSC command queue and clean up pending commands.
        // Signal any pending CancelOwner/CancelByProgram done_cond waiters
        // so they don't hang when the I/O thread exits.
        // SubmitOp commands are re-queued so the next I/O thread processes
        // them — dropping them would lose operations submitted during the
        // race window between the autostop decision and exit cleanup.
        {
            std::vector<Command> pending_cmds;
            t.cmdq.drain(pending_cmds);
            // When the controller is actually shutting down (stop/stopClear),
            // no new I/O thread will restart — re-queuing SubmitOp would
            // strand its refs in cmdq forever.  Release resources instead.
            // We are already holding the main mutex m at this point, so
            // reading shutting_down without re-locking is safe.
            const bool final_shutdown = shutting_down;
            for (auto& pending_cmd : pending_cmds) {
                if (pending_cmd.cmd == IoCommand::CancelTimer) {
                    // Remove the canceled timer from the reused event loop even if exit cleanup
                    // no longer saw it in timer_info_map
                    t.loop->cancelTimer(pending_cmd.timer_id);
                    continue;
                }
                if (pending_cmd.cmd == IoCommand::SubmitOp) {
                    if (final_shutdown) {
                        abandoned_cmds.push_back(std::move(pending_cmd));
                        exit_abandoned = true;
                        continue;
                    }
                    // kept for the next I/O thread to process, where cancelByProgram() can see it (qore#7225): this
                    // thread processes no more commands, and a command queued to it would not be seen by a
                    // cancellation until the thread is started again
                    t.preserved_submits.push_back(std::move(pending_cmd));
                    restart_after_exit = true;
                    continue;
                }
                // a cancellation found by this drain applies to the submissions that it kept before it, which are
                // processed only when the thread is started again (qore#7225): those of a Program are given to the
                // caller of cancelByProgram() to cancel while the Program is valid, and an owner's are refused when
                // admitted (the owner is recorded as canceled, as the command's handler does)
                if (pending_cmd.cmd == IoCommand::CancelByProgram && pending_cmd.pgm && pending_cmd.completion) {
                    std::vector<PollInfo> taken;
                    takeProgramSubmitsLocked(t, pending_cmd.pgm, taken);
                    if (!taken.empty()) {
                        AutoLocker al2(pending_cmd.completion->pinfos_lock);
                        for (auto& pinfo : taken) {
                            pending_cmd.completion->cancel_pinfos.push_back(std::move(pinfo));
                        }
                    }
                } else if (pending_cmd.cmd == IoCommand::CancelOwner) {
                    // a cancel restricted to the operations of an application (qore#7010) records the owner only if it
                    // applies to a kept submission, as its handler records it only if it canceled an operation
                    bool record = !pending_cmd.restrict_app.restricted;
                    if (!record) {
                        for (const auto& pc : t.preserved_submits) {
                            if ((pc.owner == pending_cmd.owner || pc.inherited_owner == pending_cmd.owner)
                                    && pc.submit_app_id == pending_cmd.restrict_app.app_id) {
                                record = true;
                                break;
                            }
                        }
                    }
                    if (record) {
                        // the record of a restricted cancel is its application's: it refuses only the kept
                        // submissions of that application, as the command's handler records it
                        auto& ci = t.cancelled_owners[QoreCallDispatcher::ownerMarkKey(pending_cmd.owner,
                            pending_cmd.restrict_app)];
                        ci.ttl = 2;
                        if (pending_cmd.seq_at_push > ci.seq) {
                            ci.seq = pending_cmd.seq_at_push;
                        }
                    }
                }
                // the caller of a CancelByProgram command that this thread will not process waits for the Program's
                // operations that this thread cancels below, if it has any; attached outside of the lock (qore#6703)
                if (pending_cmd.cmd == IoCommand::CancelByProgram && pending_cmd.wait_deferred
                        && pending_cmd.completion
                        && std::any_of(exit_cancel_pinfos.begin(), exit_cancel_pinfos.end(),
                            [&pending_cmd](const PollInfo& pinfo) {
                                return pinfo.spop_obj && pinfo.spop_obj->getProgram() == pending_cmd.pgm;
                            })) {
                    abandoned_cmds.push_back(std::move(pending_cmd));
                    continue;
                }
                if (pending_cmd.cmd == IoCommand::Cancel) {
                    // the submissions that this drain kept before the cancel are canceled below, as those of another
                    // thread that reads no commands are by the caller (cancelByKeyOnAllThreads()): admitted when the
                    // thread starts again, an operation would run after its cancellation, for the caller of an
                    // interrupted exec() after the call has returned and its socket has been destroyed (qore#9678)
                    const size_t first_kept = exit_cancel_pinfos.size();
                    size_t kept = takeKeptSubmitsLocked(t, [&pending_cmd](const Command& c) {
                        return c.key == pending_cmd.key
                            && (!pending_cmd.cancel_spop_obj || c.submit_spop_obj == pending_cmd.cancel_spop_obj)
                            && (!pending_cmd.cancel_key_token || c.submit_key_token == pending_cmd.cancel_key_token)
                            && submitInProgram(c, pending_cmd.restrict_app);
                    }, exit_cancel_pinfos);
                    // canceled on request, they are not work that this run abandons: the waitForProcessing() calls that
                    // wait for other submissions, which are kept, are decided by the next run
                    for (size_t i = 0; i < kept; ++i) {
                        exit_canceled_submits.emplace_back(first_kept + i, pending_cmd.module_cleanup_delegate);
                    }
                    if (kept) {
                        if (pending_cmd.cancel_count) {
                            pending_cmd.cancel_count->count.fetch_add((int)kept, std::memory_order_relaxed);
                        }
                        if (pending_cmd.completion) {
                            pending_cmd.completion->cancel_count.fetch_add((int)kept, std::memory_order_relaxed);
                        }
                    }
                    // Signal cancel waiter — the operation was already completed
                    // naturally (removed from cache) before this Cancel arrived.
                    // Without this, waitCancel() hangs forever on ARM where weak
                    // memory ordering can delay visibility of the cmdq push,
                    // allowing the auto-stop check to see an empty queue.
                    signalCancelLocked(pending_cmd.key);
                    // Release the cmd's ref on the count holder (abandoned
                    // path — no fetch_add, count stays 0).
                    if (pending_cmd.cancel_count) {
                        pending_cmd.cancel_count->deref();
                        pending_cmd.cancel_count = nullptr;
                    }
                    // the caller of an interrupted exec() returns after the operation has been canceled below, as when
                    // the command is processed (qore#9678)
                    if (pending_cmd.completion && pending_cmd.cancel_spop_obj) {
                        exit_completions.push_back(pending_cmd.completion);
                        pending_cmd.completion = nullptr;
                    }
                    // a cancelByKey() fan-out over several I/O threads waits on a shared completion
                    if (pending_cmd.completion) {
                        pending_cmd.completion->completeOne();
                        pending_cmd.completion->deref();
                        pending_cmd.completion = nullptr;
                    }
                } else if (pending_cmd.cmd == IoCommand::CancelSocket
                        || pending_cmd.cmd == IoCommand::CancelAndCloseSocket
                        || pending_cmd.cmd == IoCommand::CloseSocket
                        || pending_cmd.cmd == IoCommand::CancelDeletedOp
                        || pending_cmd.cmd == IoCommand::CancelDeletedObj) {
                    abandoned_cmds.push_back(std::move(pending_cmd));
                } else if ((pending_cmd.cmd == IoCommand::CancelByProgram
                            || pending_cmd.cmd == IoCommand::CancelOwner
                            || pending_cmd.cmd == IoCommand::GetInfo)
                        && pending_cmd.completion) {
                    // Multi-thread command: decrement pending_threads;
                    // only the last thread broadcasts (or skips if the
                    // completion is uniquely held — caller already gone).
                    // We hold m at this point (AutoLocker al(m) above).
                    pending_cmd.completion->completeOne();
                    pending_cmd.completion->deref();
                    pending_cmd.completion = nullptr;
                } else if (pending_cmd.completion) {
                    pending_cmd.completion->completeOne();
                    pending_cmd.completion->deref();
                    pending_cmd.completion = nullptr;
                }
                // the poll info and the exceptions of a ContinuePollResult command can hold the last references to
                // objects with destructors: they are released outside the lock, with the abandoned commands below,
                // the exception kept for onComplete() also off this thread (see cleanupAbandonedCommand(); qore#9181)
                if (pending_cmd.cmd == IoCommand::ContinuePollResult
                        && (pending_cmd.continue_poll_result || pending_cmd.continue_poll_ex
                            || pending_cmd.continue_poll_op_ex)) {
                    abandoned_cmds.push_back(std::move(pending_cmd));
                }
            }

            // the submissions preserved for this thread are released when the controller is shutting down, as no
            // thread is started again
            if (final_shutdown) {
                for (auto& pcmd : t.preserved_submits) {
                    abandoned_cmds.push_back(std::move(pcmd));
                    exit_abandoned = true;
                }
                t.preserved_submits.clear();
            }

            // Signal any remaining cancel waiters whose Cancel commands
            // were pushed but not visible to drain() due to the Vyukov
            // MPSC push visibility window (tail.exchange done, next.store
            // pending).  Without this, waitCancel() blocks forever.
            // Signal any cancel waiters that weren't cleared by Cancel
            // commands in the drained batch (handles the Vyukov MPSC
            // push-visibility window where the Cancel command wasn't
            // visible to drain but the cond_map entry was already created).
            // Copy the key — signalCancelLocked erases the map entry, which
            // would dangle the begin()->first reference.
            while (!cancel_cond_map.empty()) {
                const std::string key = cancel_cond_map.begin()->first;
                signalCancelLocked(key);
            }
        }
        // the queue has been drained for the last time and the cache emptied: a command pushed from now on would
        // never be processed by this thread, so the fan-outs (cancelByOwner() & co.) skip it
        t.commands_closed = true;
#ifdef DEBUG
        // test hook: holds the stopping thread after its last command drain, before it has stopped
        if (t.dbg_hold_after_drain) {
            t.dbg_held = true;
            t.dbg_cond.broadcast();
            while (t.dbg_hold_after_drain) {
                t.dbg_cond.wait(m);
            }
            t.dbg_held = false;
        }
        // test hook: holds the stopping thread before it cancels the operations that it held (qore#9678)
        if (t.dbg_hold_exit_cancel) {
            t.dbg_held_exit_cancel = true;
            t.dbg_cond.broadcast();
            while (t.dbg_hold_exit_cancel) {
                t.dbg_cond.wait(m);
            }
            t.dbg_held_exit_cancel = false;
        }
#endif
    }

    // Deliver cancel results to remaining cache entries outside the lock
    // so exec() callers blocked on q->shift() are unblocked
    // the callers of the CancelByProgram commands that this thread will not process wait for the Program's operations
    auto attach_program_cancel = [&](Command& cmd, bool from_quit_batch) {
        if (cmd.cmd != IoCommand::CancelByProgram || !cmd.completion || !cmd.wait_deferred) {
            return;
        }
        IoCommandModuleCleanupDelegateHelper cmd_delegate(cmd.module_cleanup_delegate);
        for (auto& pinfo : exit_cancel_pinfos) {
            if (pinfo.spop_obj && pinfo.spop_obj->getProgram() == cmd.pgm) {
                applyModuleCleanupCancel(pinfo);
                attachDeferredCancel(pinfo, cmd.completion);
#ifdef DEBUG
                if (from_quit_batch) {
                    dbg_quit_batch_attaches.fetch_add(1, std::memory_order_acq_rel);
                }
#endif
            }
        }
    };
    for (const auto& i : exit_canceled_submits) {
        // as when the command is processed
        IoCommandModuleCleanupDelegateHelper cmd_delegate(i.second);
        applyModuleCleanupCancel(exit_cancel_pinfos[i.first]);
    }
    for (auto& cmd : abandoned_cmds) {
        attach_program_cancel(cmd, false);
    }
    for (size_t i = t.quit_batch_start; i < t.quit_batch.size(); ++i) {
        attach_program_cancel(t.quit_batch[i], true);
    }
    // before the operations give up their references, so that these are normally not the last ones
    if (!exit_registered_sockets.empty()) {
        // the contexts of the operations by ID
        std::unordered_map<uint64_t, AsyncIoSandboxContext> contexts;
        for (const auto& pinfo : exit_cancel_pinfos) {
            if (pinfo.sandbox_ctx) {
                contexts.emplace(pinfo.op_id, pinfo.sandbox_ctx);
            }
        }
        for (auto& [op_id, sock_obj] : exit_registered_sockets) {
            auto it = contexts.find(op_id);
            releaseObject(sock_obj, it != contexts.end() ? it->second : AsyncIoSandboxContext(), xsink);
        }
    }
    for (auto& pinfo : exit_cancel_pinfos) {
        // a caller of cancelByProgram() that waits for the operation cancels it itself (qore#6703)
        if (handBackDeferredCancel(pinfo, exit_abort_cancel_hash.find(pinfo.op_id) != exit_abort_cancel_hash.end(),
                xsink)) {
            continue;
        }
        doCancelIntern(pinfo, xsink);
        pinfo.cleanup(xsink);
    }
#ifdef DEBUG
    {
        // test hook: the references that the operations and their registrations had are released or handed over now
        AutoLocker al(m);
        if (t.dbg_hold_after_cancel) {
            t.dbg_held_after_cancel = true;
            t.dbg_cond.broadcast();
            while (t.dbg_hold_after_cancel) {
                t.dbg_cond.wait(m);
            }
            t.dbg_held_after_cancel = false;
        }
    }
#endif
    for (auto& cmd : abandoned_cmds) {
        cleanupAbandonedCommand(cmd, xsink);
    }
    for (size_t i = t.quit_batch_start; i < t.quit_batch.size(); ++i) {
        if (t.quit_batch[i].cmd == IoCommand::CancelTimer) {
            t.loop->cancelTimer(t.quit_batch[i].timer_id);
        }
        cleanupAbandonedCommand(t.quit_batch[i], xsink);
    }
    t.quit_batch.clear();
    t.quit_batch_start = 0;
    for (auto& refs : exit_timer_refs) {
        releaseOffIoThread(refs, xsink);
    }
    // the closes come first: the completions are what a waiter for the closed sockets wakes on
    for (auto& pc : exit_closes) {
        pc.sock->closeIo(xsink);
        releasePollable(pc.sock, xsink);
    }
    // completeOne() needs m: its waiter reads the completion state under m, so a signal without m can be missed
    if (!exit_completions.empty()) {
        AutoLocker al(m);
        for (AsyncOpCompletion* completion : exit_completions) {
            completion->completeOne();
            completion->deref();
        }
    }
    exit_generation_holds.clear();
    exit_open_socket_holds.clear();
    exit_holds.clear();
    exit_extra_holds.clear();

    // nothing more of a Program is dispatched by this thread: cancelByProgram() stops waiting for it here, before the
    // logger code below, which can need a lock that its caller holds (qore#6703)
    {
        AutoLocker al(m);
        t.exit_cancel_done = true;
        exit_drain_cond.broadcast();
    }

    // NOTE: call_dispatcher is NOT stopped here — it's stopped in stop() (explicit
    // shutdown) and deref() (destruction). Workers use QTF_EXTERNAL_LIFECYCLE so they
    // don't block process exit. Stopping the dispatcher on every autostop cycle would
    // add unnecessary latency when the I/O thread restarts on the next submit().

    // Log the exit message before signaling waitStop(), so the per-controller
    // logger receives this message instead of the global logger
    log(QORE_LOG_LEVEL_DEBUG, "I/O thread exited");

    {
        AutoLocker al(m);
        t.tid = 0;
        // only this thread's state: the other I/O threads can be running or stopping themselves
        t.exiting = false;
        if (!anyThreadRunning()) {
            ready_flag = false;
        }
        t.autostop_idle_since = 0;

        bool restart_preserved_commands = false;
        // also for a submission routed to this thread after its last command drain (qore#7225)
        if ((restart_after_exit || !t.preserved_submits.empty()) && !shutting_down) {
            // SubmitOp commands can arrive after the autostop idle check but
            // before running=false is visible to the submitting worker. They
            // were re-queued above; restart now so waitForProcessing() does not
            // time out with commands stranded in cmdq.
            startIntern(xsink);
            restart_preserved_commands = !*xsink && anyThreadRunning();
        }

        // the counters stay while submissions are kept for the thread, whose sequence numbers the tombstones of later
        // cancellations are compared with (qore#7225)
        const bool counters_kept = restart_preserved_commands || !t.preserved_submits.empty();
        // the run ends: the waitForProcessing() calls that wait for its work are decided by whether it abandoned work
        // (qore#8962); a run whose kept submissions the next run processes with the same counters does not end for
        // them, unless it abandoned other work
        exit_abandoned |= t.quit_abandoned;
        t.quit_abandoned = false;
        if (exit_abandoned || !counters_kept) {
            resolveProcessingTargets(t, exit_abandoned);
        }
        if (!counters_kept) {
            // the counters of this thread only; another thread's counters are compared with the sequence numbers
            // of the commands pushed to it and by waitForProcessing()
            t.submit_seq.store(0, std::memory_order_relaxed);
            t.processed_seq.store(0, std::memory_order_relaxed);
            t.app_submit_seq.clear();
            if (!anyThreadRunning()) {
                submit_seq = 0;
            }
        }
        processed_cond.broadcast();
        if (io_waiting) {
            io_cond.broadcast();
        }
    }
}

int64 AsyncIoControllerPriv::getPollTimeoutDeadline(int64 poll_timeout_ms) {
    // a hint of 0 or less means that the operation's timer is due now: the operation is continued in the next
    // iteration, which nothing else would do if no I/O event arrives for it
    int64 now_us = get_epoch_us();
    return poll_timeout_ms > 0 ? now_us + poll_timeout_ms * 1000 : now_us;
}

int64 AsyncIoControllerPriv::armTimeoutHeap(IoThreadContext& t, PollInfo& pinfo) {
    int64 next = 0;
    if (pinfo.timeout_us >= 0 && pinfo.timeout_date_us > 0) {
        next = pinfo.timeout_date_us;
    }
    if (pinfo.poll_timeout_deadline_us > 0 && (!next || pinfo.poll_timeout_deadline_us < next)) {
        next = pinfo.poll_timeout_deadline_us;
    }
    if (next && (!pinfo.heap_deadline_us || next < pinfo.heap_deadline_us)) {
        t.timeout_heap.push({next, pinfo.op_id});
        pinfo.heap_deadline_us = next;
    }
    return next;
}

bool AsyncIoControllerPriv::checkAutostop(IoThreadContext& t, bool has_pending_deliveries,
        int64& poll_deadline_us) {
    // Fast path without m: check I/O-thread-only state and lock-free signals first.
    // With multiple I/O threads, only autostop when ALL threads' caches are empty.
    // An operation whose cancellation waits for its step keeps the thread (qore#6703).
    if (!t.cache.empty() || has_pending_deliveries || !t.pending_aborts.empty()
            || !t.cmdq.empty() || getCacheSize() != 0) {
#ifdef DEBUG
        // a test checks that the thread stays for a cancellation that waits for a step's result
        if (t.cache.empty() && t.cmdq.empty() && !has_pending_deliveries
                && !t.pending_aborts.empty() && getCacheSize() == 0) {
            dbgNoteCancelPoint(DBG_CANCEL_AUTOSTOP_KEPT);
        }
#endif
        t.autostop_idle_since = 0;
        return false;
    }

#ifdef DEBUG
    // Test hook (qore#9851): when armed, pause right before the atomic autostop decision lock
    // if this thread would otherwise exit now, so a test can deterministically add a timer,
    // submit an operation, push a command, or call setAutostop(false) in that exact window.
    if (dbgCancelPauseArmed(DBG_CANCEL_BEFORE_AUTOSTOP_DECISION)) {
        bool would_exit = false;
        {
            AutoLocker al(m);
            if (autostop_flag && timer_info_map.empty() && t.cmdq.empty()
                    && t.preserved_submits.empty() && getCacheSize() == 0
                    && (!t.dbg_hold_commands || shutting_down)) {
                if (shutting_down) {
                    would_exit = true;
                } else if (t.autostop_idle_since && get_epoch_us() - t.autostop_idle_since >= autostopGraceUs()) {
                    would_exit = true;
                }
            }
        }
        if (would_exit) {
            dbgTakeCancelPause(DBG_CANCEL_BEFORE_AUTOSTOP_DECISION);
        }
    }
#endif

    // Single atomic lock section (qore#9851): re-check ALL shared state under m
    // (every producer that adds a timer, pushes to cmdq, adds to preserved_submits,
    // or toggles autostop_flag holds m) before committing exiting=true / running=false.
    AutoLocker al(m);
    if (!autostop_flag || !timer_info_map.empty() || !t.cmdq.empty()
            || !t.preserved_submits.empty() || getCacheSize() != 0
#ifdef DEBUG
            || (t.dbg_hold_commands && !shutting_down)
#endif
            ) {
        t.autostop_idle_since = 0;
        return false;
    }

    if (shutting_down) {
        t.exiting = true;
        // Set running=false atomically with exiting so that concurrent submit(),
        // addTimer(), wakeSocket(), etc. see the exit and take the lock/restart path
        // instead of pushing to a dying thread.
        t.running.store(false, std::memory_order_release);
        if (io_waiting) {
            io_cond.broadcast();
        }
        return true;
    }

    int64 now_us = get_epoch_us();
    int64 grace_us = autostopGraceUs();
    if (!t.autostop_idle_since) {
        t.autostop_idle_since = now_us;
    } else if (now_us - t.autostop_idle_since >= grace_us) {
        t.exiting = true;
        t.running.store(false, std::memory_order_release);
        if (io_waiting) {
            io_cond.broadcast();
        }
        return true;
    }

    int64 grace_deadline_us = t.autostop_idle_since + grace_us;
    if (poll_deadline_us == 0 || grace_deadline_us < poll_deadline_us) {
        poll_deadline_us = grace_deadline_us;
    }
    return false;
}

bool AsyncIoControllerPriv::processCommands(IoThreadContext& t, ExceptionSink* xsink) {
    // Batch drain all pending commands from the MPSC queue.
    // The outer loop handles commands that arrive during acknowledge.
    while (true) {
#ifdef DEBUG
        dbgHoldBeforeCommands(t);
        // a test sends several commands that this thread then drains as one batch
        dbgTakeCancelPause(DBG_CANCEL_BEFORE_COMMAND_DRAIN);
#endif
        std::vector<Command> batch;
        {
            AutoLocker al(m);
#ifdef DEBUG
            // checked with the lock with which the commands are taken: a command that is queued after the hold was set
            // is never taken while it is set
            if (t.dbg_hold_commands) {
                continue;
            }
#endif
            t.waiting_in_poll = false;
            t.cmdq.drain(batch);
        }
        ASYNC_IO_TRACE("processCommands: drained batch size=%d\n", (int)batch.size());
        for (size_t batch_idx = 0; batch_idx < batch.size(); ++batch_idx) {
            auto& cmd = batch[batch_idx];
            // one command must not leave an exception pending for the commands processed after it in this batch,
            // whose handling checks the sink for its own failures (ex: the registration of a step result's poll
            // info, qore#7713), as for the results of Phase 3
            logAndClearStrayException("a command", xsink);
            // the operations that a command of the module cleanup cancels are canceled for the cleanup (see
            // doCancelIntern())
            IoCommandModuleCleanupDelegateHelper cmd_delegate(cmd.module_cleanup_delegate);
            switch (cmd.cmd) {
                case IoCommand::Quit: {
                    // Collect PollInfo copies under lock
                    std::vector<PollInfo> quit_pinfos;
                    std::vector<std::string> keys;
                    for (auto& [key, pinfo] : t.cache) {
                        keys.push_back(key);
                    }
                    // cache access is I/O-thread-only; without the controller's lock, as the last reference to a socket
                    // can go with the hold of its descriptor
                    for (auto& key : keys) {
                        auto it = t.cache.find(key);
                        assert(it != t.cache.end());
                        ASYNC_IO_TRACE("cache.erase IO_CMD_QUIT key='%s' owner='%s'\n",
                            key.c_str(), it->second.owner.c_str());
                        quit_pinfos.push_back(retireOp(t, it, xsink));
                    }
                    {
                        AutoLocker al(m);
                        for (auto& key : keys) {
                            signalCancelLocked(key);
                        }

                        t.exiting = true;
                        if (io_waiting) {
                            io_cond.broadcast();
                        }
                    }

                    // the callers of the CancelByProgram commands that followed Quit in this batch wait for the
                    // Program's operations (qore#6703)
                    for (size_t j = batch_idx + 1; j < batch.size(); ++j) {
                        if (batch[j].cmd == IoCommand::CancelByProgram && batch[j].wait_deferred
                                && batch[j].completion) {
                            IoCommandModuleCleanupDelegateHelper later_delegate(batch[j].module_cleanup_delegate);
                            for (auto& pinfo : quit_pinfos) {
                                if (pinfo.spop_obj && pinfo.spop_obj->getProgram() == batch[j].pgm) {
                                    applyModuleCleanupCancel(pinfo);
                                    attachDeferredCancel(pinfo, batch[j].completion);
                                }
                            }
                        }
                    }

                    // the run of the thread ends with the operations that it admitted canceled, and with the submissions
                    // that followed the command released: the waits for them return False (qore#8962)
                    if (!quit_pinfos.empty()) {
                        t.quit_abandoned = true;
                    } else {
                        for (size_t j = batch_idx + 1; j < batch.size(); ++j) {
                            if (batch[j].cmd == IoCommand::SubmitOp) {
                                t.quit_abandoned = true;
                                break;
                            }
                        }
                    }

                    // Deliver cancel results outside lock (prevents callback deadlock)
                    for (auto& pinfo : quit_pinfos) {
                        // a socket cancel among the commands that followed can close the socket: a native abort()
                        // and the release of the operation's claim on the socket come first; the operation keeps the
                        // delegation of this command for the caller that it is handed back to
                        if (!pinfo.deferred_cancels.empty()) {
                            applyModuleCleanupCancel(pinfo);
                        }
                        if (handBackDeferredCancel(pinfo, true, xsink)) {
                            continue;
                        }
                        doCancelIntern(pinfo, xsink);
                        pinfo.cleanup(xsink);
                    }
                    // the commands that followed Quit in this batch are handled by the exit cleanup, where the callers
                    // of CancelByProgram commands among them wait for the operations whose step is in flight
                    // (qore#6703); swapped, as this must not fail (their references are released there, see
                    // cleanupAbandonedCommand())
                    t.quit_batch_start = batch_idx + 1;
                    t.quit_batch.swap(batch);
                    return true;
                }

                case IoCommand::Cancel: {
                    PollInfo pinfo_copy;
                    bool found = false;

                    // Cache access is I/O-thread-only (no lock)
                    auto it = t.cache.find(cmd.key);
                    if (it != t.cache.end() && (!cmd.cancel_spop_obj || it->second.spop_obj == cmd.cancel_spop_obj)
                            && (!cmd.cancel_key_token || it->second.key_token == cmd.cancel_key_token)
                            && opInProgram(it->second, cmd.restrict_app)) {
                        found = true;
                        ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL key='%s' owner='%s'\n",
                            cmd.key.c_str(), it->second.owner.c_str());
                        pinfo_copy = retireOp(t, it, xsink);
                    }

                    // Publish cancel count BEFORE signalling, so the waiter
                    // reading count after waitCancel() returns sees a
                    // value consistent with the signal.  (Before the
                    // CancelCountRef refactor this also avoided a UAF
                    // where the waiter's stack had been freed before
                    // fetch_add ran — now the counter is heap-backed
                    // and refcounted, so the order only matters for
                    // consumer visibility, not lifetime.)
                    if (found && cmd.cancel_count) {
                        cmd.cancel_count->count.fetch_add(1,
                            std::memory_order_relaxed);
                    }

                    // a cancelByKey() fan-out over several I/O threads counts matches in its shared completion
                    if (found && cmd.completion) {
                        cmd.completion->cancel_count.fetch_add(1, std::memory_order_relaxed);
                    }

                    // The caller of a synchronous operation that gives it up (see exec()) returns when this command
                    // completes, and can then destroy the socket or use it again: the command completes after the
                    // abort of the operation and the release of its references, which that caller's thread takes over
                    // as its wait has not ended yet (qore#9678).  No other lock or Qore code is waited for: the native
                    // abort runs here, as the steps of the operation did while the same caller waited.  An abort() that
                    // runs on a callback worker (one implemented in Qore, that of an operation whose steps run on
                    // workers, or one that follows a step that is running) is not waited for (see below); the
                    // operations of the C++ QoreSocket and the Socket methods have none.
                    const bool complete_after_abort = cmd.completion && cmd.cancel_spop_obj;
                    struct CompleteAfterAbort {
                        QoreThreadLock& m;
                        AsyncOpCompletion* completion;

                        ~CompleteAfterAbort() {
                            if (completion) {
                                {
                                    AutoLocker al(m);
                                    completion->completeOne();
                                }
                                completion->deref();
                            }
                        }
                    } complete_guard{m, complete_after_abort ? cmd.completion : nullptr};

                    // Signal any waiter on this key — brief lock; a restricted cancel that canceled nothing does not
                    // wake the waiters of other cancels of the key (qore#7010)
                    {
                        AutoLocker al(m);
                        if (found || !cmd.restrict_app.restricted) {
                            signalCancelLocked(cmd.key);
                        }
                        // completeOne() must be called under m; the waiter wakes when the last thread has
                        // processed its Cancel
                        if (cmd.completion && !complete_after_abort) {
                            cmd.completion->completeOne();
                        }
                    }
                    if (cmd.completion && !complete_after_abort) {
                        cmd.completion->deref();
                        cmd.completion = nullptr;
                    }
                    if (complete_after_abort) {
                        // the guard has the reference
                        cmd.completion = nullptr;
                    }
                    // Release the cmd's ref on the count holder.  Done
                    // AFTER fetch_add + signalCancelLocked so the
                    // waiter's read is observably ordered before the
                    // holder can be destroyed.  The caller's deref in
                    // cancelByKey() races with this one; refcounting
                    // coordinates the final delete.
                    if (cmd.cancel_count) {
                        cmd.cancel_count->deref();
                        cmd.cancel_count = nullptr;
                    }

                    if (found) {
                        if (pinfo_copy.continue_poll_in_flight) {
                            // Worker is currently executing continuePoll() on
                            // this op — defer the abort until its
                            // ContinuePollResult arrives.  The cache entry is
                            // already erased above, so no new Phase-2 dispatch
                            // will target this op; we just need to keep the
                            // PollInfo alive so we can call doCancelIntern()
                            // once the worker finishes.
                            uint64_t op_id = pinfo_copy.op_id;
                            // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                            // (see applyModuleCleanupCancel())
                            applyModuleCleanupCancel(pinfo_copy);
                            t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                        } else {
                            doCancelIntern(pinfo_copy, xsink);
                            pinfo_copy.cleanup(xsink);
                        }
                    }
                    break;
                }

                case IoCommand::CancelDeletedOp: {
                    // the operation is found by its address, which the command's reference keeps from being reused;
                    // an operation that has completed, or that runs on another I/O thread, is not found
                    SocketPollOperationBase* spop_base = cmd.cancel_spop_base;
                    cmd.cancel_spop_base = nullptr;
                    PollInfo pinfo_copy;
                    bool found = false;
                    for (auto it = t.cache.begin(), e = t.cache.end(); it != e; ++it) {
                        if (it->second.spop_base == spop_base) {
                            found = true;
                            ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL_DELETED_OP key='%s' owner='%s'\n",
                                it->first.c_str(), it->second.owner.c_str());
                            std::string key = it->first;
                            pinfo_copy = retireOp(t, it, xsink);
                            // a waiter on the key is signaled, as for a Cancel
                            AutoLocker al(m);
                            signalCancelLocked(key);
                            break;
                        }
                    }
                    // the command's reference can be the last one, whose release runs the operation's cleanup: it is
                    // released off the I/O thread in the Program of the operation's object (see
                    // AsyncIoDeferredRelease::getProgram()), and under the sandbox of its submission, if found
                    AsyncIoDeferredRelease refs;
                    refs.spop_base = spop_base;
                    if (found) {
                        refs.setContext(pinfo_copy.sandbox_ctx);
                        if (pinfo_copy.continue_poll_in_flight) {
                            // a step runs on a worker: the cancellation waits for its result, as for a Cancel
                            uint64_t op_id = pinfo_copy.op_id;
                            t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                        } else {
                            doCancelIntern(pinfo_copy, xsink);
                            pinfo_copy.cleanup(xsink);
                        }
                    }
                    releaseOffIoThread(refs, xsink);
                    break;
                }

                case IoCommand::CancelDeletedObj: {
                    // the operation without a C++ poll operation whose Qore object was deleted (qore#6531): found by
                    // its object, which the command's reference keeps from being reused; an operation that has
                    // completed, or that runs on another I/O thread, is not found
                    QoreObject* obj = cmd.deleted_spop_obj;
                    cmd.deleted_spop_obj = nullptr;
                    PollInfo pinfo_copy;
                    bool found = false;
                    for (auto it = t.cache.begin(), e = t.cache.end(); it != e; ++it) {
                        if (!it->second.spop_base && it->second.spop_obj == obj) {
                            found = true;
                            ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL_DELETED_OBJ key='%s' owner='%s'\n",
                                it->first.c_str(), it->second.owner.c_str());
                            std::string key = it->first;
                            pinfo_copy = retireOp(t, it, xsink);
                            AutoLocker al(m);
                            signalCancelLocked(key);
                            break;
                        }
                    }
                    AsyncIoDeferredRelease refs;
                    refs.spop_obj = obj;
                    if (found) {
                        refs.setContext(pinfo_copy.sandbox_ctx);
                        if (pinfo_copy.continue_poll_in_flight) {
                            // a step runs on a worker: the cancellation waits for its result, as for a Cancel
                            uint64_t op_id = pinfo_copy.op_id;
                            t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                        } else {
                            doCancelIntern(pinfo_copy, xsink);
                            pinfo_copy.cleanup(xsink);
                        }
                    }
                    releaseOffIoThread(refs, xsink);
                    break;
                }

                case IoCommand::CancelSocket: {
                    AsyncOpCompletion* completion = cmd.completion;
                    cmd.completion = nullptr;
                    cancelSocketInContext(t, cmd.sock_hash, completion, xsink);

                    if (completion) {
                        AutoLocker al(m);
                        completion->completeOne();
                        completion->deref();
                    }
                    break;
                }

                case IoCommand::CancelAndCloseSocket: {
                    AsyncOpCompletion* completion = cmd.completion;
                    cmd.completion = nullptr;
                    AbstractPollableIoObjectBase* close_sock = cmd.close_sock;
                    cmd.close_sock = nullptr;
                    cancelSocketInContext(t, cmd.sock_hash, completion, xsink);

                    if (completion) {
                        // no worker continuePoll() of the socket is running, so nothing waits: close it now
                        if (close_sock) {
                            close_sock->closeIo(xsink);
                            wakeSocketAfterClose(cmd.sock_hash, close_sock);
                            releasePollable(close_sock, xsink);
                        }
                        AutoLocker al(m);
                        completion->completeOne();
                        completion->deref();
                    } else if (close_sock) {
                        // the cancel waits for worker continuePoll() calls to return: the completion is parked
                        // with the barrier, and so is the close, which completePendingSocketCancel() runs
                        t.pending_socket_cancels[cmd.sock_hash].closes.push_back({cmd.sock_hash, close_sock});
                    }
                    break;
                }

                case IoCommand::CloseSocket: {
                    if (cmd.close_sock) {
                        cmd.close_sock->closeIo(xsink);
                        wakeSocketAfterClose(cmd.sock_hash, cmd.close_sock);
                        releasePollable(cmd.close_sock, xsink, &cmd.close_ctx);
                        cmd.close_sock = nullptr;
                    }
                    if (cmd.completion) {
                        AutoLocker al(m);
                        cmd.completion->completeOne();
                        cmd.completion->deref();
                        cmd.completion = nullptr;
                    }
                    break;
                }

                case IoCommand::CancelOwner: {
                    // Find all operations for this owner (cache is I/O-thread-only)
                    std::vector<std::string> keys;
                    for (auto& [key, pinfo] : t.cache) {
                        // match primary owner OR inherited cancel scope so
                        // cancelByOwner() also cancels async work spawned by
                        // this owner's continuePoll() (e.g. a blocked nested
                        // waitForNotifier()) — see PollInfo::inherited_owner
                        if ((pinfo.owner == cmd.owner || pinfo.inherited_owner == cmd.owner)
                                && opInProgram(pinfo, cmd.restrict_app)) {
                            keys.push_back(key);
                        }
                    }

                    // Cancel each one and record cancelled keys so SubmitOp can
                    // reject stale re-submissions from callbacks that raced with
                    // this cancel.  Entries auto-expire after 2 idle cycles.
                    int local_count = 0;
                    for (auto& key : keys) {
                        PollInfo pinfo_copy;
                        bool found = false;

                        // cache access is I/O-thread-only; without the controller's lock, as the last reference to
                        // a socket can go with the hold of its descriptor
                        auto it = t.cache.find(key);
                        if (it != t.cache.end()
                                && (it->second.owner == cmd.owner
                                    || it->second.inherited_owner == cmd.owner)
                                && opInProgram(it->second, cmd.restrict_app)) {
                            found = true;
                            ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL_OWNER key='%s' owner='%s'\n",
                                key.c_str(), cmd.owner.c_str());
                            pinfo_copy = retireOp(t, it, xsink);
                            ++local_count;

                            AutoLocker al(m);
                            signalCancelLocked(key);
                        }

                        if (found) {
                            {
                                // sequence-gated tombstone (see CancelInfo)
                                int cseq = t.submit_seq.load(std::memory_order_relaxed);
                                auto& ck = t.cancelled_keys[key];
                                ck.ttl = 2;
                                if (cseq > ck.seq) {
                                    ck.seq = cseq;
                                }
                            }
                            if (pinfo_copy.continue_poll_in_flight) {
                                // Worker is currently running continuePoll() on
                                // this op — defer the abort until ContinuePollResult
                                // arrives (same rationale as IoCommand::Cancel).
                                uint64_t op_id = pinfo_copy.op_id;
                                // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                                // (see applyModuleCleanupCancel())
                                applyModuleCleanupCancel(pinfo_copy);
                                t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                            } else {
                                doCancelIntern(pinfo_copy, xsink);
                                pinfo_copy.cleanup(xsink);
                            }
                        }
                    }

                    // Always record this owner as recently cancelled, even when no
                    // matching entries were in the cache.  This covers the race where
                    // cancelByOwner() runs BEFORE submitConnectionOp() inserts the
                    // entry: SubmitOp will detect the cancelled owner and dispatch
                    // onComplete(canceled=true) immediately instead of silently
                    // inserting an operation that will never be cancelled.
                    // I/O-thread-only — no locking needed.
                    /* Tombstone is sequence-gated: the SubmitOp handler accepts
                       a submit whose seq_at_push is strictly greater than
                       this recorded seq (a fresh submit pushed after the
                       cancel).  This makes synchronous cancelByOwner()
                       followed by a fresh submit (FtpClient
                       disconnect/reconnect) work without depending on TTL
                       aging.  Use max() so a later cancel cannot retreat the
                       gate. */
                    // a cancel restricted to the operations of an application (qore#7010) records the owner only if
                    // it canceled one of them, and only for that application: the submissions of the owner by other
                    // applications are not refused
                    if (!cmd.restrict_app.restricted || local_count) {
                        auto& ci = t.cancelled_owners[QoreCallDispatcher::ownerMarkKey(cmd.owner, cmd.restrict_app)];
                        ci.ttl = 2;
                        if (cmd.seq_at_push > ci.seq) {
                            ci.seq = cmd.seq_at_push;
                        }
                    }

                    // Report actual cancel count into the shared completion.
                    if (cmd.completion) {
                        cmd.completion->cancel_count.fetch_add(local_count,
                            std::memory_order_relaxed);
                    }

                    // Signal done — completeOne() handles both the
                    // last-thread-broadcasts case and the skip-broadcast
                    // case when the completion is uniquely held.  Must be
                    // called under m (acquired here).
                    if (cmd.completion) {
                        AutoLocker al(m);
                        cmd.completion->completeOne();
                        cmd.completion->deref();
                        cmd.completion = nullptr;
                    }
                    break;
                }

                case IoCommand::CancelByProgram: {
                    // the operations of the Program whose cancellation an earlier command (a cancellation by key,
                    // owner or socket, a replacing submit) deferred until the result of their step: the caller waits
                    // for them too, before the deferrals below are added (qore#6703)
                    if (cmd.completion && cmd.wait_deferred) {
                        for (auto& [op_id, pending] : t.pending_aborts) {
                            if (pending.spop_obj && pending.spop_obj->getProgram() == cmd.pgm) {
                                // deferred by an earlier command, without this command's delegation
                                applyModuleCleanupCancel(pending);
                                attachDeferredCancel(pending, cmd.completion);
                            }
                        }
                    }

                    // Find all operations belonging to this QoreProgram, or without a Program the operations of work
                    // of the module cleanup that it does not count (cancelModuleCleanupUncounted(), qore#7027)
                    std::vector<std::string> keys;
                    for (auto& [key, pinfo] : t.cache) {
                        if (!cmd.pgm) {
                            // the cleanup wait in which any prior wake was made ends with this round-trip:
                            // operations still running after this point must not be promoted into later modules'
                            // teardown (qore#10187)
                            pinfo.module_cleanup_woken = false;
                        }
                        if (cmd.pgm ? (pinfo.spop_obj && pinfo.spop_obj->getProgram() == cmd.pgm)
                                : async_io_module_cleanup_cancel_match(pinfo.sandbox_ctx,
                                    cmd.module_cleanup_deadline)) {
                            keys.push_back(key);
                        }
                    }

                    // Cancel each one — unregister from EventLoop on the I/O thread
                    for (auto& key : keys) {
                        auto it = t.cache.find(key);
                        if (it != t.cache.end()) {
                            ASYNC_IO_TRACE("cache.erase IO_CMD_CANCEL_BY_PROGRAM key='%s' owner='%s'\n",
                                key.c_str(), it->second.owner.c_str());
                            PollInfo pinfo_copy = retireOp(t, it, xsink);
                            bool in_flight = pinfo_copy.continue_poll_in_flight;

                            if (in_flight) {
                                // Worker is currently running continuePoll for
                                // this op — defer doCancelIntern until
                                // ContinuePollResult arrives.  waitForProgramIdle
                                // on the caller side only reflects worker items
                                // that have been popped off the dispatcher
                                // queue; queued-but-not-yet-popped items would
                                // race with the caller's Phase-3 doCancelIntern.
                                uint64_t op_id = pinfo_copy.op_id;
                                // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                                // (see applyModuleCleanupCancel())
                                applyModuleCleanupCancel(pinfo_copy);
                                // the caller waits until the cancellation has run, while the Program is still marked
                                // as shutting down, so that its callbacks are discarded (qore#6703)
                                if (cmd.completion && cmd.wait_deferred) {
                                    attachDeferredCancel(pinfo_copy, cmd.completion);
                                }
                                t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
                                if (!cmd.pgm && cmd.completion) {
                                    // reported to the cleanup, which waits for the result of the step (qore#7027)
                                    cmd.completion->in_flight_canceled.fetch_add(1, std::memory_order_relaxed);
                                    if (cmd.module_cleanup_deadline) {
                                        // named in the warning of the deadline
                                        const PollInfo& aborted = t.pending_aborts.find(op_id)->second;
                                        try {
                                            std::string name = moduleCleanupOpName(aborted);
                                            AutoLocker al2(cmd.completion->pinfos_lock);
                                            cmd.completion->in_flight_names.push_back(std::move(name));
                                        } catch (std::bad_alloc&) {
                                            // canceled without its name
                                        }
                                    }
                                }
                            } else if (cmd.completion) {
                                // Append to the completion's shared vector
                                // (guarded by its own pinfos_lock).
                                AutoLocker al2(cmd.completion->pinfos_lock);
                                cmd.completion->cancel_pinfos.push_back(
                                    std::move(pinfo_copy));
                            }

                            // Signal any pending cancel waiters for this key
                            {
                                AutoLocker al(m);
                                signalCancelLocked(key);
                            }
                        }
                    }

#ifdef DEBUG
                    // a step taken before the cancellation continues (see DBG_CANCEL_STEP_BEFORE_ENTRY)
                    dbgEndCancelPause(DBG_CANCEL_STEP_BEFORE_ENTRY);
#endif
                    // Decrement pending thread count; last thread signals done
                    if (cmd.completion) {
                        AutoLocker al(m);
                        cmd.completion->completeOne();
                        cmd.completion->deref();
                        cmd.completion = nullptr;
                    }
                    break;
                }

                case IoCommand::GetInfo: {
                    // Build cache key list for this thread's cache
                    ExceptionSink info_xsink;
                    ReferenceHolder<QoreListNode> keys(new QoreListNode(stringTypeInfo), &info_xsink);
                    for (auto& [key, pinfo] : t.cache) {
                        keys->push(new QoreStringNode(key), &info_xsink);
                    }

                    // Every I/O thread appends its own entry to the shared
                    // result under m; the last one to complete signals the
                    // waiter.  We can't peek pending_threads (racy: two
                    // threads could both see 1 between atomic decrements),
                    // so "last" is claimed with the same fetch_sub that
                    // completeOne() would do, inline here so that the entry
                    // is installed BEFORE the broadcast.
                    if (cmd.completion) {
                        AutoLocker al(m);
                        if (cmd.completion->is_unique()) {
                            // No waiter: skip the broadcast and the
                            // result build entirely (nothing to hand to).
                            cmd.completion->pending_threads.fetch_sub(1,
                                std::memory_order_relaxed);
                        } else {
                            if (!cmd.completion->info_result) {
                                cmd.completion->info_result = new QoreHashNode(autoTypeInfo);
                                cmd.completion->info_result->setKeyValue("threads",
                                    new QoreListNode(autoTypeInfo), &info_xsink);
                            }
                            ReferenceHolder<QoreHashNode> entry(new QoreHashNode(autoTypeInfo), &info_xsink);
                            entry->setKeyValue("index", (int64)t.thread_idx, &info_xsink);
                            entry->setKeyValue("tid", (int64)t.tid, &info_xsink);
                            entry->setKeyValue("cache_keys", keys.release(), &info_xsink);
                            entry->setKeyValue("timeouts", (int64)t.timeout_heap.size(), &info_xsink);
                            setRegistrationInfo(*entry, t, &info_xsink);
                            QoreValue tv = cmd.completion->info_result->getKeyValue("threads");
                            assert(tv.getType() == NT_LIST);
                            tv.get<QoreListNode>()->push(entry.release(), &info_xsink);
                            if (cmd.completion->pending_threads
                                    .fetch_sub(1, std::memory_order_acq_rel) == 1) {
                                cmd.completion->done = true;
                                cmd.completion->cond.broadcast();
                            }
                        }
                        cmd.completion->deref();
                        cmd.completion = nullptr;
                    }
                    info_xsink.clear();
                    break;
                }

                case IoCommand::WakeSocket: {
                    // I/O thread only — no lock needed
                    t.recordWake(cmd.sock_hash);
                    if (cmd.module_cleanup_delegate) {
                        noteModuleCleanupWake(t, cmd.sock_hash);
                    }
                    break;
                }

                case IoCommand::RetryWorkerStart: {
                    // a callback worker may be started again (qore#7834)
                    if (QoreCallDispatcher* d = call_dispatcher.load(std::memory_order_acquire)) {
                        d->retryWorkerStart();
                    }
                    break;
                }

                case IoCommand::AddTimer: {
                    // Register timer in EventLoop with pre-allocated ID
                    t.loop->addTimer(cmd.timer_deadline_us, nullptr, cmd.timer_id, cmd.timer_monotonic);
                    break;
                }

                case IoCommand::CancelTimer: {
                    // Cancel timer in EventLoop; user data was already cleaned up
                    // in cancelTimer() when the entry was removed from timer_info_map
                    t.loop->cancelTimer(cmd.timer_id);
                    break;
                }

                case IoCommand::SubmitOp: {
                    ASYNC_IO_TRACE("processCmd SubmitOp key='%s' owner='%s' thread_idx=%d\n",
                        cmd.key.c_str(), cmd.owner.c_str(), t.thread_idx);
                    // the caller of exec() already has the error of a start that failed (noteIoThreadStartFailed()):
                    // the operation must not run, as the caller can submit it again
                    if (cmd.submit_sync_release && cmd.submit_sync_release->startFailed()) {
                        refuseSubmit(cmd, nullptr, xsink);
                        break;
                    }
                    // Reject stale re-submissions for recently-cancelled keys.
                    // Sequence-gated (see CancelInfo): reject only when this
                    // SubmitOp was pushed at or before the cancel
                    // (seq_at_push <= seq) — a genuinely stale racing
                    // resubmit.  A strictly-greater seq is a deliberate
                    // cancel-then-resubmit on the same key (e.g. a WebSocket
                    // reconnect cancelling the HCIO poll op then submitting
                    // the WS poll op on the same socket fd) and must fall
                    // through to create the live op, not be canceled here.
                    //
                    // The canceled-key tombstone is keyed by the key alone, also for a cancel restricted to the
                    // operations of an application (qore#7010): a submission of the key by another application,
                    // queued before the cancel, would collide with the canceled operation's key anyway (it is refused
                    // without replace_existing, and may not replace another application's operation with it), so
                    // refusing it as stale takes nothing from it that the collision would not
                    auto ck_it = t.cancelled_keys.find(cmd.key);
                    if (ck_it != t.cancelled_keys.end()
                            && cmd.seq_at_push <= ck_it->second.seq) {
                        ck_it->second.ttl = 2;
                        // Do NOT silently drop the submit payload: that would
                        // strand a caller blocked on cmd.submit_queue forever
                        // (Queue::get() has no queue-level timeout).  Build a
                        // PollInfo from the payload and route through
                        // doCancelIntern() + cleanup() so the caller receives
                        // a canceled completion (deliver-exactly-once
                        // invariant), exactly like the cancelled_owners path
                        // below.
                        // the operation is completed as when it is admitted and canceled: with the sandbox context of its
                        // submitter, its inherited owner and its state events, and its registration is released
                        refuseSubmit(cmd, nullptr, xsink);
                        break;
                    }
                    // Detect the cancelByOwner-before-submit race: if this owner
                    // was cancelled (even when the cache was empty at cancel time),
                    // dispatch onComplete(canceled=true) immediately instead of
                    // inserting an entry that will never be cancelled.
                    //
                    // Sequence gate: only reject when this SubmitOp's
                    // seq_at_push is <= the recorded cancel seq.  A
                    // strictly-greater seq means this submit was pushed
                    // after the cancel under m and is therefore a fresh
                    // submit, not a stale racing resubmit.
                    {
                        auto co_it = t.cancelled_owners.find(cmd.owner);
                        if (co_it == t.cancelled_owners.end() || cmd.seq_at_push > co_it->second.seq) {
                            // the owner canceled for the submitter's application by a restricted cancel (qore#7010)
                            AioAppRestriction submitter;
                            submitter.restricted = true;
                            submitter.app_id = cmd.submit_app_id;
                            co_it = t.cancelled_owners.find(QoreCallDispatcher::ownerMarkKey(cmd.owner, submitter));
                        }
                        if (co_it != t.cancelled_owners.end()
                                && cmd.seq_at_push <= co_it->second.seq) {
                            // Reset TTL — keep blocking further stale submits
                            // for this owner
                            co_it->second.ttl = 2;
                            // Also block key-based re-submissions
                            // (sequence-gated, see CancelInfo: this stale
                            // submit and earlier are blocked; a later fresh
                            // submit with a strictly-greater seq_at_push is
                            // accepted)
                            {
                                auto& ck = t.cancelled_keys[cmd.key];
                                ck.ttl = 2;
                                if (cmd.seq_at_push > ck.seq) {
                                    ck.seq = cmd.seq_at_push;
                                }
                            }
                            // Build a PollInfo from the submit payload so
                            // doCancelIntern() can fire the action's abort and
                            // dispatch onComplete(canceled=true) to the caller.
                            // the operation is completed as when it is admitted and canceled: with the sandbox context of its
                            // submitter, its inherited owner and its state events, and its registration is released
                            refuseSubmit(cmd, nullptr, xsink);
                            break;
                        }
                    }
                    // A submission that collided with the key of an operation of another I/O thread when it was queued
                    // is refused as one that collides on this thread (qore#7624)
                    if (cmd.submit_key_collision != KeyCollision::None) {
                        ExceptionSink refuse_xsink;
                        if (cmd.submit_key_collision == KeyCollision::Refuse) {
                            refuse_xsink.raiseException("ASYNC-IO-ERROR", "operation with key '%s' already exists; "
                                "use replace=True to replace", cmd.key.c_str());
                        } else {
                            refuse_xsink.raiseException("ASYNC-IO-KEY-ERROR", "the key '%s' is in use by an "
                                "operation of other code", cmd.key.c_str());
                        }
                        // for the submitter's receivers, and for the onComplete() of the operation's
                        // object, which converts it where it runs (qore#9181)
                        ReferenceHolder<QoreHashNode> refuse_ex(nullptr, xsink);
                        AsyncIoExceptionRef refuse_op_ex;
                        if (QoreException* ex_obj = qore_exception_sink_ops(refuse_xsink).getException()) {
                            refuse_ex = async_io_step_exception(*ex_obj, cmd.submit_receiver_view,
                                cmd.submit_has_qore_on_complete, cmd.submit_spop_obj
                                    ? cmd.submit_spop_obj->getProgram() : nullptr,
                                cmd.submit_sandbox_ctx, refuse_op_ex);
                        }
                        refuse_xsink.clear();
                        refuseSubmit(cmd, *refuse_ex, xsink, std::move(refuse_op_ex));
                        break;
                    }
                    // Worker thread submitted an operation — insert into cache
                    // (cache is I/O-thread-only, no lock needed)
                    //
                    // If an existing entry is present, clean it up before
                    // overwriting below.  The pinfo.* assignments below
                    // overwrite pointers without dereffing, so without this
                    // step the previous pinfo's refcounted fields leak.
                    // Managers re-submit the same spop after each onComplete
                    // cycle (without replace=True), relying on this cleanup.
                    // the same spop re-submitted keeps its ID: its event loop
                    // registrations are kept for it
                    uint64_t resubmitted_id = 0;
                    // the key token of the operation of this thread that the submission replaces (qore#7624)
                    uint64_t inherited_key_token = 0;
                    // true if the same operation is submitted again while a step of it is in flight on a worker
                    bool step_in_flight = false;
                    // a wake kept for the step (see PollInfo::woken_in_flight), which the new submission takes over
                    bool step_woken = false;
                    {
                        auto it = t.cache.find(cmd.key);
                        // sandboxed code does not replace the operation of another application: its operation is not
                        // started, and its result is a canceled result with the error that the same-thread path raises
                        // (qore#7010); a submission that does not replace is refused below for every caller, with the
                        // error of qore#7108
                        if (it != t.cache.end() && cmd.submit_replace && submitTakesKeyOfOther(cmd.submit_sandboxed,
                                cmd.submit_app_id, it->second, cmd.submit_spop_obj)) {
                            ExceptionSink refuse_xsink;
                            refuse_xsink.raiseException("ASYNC-IO-KEY-ERROR", "the key '%s' is in use by an operation "
                                "of other code", cmd.key.c_str());
                            // for the submitter's receivers, and for the onComplete() of the operation's
                            // object, which converts it where it runs (qore#9181)
                            ReferenceHolder<QoreHashNode> refuse_ex(nullptr, xsink);
                            AsyncIoExceptionRef refuse_op_ex;
                            if (QoreException* ex_obj = qore_exception_sink_ops(refuse_xsink).getException()) {
                                refuse_ex = async_io_step_exception(*ex_obj, cmd.submit_receiver_view,
                                    cmd.submit_has_qore_on_complete, cmd.submit_spop_obj
                                        ? cmd.submit_spop_obj->getProgram() : nullptr,
                                    cmd.submit_sandbox_ctx, refuse_op_ex);
                            }
                            refuse_xsink.clear();
                            refuseSubmit(cmd, *refuse_ex, xsink, std::move(refuse_op_ex));
                            break;
                        }
                        if (it != t.cache.end()) {
                            if (it->second.spop_obj == cmd.submit_spop_obj) {
                                // Same spop re-submitted — cleanup without cancel
                                // (canceling would deliver an unexpected
                                // onComplete(canceled=True) for an op we're
                                // immediately re-queueing).
                                resubmitted_id = it->second.op_id;
                                PollInfo old_pinfo = t.takeOpKeepingId(it);
                                inherited_key_token = old_pinfo.key_token;
                                key_registry.update(cmd.key, inherited_key_token, cmd.submit_app_id,
                                    cmd.submit_spop_obj);
                                // the new submission waits for the step: no second step of the operation may run
                                // meanwhile, and the step's result, for the same operation ID, is the new
                                // submission's
                                step_in_flight = old_pinfo.continue_poll_in_flight;
                                step_woken = old_pinfo.woken_in_flight;
                                old_pinfo.cleanup(xsink);
                            } else if (!cmd.submit_replace) {
                                // A different operation under the key, and the caller did not ask to replace it (as
                                // on the same-thread path above, where the submit raises): the submission is
                                // refused, and the operation that is there is left alone (qore#7108).  The caller
                                // gets a canceled result with the error, so that nothing waits for it forever (the
                                // deliver-exactly-once invariant, as for a stale submission above).
                                ExceptionSink refuse_xsink;
                                refuse_xsink.raiseException("ASYNC-IO-ERROR", "operation with key '%s' already exists; "
                                    "use replace=True to replace", cmd.key.c_str());
                                // for the submitter's receivers, and for the onComplete() of the operation's
                                // object, which converts it where it runs (qore#9181)
                                ReferenceHolder<QoreHashNode> refuse_ex(nullptr, xsink);
                                AsyncIoExceptionRef refuse_op_ex;
                                if (QoreException* ex_obj = qore_exception_sink_ops(refuse_xsink).getException()) {
                                    refuse_ex = async_io_step_exception(*ex_obj, cmd.submit_receiver_view,
                                        cmd.submit_has_qore_on_complete, cmd.submit_spop_obj
                                            ? cmd.submit_spop_obj->getProgram() : nullptr,
                                        cmd.submit_sandbox_ctx, refuse_op_ex);
                                }
                                refuse_xsink.clear();
                                refuseSubmit(cmd, *refuse_ex, xsink, std::move(refuse_op_ex));
                                break;
                            } else {
                                // Different spop on same key and the caller asked to replace it: cancel the old
                                // operation and clean up; the replacing operation takes over its key token
                                inherited_key_token = it->second.key_token;
                                it->second.key_token = 0;
                                // the replacing operation owns the key before any result of the replaced one can be
                                // observed
                                key_registry.update(cmd.key, inherited_key_token, cmd.submit_app_id,
                                    cmd.submit_spop_obj);
                                PollInfo old_pinfo = retireOp(t, it, xsink);
                                if (old_pinfo.continue_poll_in_flight) {
                                    // a step of the replaced operation is still running on a worker: its
                                    // cancellation (abort() and the canceled result) waits for the step's
                                    // result, as a Cancel does; the replacing operation has a new ID, so the
                                    // step's result is not applied to it
                                    uint64_t old_id = old_pinfo.op_id;
                                    // a cancel of the module cleanup that waits for the operation's step is completed for the cleanup
                                    // (see applyModuleCleanupCancel())
                                    applyModuleCleanupCancel(old_pinfo);
                                    t.pending_aborts.emplace(old_id, std::move(old_pinfo));
                                } else {
                                    doCancelIntern(old_pinfo, xsink);
                                    old_pinfo.cleanup(xsink);
                                }
                            }
                        }
                    }
                    PollInfo& pinfo = t.cache.emplaceWithId(cmd.key, resubmitted_id);
                    t.cache_size.fetch_add(1, std::memory_order_relaxed);
                    pinfo.app_pgm_id = cmd.submit_app_id;
                    // the key token: the reservation of the submission, or the one of the operation of this thread
                    // that it replaces (qore#7624); the reservation passes to the operation
                    pinfo.key_token = cmd.submit_key_token ? cmd.submit_key_token : (inherited_key_token
                        ? inherited_key_token : key_registry.adopt(cmd.key, t.thread_idx, cmd.submit_app_id,
                            cmd.submit_spop_obj));
                    cmd.submit_key_token = 0;
                    pinfo.continue_poll_in_flight = step_in_flight;
                    pinfo.woken_in_flight = step_woken;
                    pinfo.sock_obj = cmd.submit_sock_obj;       // ownership transferred
                    pinfo.sock = cmd.submit_sock;               // ownership transferred
#ifdef DEBUG
                    dbg_note_socket_controller_op(pinfo.sock, pinfo.dbg_counted, 1);
#endif
                    pinfo.spop_obj = cmd.submit_spop_obj;       // ownership transferred
                    pinfo.spop_base = cmd.submit_spop_base;     // ownership transferred
                    pinfo.poll_info = cmd.submit_poll_info;     // ownership transferred
                    pinfo.other = cmd.submit_other;             // ownership transferred
                    pinfo.queue = cmd.submit_queue;             // ownership transferred
                    pinfo.queue_obj = cmd.submit_queue_obj;     // ownership transferred
                    pinfo.state_queue = cmd.submit_state_queue; // ownership transferred
                    pinfo.state_queue_obj = cmd.submit_state_queue_obj; // ownership transferred
                    pinfo.notify_states = std::move(cmd.submit_notify_states);
                    pinfo.timeout_us = cmd.submit_timeout_us;
                    pinfo.owner = cmd.owner;
                    pinfo.inherited_owner = cmd.inherited_owner;
                    pinfo.timeout_date_us = 0;
                    pinfo.has_qore_abort = cmd.submit_has_qore_abort;
                    pinfo.has_qore_on_complete = cmd.submit_has_qore_on_complete;
                    pinfo.socket_async_io = cmd.submit_socket_async_io;
                    pinfo.submit_route_sock_hash = cmd.submit_route_sock_hash;
                    pinfo.submit_route_thread_idx = cmd.submit_route_thread_idx;
                    pinfo.controller = this;
                    pinfo.sandbox_ctx = std::move(cmd.submit_sandbox_ctx);
                    pinfo.access_refusals = std::move(cmd.submit_access_refusals);
                    pinfo.receiver_view = std::move(cmd.submit_receiver_view);
                    pinfo.sync_release = std::move(cmd.submit_sync_release);

                    // Set controller back-reference so wakeIoThread() works; an operation whose object was deleted
                    // before the submission was processed is canceled at its next command pass
                    if (pinfo.spop_base) {
                        if (attachOp(pinfo.spop_base, pinfo.sock_obj, pinfo.spop_attach_id)) {
                            postDeletedOpCancel(pinfo.spop_base, t.thread_idx);
                        }
                    } else if (cmd.submit_qop_registered) {
                        // the registration by the operation's object passes to the entry (qore#6531)
                        pinfo.qop_registered = true;
                        pinfo.qop_gen = cmd.submit_qop_gen;
                        cmd.submit_qop_registered = false;
                        if (isQoreOpDeleted(pinfo.spop_obj, pinfo.qop_gen)) {
                            postDeletedObjCancel(pinfo.spop_obj, t.thread_idx);
                        }
                    }

                    // Queue for first continuePoll in Phase 1
                    t.new_entry_ids.push_back(pinfo.op_id);

                    // Null out command fields to prevent double-free
                    cmd.submit_sock_obj = nullptr;
                    cmd.submit_sock = nullptr;
                    cmd.submit_spop_obj = nullptr;
                    cmd.submit_spop_base = nullptr;
                    cmd.submit_poll_info = nullptr;
                    cmd.submit_other = nullptr;
                    cmd.submit_queue = nullptr;
                    cmd.submit_queue_obj = nullptr;
                    cmd.submit_state_queue = nullptr;
                    cmd.submit_state_queue_obj = nullptr;
                    cmd.submit_socket_async_io = false;
                    cmd.submit_route_sock_hash.clear();
                    cmd.submit_route_thread_idx = -1;
                    // work of the module cleanup admitted after its deadline is canceled at once (qore#7027)
                    if (async_io_module_cleanup_delegate(pinfo.sandbox_ctx)) [[unlikely]] {
                        cancelAdmittedAfterModuleCleanupDeadline(t, cmd.key, cmd.submit_module_cleanup_handed_over,
                            xsink);
                    }
                    break;
                }

                case IoCommand::ContinuePollResult: {
                    // Result from async continuePoll() dispatch from worker thread
                    // Cache is I/O-thread-only — no lock needed
                    bool finished = false;
                    bool deliver_finished = false;
                    DeferredDelivery dd = {};

                    {
                        // the step's operation is found by its ID, which no other operation takes over: another
                        // operation can have taken over the key while the step was in flight (a replacing submit)
                        OpCache::node_t* it = t.cache.findId(cmd.continue_poll_op_id);
                        if (!it) {
                            // Operation was canceled (or replaced) while continuePoll was in flight
                            releaseStepResult(cmd.continue_poll_result, cmd.continue_poll_ex, cmd.continue_poll_ctx,
                                xsink, cmd.module_cleanup_delegate);
                            // If Cancel / CancelOwner deferred the abort while
                            // this continuePoll was in flight, the worker has
                            // now returned — run the deferred abort here so
                            // callAbort → socket close → SSL_shutdown cannot
                            // race with the worker's SSL operations.
                            auto pit = t.pending_aborts.find(cmd.continue_poll_op_id);
                            if (pit != t.pending_aborts.end()) {
#ifdef DEBUG
                                // a test can make the I/O thread wait here, as a slow I/O thread would, if no caller
                                // waits for the cancellation (qore#6703)
                                if (pit->second.deferred_cancels.empty()) {
                                    dbgTakeCancelPause(DBG_CANCEL_DEFERRED_RESULT);
                                }
#endif
                                PollInfo deferred = std::move(pit->second);
                                t.pending_aborts.erase(pit);
                                // the values of the held exception can have destructors (see AsyncIoHeldException;
                                // qore#9181): released with the context of the deferred cancellation, which a module
                                // cleanup gives its delegation
                                releaseHeldException(cmd.continue_poll_op_ex, deferred.sandbox_ctx, xsink);
                                // the step that was in flight is reported before the cancellation ends the
                                // operation
                                if (cmd.continue_poll_has_state && deferred.state_queue) {
                                    noteOperationState(deferred, cmd.continue_poll_state.c_str());
                                }
                                // a caller of cancelByProgram() waits for the operation and cancels it itself, as it
                                // cancels the Program's other operations (qore#6703)
                                if (!handBackDeferredCancel(deferred, t.pending_abort_cancel_hash.find(
                                        cmd.continue_poll_op_id) != t.pending_abort_cancel_hash.end(), xsink)) {
                                    doCancelIntern(deferred, xsink);
                                    deferred.cleanup(xsink);
                                }
                                completePendingSocketCancel(t, cmd.continue_poll_op_id, xsink);
                            } else {
                                // its values can have destructors (see AsyncIoHeldException; qore#9181); with the
                                // submitter's context kept with it and the command's module cleanup delegation
                                releaseHeldException(cmd.continue_poll_op_ex, AsyncIoSandboxContext(), xsink,
                                    cmd.module_cleanup_delegate);
                            }
                            break;
                        }

                        PollInfo& pinfo = it->second;
                        pinfo.continue_poll_in_flight = false;

                        // the state the worker read after the step; an event pushed now precedes the result that
                        // this command can deliver below
                        if (cmd.continue_poll_has_state && pinfo.state_queue) {
                            noteOperationState(pinfo, cmd.continue_poll_state.c_str());
                        }

                        // the operation can have been submitted again by other code while the step ran (qore#9181)
                        if (cmd.continue_poll_ex) {
                            cmd.continue_poll_ex = async_io_step_exception_for(cmd.continue_poll_ex,
                                cmd.continue_poll_op_ex, pinfo.receiver_view, xsink);
                        }

                        if (cmd.continue_poll_ex || cmd.continue_poll_end != AsyncIoStepEnd::Pending) {
                            // Operation finished (error or completed), or its step was discarded, as the end of its
                            // Program or a flush of its owner dropped it before a worker ran it: the operation did not
                            // reach its goal and ends as canceled
                            finished = true;
                            const bool canceled = cmd.continue_poll_end == AsyncIoStepEnd::Discarded;
                            // it is processed in place below, without registrations (see retireOp())
                            unregisterOp(t, pinfo.op_id, pinfo.sandbox_ctx, xsink);

                            // Promote an operation woken during module cleanup only now that it has actually
                            // completed (qore#10187)
                            applyModuleCleanupWokenCompletion(pinfo);

                            // the completion and the result of the operation are raised for its submitter (qore#7286)
                            AsyncIoWorkScope origin(pinfo.sandbox_ctx, pinfo.access_refusals);
                            bool handled = pinfo.spop_base
                                ? pinfo.spop_base->handleCompletion(canceled, cmd.continue_poll_ex, xsink)
                                : false;
                            bool deliver_result = pinfo.queue || pinfo.has_qore_on_complete || !handled;

                            QoreHashNode* result_hash = deliver_result
                                ? buildResultHash(pinfo, canceled, cmd.continue_poll_ex, xsink)
                                : nullptr;
                            // as in Phase 3
                            if (cmd.continue_poll_ex && result_hash && !cmd.continue_poll_ex->is_unique()) {
                                cmd.continue_poll_ex->deref(xsink);
                                cmd.continue_poll_ex = nullptr;
                            } else if (cmd.continue_poll_ex) {
                                QoreHashNode* no_poll_info = nullptr;
                                releaseStepResult(no_poll_info, cmd.continue_poll_ex, pinfo.sandbox_ctx, xsink,
                                    cmd.module_cleanup_delegate);
                            }

                            if (deliver_result) {
                                deliver_finished = true;
                                dd.key = it->first;
                                dd.app_pgm_id = pinfo.app_pgm_id;
                                dd.queue = pinfo.queue;
                                if (dd.queue) { dd.queue->ref(); }
                                dd.queue_obj = pinfo.queue_obj;
                                if (dd.queue_obj) { dd.queue_obj->ref(); }
                                dd.spop_obj = pinfo.spop_obj;
                                if (dd.spop_obj) { dd.spop_obj->ref(); }
                                dd.has_on_complete = pinfo.has_qore_on_complete;
                                dd.result = result_hash;
                                dd.owner = pinfo.owner;
                                dd.sandbox_ctx = pinfo.sandbox_ctx;
                                dd.sync_release = pinfo.sync_release;
                                // the exception for onComplete(), which converts it for the code of the operation's
                                // object (qore#9181)
                                if (pinfo.has_qore_on_complete) {
                                    dd.op_ex = std::move(cmd.continue_poll_op_ex);
                                }
                            }
                            // one that is not delivered is released off this thread (see AsyncIoHeldException)
                            releaseHeldException(cmd.continue_poll_op_ex, pinfo.sandbox_ctx, xsink);

                            // Terminal completion committed (or consumed by
                            // C++ handleCompletion when deliver_result is
                            // false, in which case there is no queue): the
                            // cleanup() backstop must not synthesize a
                            // duplicate.
                            pinfo.completion_delivered = true;

                            {
                                AutoLocker al(m);
                                signalCancelLocked(it->first);
                            }

                            ASYNC_IO_TRACE("cache.erase IO_CMD_CONTINUE_POLL_RESULT key='%s' "
                                "owner='%s' ex=%p end=%d has_on_complete=%d queue=%p\n",
                                it->first.c_str(), pinfo.owner.c_str(),
                                (void*)cmd.continue_poll_ex, (int)cmd.continue_poll_end,
                                (int)pinfo.has_qore_on_complete, (void*)pinfo.queue);
                            pinfo.cleanup(xsink);
                            t.removeUnregisteredOp(cmd.continue_poll_op_id);
                        } else {
                            releaseOpPollInfo(pinfo, xsink);
                            pinfo.poll_info = cmd.continue_poll_result;
                            // a wake that came while the step ran (see PollInfo::woken_in_flight): the operation runs
                            // once more if it waits for an event, as the step may have looked at its state before the
                            // wake; an operation that runs again at once below needs nothing more
                            bool woken = pinfo.woken_in_flight;
                            pinfo.woken_in_flight = false;
                            // queues the operation once more; an allocation failure leaves the mark for a scan of
                            // Phase 1, as nothing may leave the I/O thread
                            auto requeue_woken = [&]() {
                                try {
                                    t.woken_op_ids.push_back(pinfo.op_id);
                                } catch (...) {
                                    pinfo.woken_in_flight = true;
                                    t.woken_op_scan = true;
                                }
                            };

                            if (!cmd.continue_poll_result) {
                                pinfo.cached_sock_hash.clear();
                                pinfo.socket_wait_generation_valid = false;
                                pinfo.cached_sock_obj = nullptr;
                                t.new_entry_ids.push_back(pinfo.op_id);
                            } else {
                                std::string sock_hash;
                                int events = 0;
                                // taken with the lookup of the object that registers the wait, which does not raise
                                // for a pollable object, deleted or not: a lookup of its own would cost one for every
                                // step, and a probe for a class that the object does not have would raise and drop an
                                // exception for every step (qore#8116)
                                bool has_pending_data = false;
#ifdef DEBUG
                                // a test can delete the object waited for here (qore#8092)
                                dbgTakeWaitRegistrationPause(it->first, t.thread_idx);
#endif
                                QoreObject* poll_sock = getSocketFromPollInfo(
                                    cmd.continue_poll_result, sock_hash, events, pinfo.sandbox_ctx, xsink,
                                    &has_pending_data);
                                if (!*xsink && poll_sock && sock_hash.empty()) {
                                    // the object was deleted after the step: the operation runs again, and is ended
                                    // for it (see makeSocketWaitGenerationException()), as no event comes for it
                                    // (qore#8092)
                                    t.new_entry_ids.push_back(pinfo.op_id);
                                } else if (!*xsink && poll_sock) {
                                    // Still pending: the operation is polled again at once only when there is work
                                    // that the OS readiness API may not deliver: application-level data buffered in
                                    // SSL/HTTP/2 layers (not the kernel buffer).
                                    //
                                    // The event loop's level-triggered readiness (epoll and kqueue) reports a
                                    // writable descriptor whenever it is waited for, also a socket whose non-blocking
                                    // connect completed, so a wait for writability sleeps on the fd like a read wait:
                                    // re-polling it at once steps the op continuously while its peer does not read
                                    // (qore#7707, qore#7721).
                                    //
                                    // Plain read waits, including EventNotifier waits, must sleep on the fd:
                                    // re-queuing them here turns an event wait into a busy loop that can starve the
                                    // operation expected to make progress.  An EventNotifier never has pending data
                                    // (QoreEventNotifier, internal to the library, does not override
                                    // AbstractPollableIoObjectBase::hasPendingData()), so its wait sleeps on its fd.
                                    if (has_pending_data) {
                                        t.recordWake(sock_hash);
                                    }
                                    bool force_fd_reregister = hasSocketWaitGenerationChanged(pinfo,
                                        cmd.continue_poll_result);
                                    if (pinfo.spop_base) {
                                        uint32_t gen = pinfo.spop_base->getFdGeneration();
                                        if (gen != pinfo.cached_fd_gen) {
                                            pinfo.cached_fd_gen = gen;
                                            force_fd_reregister = true;
                                        }
                                    } else if (pinfo.spop_obj
                                            && pinfo.spop_obj->getClass()->getClass(CID_SOCKETPOLLOPERATIONBASE)) {
                                        SocketPollOperationBase* spop =
                                            static_cast<SocketPollOperationBase*>(
                                                pinfo.spop_obj->getReferencedPrivateData(
                                                    CID_SOCKETPOLLOPERATIONBASE, xsink));
                                        if (spop) {
                                            uint32_t gen = spop->getFdGeneration();
                                            if (gen != pinfo.cached_fd_gen) {
                                                pinfo.cached_fd_gen = gen;
                                                force_fd_reregister = true;
                                            }
                                            releasePollOperation(spop, xsink, pinfo.sandbox_ctx);
                                        }
                                    }
                                    pinfo.cached_sock_hash = sock_hash;
                                    pinfo.cached_events = events;
                                    pinfo.cached_sock_obj = poll_sock;
                                    auto registration = updateEventLoopRegistration(t, pinfo.op_id, poll_sock,
                                        sock_hash, events, force_fd_reregister, pinfo.sandbox_ctx, xsink);
                                    if (!finishWaitRegistration(t, *it, registration, xsink)) {
                                        break;
                                    }
                                    updateExtraFds(t, pinfo.op_id, poll_sock,
                                        cmd.continue_poll_result, pinfo.sandbox_ctx, xsink);
                                    if (woken) {
                                        requeue_woken();
                                    }
                                } else if (woken) {
                                    // the wait could not be registered: the operation, which waits for nothing then,
                                    // runs once more for the wake
                                    requeue_woken();
                                }
                                snapshotSocketWaitGeneration(pinfo, cmd.continue_poll_result);

                                // Store absolute deadline for protocol-level poll timeout
                                QoreValue ptv = cmd.continue_poll_result->getKeyValue(
                                    "poll_timeout_ms");
                                if (!ptv.isNullOrNothing()) {
                                    pinfo.poll_timeout_deadline_us = getPollTimeoutDeadline(ptv.getAsBigInt());
                                } else {
                                    pinfo.poll_timeout_deadline_us = 0;
                                }
                                // re-arms the operation timeout as well, whose heap entry can have been
                                // consumed while the continuePoll() was in flight
                                armTimeoutHeap(t, pinfo);
                            }
                        }
                    }

                    // Deliver result outside lock
                    if (finished && deliver_finished) {
                        // taken before the context is moved
                        const AsyncIoSandboxContext dd_ctx = dd.queue_obj ? dd.sandbox_ctx : AsyncIoSandboxContext();
                        deliverResult(dd.queue, dd.queue_obj, dd.spop_obj, dd.has_on_complete,
                            dd.result, xsink, dd.owner, std::move(dd.sandbox_ctx), dd.sync_release.get(),
                            dd.app_pgm_id, std::move(dd.op_ex));
                        dd.spop_obj = nullptr;
                        dd.result = nullptr;
                        if (dd.queue) {
                            dd.queue->deref(xsink);
                        }
                        if (dd.queue_obj) {
                            // the last reference to the Queue's object can be this one; see releaseOffIoThread()
                            AsyncIoDeferredRelease refs;
                            refs.queue_obj = dd.queue_obj;
                            refs.setContext(dd_ctx);
                            dd.queue_obj = nullptr;
                            releaseOffIoThread(refs, xsink, dd.sync_release.get());
                        }
                        dd.sync_release.reset();
                    }
                    // nothing else holds the exception kept for onComplete() (see AsyncIoHeldException)
                    assert(!dd.op_ex);
                    releaseHeldException(cmd.continue_poll_op_ex, AsyncIoSandboxContext(), xsink);
                    break;
                }
            }
        }

        // Acknowledge notifier — consume the eventfd/pipe notification so
        // that poll() doesn't busy-wake on stale counters.  Skipping
        // acknowledge when the batch is empty was considered but rejected:
        // it causes a busy-loop from accumulated stale notifications.
        // The locked cmdq check below decides whether a command arrived while
        // we were processing or acknowledging the current batch.
        t.notifier->acknowledge(xsink);
        // this clear also catches anything left pending by the command batch above; report it rather than
        // discarding it silently - a stray exception here is what silently corrupted result hashes before
        logAndClearStrayException("a command or the notifier acknowledge", xsink);

        // Check if new commands arrived during processing/acknowledge.  This
        // must use the same mutex as producers; otherwise we can drain the
        // notifier byte while the command queue still appears empty on this CPU.
        {
            AutoLocker al(m);
            if (t.cmdq.empty()) {
                break;
            }
        }
    }

    // Age out cancelled_keys — decrement TTL and erase expired entries
    if (!t.cancelled_keys.empty()) {
        auto it = t.cancelled_keys.begin();
        while (it != t.cancelled_keys.end()) {
            if (--(it->second.ttl) <= 0) {
                it = t.cancelled_keys.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Age out cancelled_owners — same TTL semantics as cancelled_keys.
    // The gate is sequence-based; TTL is retained only as a memory bound
    // so stale tombstones eventually clear.
    if (!t.cancelled_owners.empty()) {
        auto it = t.cancelled_owners.begin();
        while (it != t.cancelled_owners.end()) {
            if (--(it->second.ttl) <= 0) {
                it = t.cancelled_owners.erase(it);
            } else {
                ++it;
            }
        }
    }

    return false;
}

void AsyncIoControllerPriv::applyModuleCleanupCancel(PollInfo& pinfo) {
    // a context of an operation that the cleanup canceled already is kept; any other one gets a copy that is counted,
    // as the cleanup waits for the work of the operation (qore#6928), and marks that work as the work of a canceled
    // operation, which cannot start new asynchronous work (qore#7027)
    if (async_io_module_cleanup_canceled(pinfo.sandbox_ctx)
            || !(async_io_module_cleanup_delegate(pinfo.sandbox_ctx) || io_command_module_cleanup_delegate
                || qore_module_cleanup_delegation())) {
        return;
    }
    // the operation keeps its own context if the copy cannot be allocated
    try {
        pinfo.sandbox_ctx = std::make_shared<const QoreSandboxContext>(pinfo.sandbox_ctx.get(),
            QoreSandboxContext::ModuleCleanupWork::Canceled);
    } catch (std::bad_alloc&) {
        log(QORE_LOG_LEVEL_ERROR, "out of memory creating the module cleanup context of a canceled %s operation",
            pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "poll");
    }
}

void AsyncIoControllerPriv::noteModuleCleanupWake(IoThreadContext& t, const std::string& sock_hash) {
    if (qore_module_cleanup_deadline_passed()) {
        return;
    }
    auto sit = t.sock_hash_to_ops.find(sock_hash);
    if (sit != t.sock_hash_to_ops.end()) {
        for (uint64_t op_id : sit->second) {
            if (OpCache::node_t* node = t.cache.findId(op_id)) {
                node->second.module_cleanup_woken = true;
            }
        }
        return;
    }
    // Fallback when sock_hash_to_ops has no entry yet: an operation newly admitted to t.cache (queued in
    // new_entry_ids) has not registered a wait fd in sock_hash_to_ops yet, or a multi-step operation's
    // poll_info was cleared while a continuePoll() step is in flight.
    for (auto& kv : t.cache) {
        if (kv.second.cached_sock_hash == sock_hash
                || (kv.second.sock && getSocketHash(kv.second.sock) == sock_hash)) {
            kv.second.module_cleanup_woken = true;
        }
    }
}

void AsyncIoControllerPriv::applyModuleCleanupWokenCompletion(PollInfo& pinfo) {
    if (!pinfo.module_cleanup_woken || async_io_module_cleanup_delegate(pinfo.sandbox_ctx)
            || qore_module_cleanup_deadline_passed()) {
        return;
    }
    try {
        pinfo.sandbox_ctx = std::make_shared<const QoreSandboxContext>(pinfo.sandbox_ctx.get(),
            QoreSandboxContext::ModuleCleanupWork::Submitted);
    } catch (std::bad_alloc&) {
        log(QORE_LOG_LEVEL_ERROR, "out of memory creating the module cleanup context of a woken %s operation",
            pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "poll");
    }
}

void AsyncIoControllerPriv::cancelAdmittedAfterModuleCleanupDeadline(IoThreadContext& t, const std::string& key,
        bool handed_over, ExceptionSink* xsink) {
    // the flag is set before the cancel round of the deadline sends its commands to the I/O threads: an operation that
    // an I/O thread admits after it processed that command, or that it admits while it does not read commands yet,
    // sees it, so no operation of the work of the cleanup escapes both
    // an operation of the cleanup thread itself is canceled by its next cancel round, which it runs after the
    // destructor that submitted it: no round can miss it, and a synchronous wait for it (a destructor that logs out
    // or resolves a name) keeps the operation's own timeout
    if (!handed_over || !qore_module_cleanup_deadline_passed()) {
        return;
    }
    auto it = t.cache.find(key);
    if (it == t.cache.end() || !async_io_module_cleanup_cancel_match(it->second.sandbox_ctx, true)) {
        return;
    }
    PollInfo pinfo_copy = retireOp(t, it, xsink);
    // the operation's work is the work of a canceled operation (applyModuleCleanupCancel()), counted
    applyModuleCleanupCancel(pinfo_copy);
    std::vector<std::string> names;
    try {
        names.push_back(moduleCleanupOpName(pinfo_copy));
    } catch (std::bad_alloc&) {
        // canceled without its name
    }
    if (pinfo_copy.continue_poll_in_flight) {
        // its step is in flight: the cancel completes when its result arrives
        uint64_t op_id = pinfo_copy.op_id;
        t.pending_aborts.emplace(op_id, std::move(pinfo_copy));
    } else {
        doCancelIntern(pinfo_copy, xsink);
        pinfo_copy.cleanup(xsink);
    }
    {
        AutoLocker al(m);
        signalCancelLocked(key);
    }
    qore_module_cleanup_report_canceled(QMCRC_SUBMITTED_AFTER_DEADLINE, names);
}

void AsyncIoControllerPriv::refuseSubmit(Command& cmd, QoreHashNode* cancel_ex, ExceptionSink* xsink,
        AsyncIoExceptionRef op_ex) {
    PollInfo pinfo;
    takeSubmitPollInfo(cmd, pinfo);
    doCancelIntern(pinfo, xsink, cancel_ex, false, std::move(op_ex));
    pinfo.cleanup(xsink);
}

void AsyncIoControllerPriv::takeProgramSubmitsLocked(IoThreadContext& tp, QoreProgram* pgm, std::vector<PollInfo>& out) {
    takeKeptSubmitsLocked(tp, [pgm](const Command& cmd) {
        return cmd.submit_spop_obj && cmd.submit_spop_obj->getProgram() == pgm;
    }, out);
}

void AsyncIoControllerPriv::cancelTakenSubmits(std::vector<PollInfo>& pinfos, const std::string& key,
        ExceptionSink* xsink) {
    // each operation is canceled with an empty sink, as in cancelByProgram(): an exception pending from one would make
    // the abort() of the next return at once; the exceptions are given to the caller at the end
    AsyncIoHeldExceptions held_exceptions(xsink);
    ExceptionSink op_xsink;
    for (auto& pinfo : pinfos) {
        doCancelIntern(pinfo, &op_xsink);
        // a child that an abort() or a destructor forked does not touch the parent's operations (qore#7224)
        if (forked()) {
            held_exceptions.add(op_xsink);
            return;
        }
        pinfo.cleanup(&op_xsink);
        held_exceptions.add(op_xsink);
        if (forked()) {
            return;
        }
    }
    pinfos.clear();
    if (!key.empty()) {
        AutoLocker al(m);
        signalCancelLocked(key);
    }
}

size_t AsyncIoControllerPriv::takeKeptSubmitsLocked(IoThreadContext& tp,
        const std::function<bool(const Command&)>& match, std::vector<PollInfo>& out) {
    if (tp.preserved_submits.empty()) {
        return 0;
    }
    // the room is made first, so that nothing is taken from a submission when an allocation fails: the submissions
    // are then all kept, as they were
    std::vector<Command> keep;
    keep.reserve(tp.preserved_submits.size());
    out.reserve(out.size() + tp.preserved_submits.size());
    // the submissions that are not taken keep their order
    size_t taken = 0;
    for (auto& cmd : tp.preserved_submits) {
        if (match(cmd)) {
            ASYNC_IO_TRACE("preserved submit CANCEL key='%s' owner='%s'\n", cmd.key.c_str(), cmd.owner.c_str());
            // there is room, so nothing is allocated
            out.emplace_back();
            takeSubmitPollInfo(cmd, out.back(), true);
            ++taken;
        } else {
            keep.push_back(std::move(cmd));
        }
    }
    tp.preserved_submits.swap(keep);
    return taken;
}

bool AsyncIoControllerPriv::takeKeptSyncSubmitLocked(IoThreadContext& tp, const std::string& key,
        const QoreObject* spop_obj, std::vector<PollInfo>& out) {
    assert(out.capacity() > out.size());
    for (auto i = tp.preserved_submits.begin(), e = tp.preserved_submits.end(); i != e; ++i) {
        if (i->submit_spop_obj == spop_obj && i->key == key) {
            ASYNC_IO_TRACE("preserved submit CANCEL_SYNC_EXEC key='%s'\n", i->key.c_str());
            out.emplace_back();
            takeSubmitPollInfo(*i, out.back(), true);
            // the other submissions keep their order
            tp.preserved_submits.erase(i);
            return true;
        }
    }
    return false;
}

void AsyncIoControllerPriv::takeSubmitPollInfo(Command& cmd, PollInfo& pinfo, bool dropped) {
    // the submission is not admitted: its key is free for the next one (qore#7624)
    releaseSubmitKey(cmd);
    // the operation is described as it is when it is admitted (processCommands(), SubmitOp), so that its abort() and
    // onComplete() run, and its result is delivered, as for an admitted operation that is canceled: with the
    // sandbox context of the code that submitted it (and its module cleanup state), the owner that it inherited, and
    // the state events that it asked for; a refused submission does not run with less than it was submitted with
    pinfo.sock_obj = cmd.submit_sock_obj;
    pinfo.sock = cmd.submit_sock;
    pinfo.spop_obj = cmd.submit_spop_obj;
    pinfo.spop_base = cmd.submit_spop_base;
    pinfo.poll_info = cmd.submit_poll_info;
    pinfo.other = cmd.submit_other;
    pinfo.queue = cmd.submit_queue;
    pinfo.queue_obj = cmd.submit_queue_obj;
    pinfo.state_queue = cmd.submit_state_queue;
    pinfo.state_queue_obj = cmd.submit_state_queue_obj;
    pinfo.notify_states = std::move(cmd.submit_notify_states);
    pinfo.timeout_us = cmd.submit_timeout_us;
    // moved from a command that is dropped, so that nothing is allocated (qore#9678)
    pinfo.owner = dropped ? std::move(cmd.owner) : cmd.owner;
    pinfo.inherited_owner = dropped ? std::move(cmd.inherited_owner) : cmd.inherited_owner;
    pinfo.has_qore_abort = cmd.submit_has_qore_abort;
    pinfo.has_qore_on_complete = cmd.submit_has_qore_on_complete;
    pinfo.socket_async_io = cmd.submit_socket_async_io;
    pinfo.submit_route_sock_hash = std::move(cmd.submit_route_sock_hash);
    pinfo.submit_route_thread_idx = cmd.submit_route_thread_idx;
    pinfo.controller = this;
    pinfo.sandbox_ctx = std::move(cmd.submit_sandbox_ctx);
    pinfo.access_refusals = std::move(cmd.submit_access_refusals);
    pinfo.receiver_view = std::move(cmd.submit_receiver_view);
    // and for the application of the submitter (qore#7010)
    pinfo.app_pgm_id = cmd.submit_app_id;
    pinfo.sync_release = std::move(cmd.submit_sync_release);
    // the registration by the operation's object of an operation implemented in %Qore passes to the entry, whose
    // cleanup() releases it (qore#6531); it is not left registered for an operation that is never in the cache
    if (!pinfo.spop_base && cmd.submit_qop_registered) {
        pinfo.qop_registered = true;
        pinfo.qop_gen = cmd.submit_qop_gen;
        cmd.submit_qop_registered = false;
    }
    // the payload now belongs to pinfo: its cleanup() releases it
    cmd.submit_sock_obj = nullptr;
    cmd.submit_sock = nullptr;
    cmd.submit_spop_obj = nullptr;
    cmd.submit_spop_base = nullptr;
    cmd.submit_poll_info = nullptr;
    cmd.submit_other = nullptr;
    cmd.submit_queue = nullptr;
    cmd.submit_queue_obj = nullptr;
    cmd.submit_state_queue = nullptr;
    cmd.submit_state_queue_obj = nullptr;
    cmd.submit_socket_async_io = false;
    cmd.submit_route_sock_hash.clear();
    cmd.submit_route_thread_idx = -1;
}

void AsyncIoControllerPriv::dispatchStreamNotifications(SocketPollOperationBase* spop_base, QoreObject* spop_obj,
        const std::string& op_owner, const AsyncIoSandboxContext& op_sandbox_ctx, qore_program_id_t op_app_id) {
    // Check for stream data notifications (HTTP/2 CONNECT streams)
    // After the C++ drain pushes data to Queues, dispatch onStreamData()
    // to the worker pool so the handler thread wakes up.
    auto* h2_op = dynamic_cast<Http2PollOperationPriv*>(spop_base);
    if (h2_op) {
        std::vector<int32_t> ready = h2_op->getAndClearDataReadyStreams();
        if (!ready.empty()) {
            ensureCallDispatcher();
            for (int32_t sid : ready) {
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamDataAsync(
                    spop_obj, std::to_string(sid), op_owner, op_sandbox_ctx, op_app_id);
            }
        }
        // the transmission results of watched responses
        std::vector<std::pair<int32_t, bool>> sent = h2_op->getAndClearResponseSendResults();
        if (!sent.empty()) {
            ensureCallDispatcher();
            for (auto& r : sent) {
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamSendResultAsync(
                    spop_obj, std::to_string(r.first), r.second, op_owner, op_sandbox_ctx, op_app_id);
            }
        }
    }

    // Same for HTTP/2 client poll ops (WebSocket/SSE over H2 CONNECT)
    auto* h2_client_op = dynamic_cast<Http2ClientPollOperationPriv*>(spop_base);
    if (h2_client_op) {
        std::vector<int32_t> ready = h2_client_op->getAndClearDataReadyStreams();
        ASYNC_IO_TRACE("H2Client dispatch: key='%s' ready_streams=%d\n",
            "-", (int)ready.size());
        if (!ready.empty()) {
            ensureCallDispatcher();
            for (int32_t sid : ready) {
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamDataAsync(
                    spop_obj, std::to_string(sid), op_owner, op_sandbox_ctx, op_app_id);
            }
        }
    }

    // Same for HTTP/3 client poll ops (WebSocket/SSE over H3 CONNECT)
    auto* h3_client_op = dynamic_cast<Http3ClientPollOperationPriv*>(spop_base);
    if (h3_client_op) {
        std::vector<int64_t> ready = h3_client_op->getAndClearDataReadyStreams();
        if (!ready.empty()) {
            ensureCallDispatcher();
            for (int64_t sid : ready) {
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamDataAsync(
                    spop_obj, std::to_string(sid), op_owner, op_sandbox_ctx, op_app_id);
            }
        }
    }

    // Same for HTTP/3 server poll ops (WebSocket/SSE over H3 server CONNECT)
    auto* h3_server_op = dynamic_cast<Http3ServerPollOperationPriv*>(spop_base);
    if (h3_server_op) {
        // the transmission results of watched responses
        std::vector<std::pair<std::string, bool>> sent = h3_server_op->getAndClearResponseSendResults();
        if (!sent.empty()) {
            ensureCallDispatcher();
            for (auto& r : sent) {
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamSendResultAsync(
                    spop_obj, r.first, r.second, op_owner, op_sandbox_ctx, op_app_id);
            }
        }
        std::vector<std::string> ready = h3_server_op->getAndClearDataReadyStreams();
        ASYNC_IO_TRACE("AsyncIo h3_server dispatch check ready=%zu\n", ready.size());
        if (!ready.empty()) {
            ensureCallDispatcher();
            for (auto& skey : ready) {
                ASYNC_IO_TRACE("AsyncIo h3_server dispatchStreamDataAsync skey='%s'\n", skey.c_str());
                spop_obj->ref();
                call_dispatcher.load(std::memory_order_acquire)->dispatchStreamDataAsync(
                    spop_obj, skey, op_owner, op_sandbox_ctx, op_app_id);
            }
        }
    }
}

void AsyncIoControllerPriv::attachDeferredCancel(PollInfo& pinfo, AsyncOpCompletion* completion) {
    // without the holder the caller does not wait, and the I/O thread cancels the operation as it would otherwise
    try {
        std::shared_ptr<AsyncOpDeferredCancel> holder = std::make_shared<AsyncOpDeferredCancel>(completion);
        pinfo.deferred_cancels.push_back(std::move(holder));
    } catch (std::bad_alloc&) {
        log(QORE_LOG_LEVEL_ERROR, "out of memory recording the deferred cancellation of a %s operation",
            pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "poll");
    }
}

bool AsyncIoControllerPriv::handBackDeferredCancel(PollInfo& pinfo, bool socket_barrier, ExceptionSink* xsink) {
    if (pinfo.deferred_cancels.empty()) {
        return false;
    }
    // a socket cancel that waited for the step ends after this: a native abort() precedes the close that follows it
    // (an abort() in Qore code runs later, as one dispatched to a worker does), and the socket is free when it returns
    if (socket_barrier) {
        if (!pinfo.has_qore_abort && !(pinfo.spop_base && pinfo.spop_base->needsWorkerDispatch())) {
            // as in doCancelIntern(): the abort() of an operation that the module cleanup canceled cannot start new
            // asynchronous work (qore#7027)
            ModuleCleanupAsyncCallbackHelper canceled_work(async_io_module_cleanup_canceled(pinfo.sandbox_ctx));
            // raised for the operation's submitter (qore#7286)
            AsyncIoWorkScope origin(pinfo.sandbox_ctx, pinfo.access_refusals);
            callAbort(pinfo.spop_obj, xsink);
            pinfo.abort_called = true;
            // the streams that the abort ended are told here, as doCancelIntern() does not call this abort (qore#7241)
            if (pinfo.spop_base && pinfo.spop_obj) {
                dispatchStreamNotifications(pinfo.spop_base, pinfo.spop_obj, pinfo.owner, pinfo.sandbox_ctx,
                    pinfo.app_pgm_id);
            }
        }
        if (pinfo.socket_async_io) {
            clear_socket_async_io_owner(pinfo.sock, xsink);
            pinfo.socket_async_io = false;
        }
    }
    // released after the operation has been handed over, which ends the caller's wait
    std::vector<std::shared_ptr<AsyncOpDeferredCancel>> holders;
    holders.swap(pinfo.deferred_cancels);
    AsyncOpCompletion* completion = holders.front()->completion;
    try {
        AutoLocker al(completion->pinfos_lock);
        // PollInfo is copied here: if that fails, the vector and the operation are unchanged
        completion->deferred_pinfos.push_back(std::move(pinfo));
    } catch (std::bad_alloc&) {
        // the caller's wait ends only after this thread has canceled the operation
        pinfo.deferred_cancels.swap(holders);
        return false;
    }
    return true;
}

bool AsyncIoControllerPriv::anyThreadInExitDrain() const {
    for (const auto& tp : io_threads) {
        if (inExitDrain(*tp)) {
            return true;
        }
    }
    return false;
}

bool AsyncIoControllerPriv::inExitDrain(const IoThreadContext& t) {
    return t.tid && t.commands_closed && !t.exit_cancel_done
#ifdef DEBUG
        // a test holds the thread here while it checks that the fan-outs skip it
        && !t.dbg_held
#endif
        ;
}

void AsyncIoControllerPriv::cancelHandedBack(PollInfo& pinfo, bool inline_on_complete, ExceptionSink* xsink) {
    // the cancellation and the release of the operation's references are work that the module cleanup counts when the
    // cleanup canceled it, as on a worker: they can hand work over to another thread (qore#7239)
    bool cleanup_work = false;
    try {
        // a cancel of the module cleanup applies before the context is read: its abort() and inline onComplete() must
        // not start new asynchronous work (qore#7027)
        applyModuleCleanupCancel(pinfo);
        cleanup_work = async_io_module_cleanup_delegate(pinfo.sandbox_ctx);
        QoreModuleCleanupCountedWorkScope cancel_counted(cleanup_work, &pinfo.owner);
        // abort() and an inline onComplete() run here for the code that submitted the operation, in the context that
        // a worker gives them: its sandbox or isolation, and the delegation of the module cleanup; a copy, as the
        // cancellation can replace the operation's context
        AsyncIoSandboxContext sandbox_ctx = pinfo.sandbox_ctx;
        QoreModuleCleanupDelegateHelper cleanup_delegate(async_io_module_cleanup_delegate(sandbox_ctx));
        // the work of an operation that the cleanup canceled cannot start new asynchronous work (qore#7027)
        ModuleCleanupAsyncCallbackHelper cleanup_callback(async_io_module_cleanup_canceled(sandbox_ctx));
        ExceptionSink pgm_guard_xsink;
        std::unique_ptr<ProgramThreadCountContextHelper> pgm_guard;
        std::unique_ptr<QoreSandboxContextHelper> sandbox_guard;
        if (sandbox_ctx && (sandbox_ctx->manager || sandbox_ctx->policy_manager || sandbox_ctx->isolation)) {
            // the Program of the operation is entered before the sandbox is applied, as on a worker: its abort() and
            // onComplete() are the cleanup of its owner, which has calls of its own for them after a limit, unless
            // sandboxed code that is over its limit makes this call: then it pays for them
            if (pinfo.spop_obj) {
                pgm_guard.reset(new ProgramThreadCountContextHelper);
                pgm_guard->set(&pgm_guard_xsink, pinfo.spop_obj->getProgram(), true);
                // after a failure each method enters the Program itself, and the failure there is its exception
                pgm_guard_xsink.clear();
            }
            sandbox_guard.reset(new QoreSandboxContextHelper(*sandbox_ctx));
        }
        // and for the application of the operation: what it submits belongs to that application (qore#7010)
        std::unique_ptr<AioCallbackAppScope> app_scope;
        if (pinfo.app_pgm_id) {
            app_scope.reset(new AioCallbackAppScope(pinfo.app_pgm_id));
        }
        doCancelIntern(pinfo, xsink, nullptr, inline_on_complete);
    } catch (std::bad_alloc&) {
        // the operation is still released, and the Program's other operations are still canceled
        log(QORE_LOG_LEVEL_ERROR, "out of memory canceling a %s operation",
            pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "poll");
    }
    // a child that the abort() or the inline onComplete() forked does not release the parent's operation (qore#7224)
    if (forked()) {
        return;
    }
    QoreModuleCleanupCountedWorkScope release_counted(cleanup_work, &pinfo.owner);
    pinfo.cleanup(xsink);
}

void AsyncIoControllerPriv::reportInlineOnCompleteException(const PollInfo& pinfo, ExceptionSink& on_complete_xsink) {
    QoreStringValueHelper err_str(on_complete_xsink.getExceptionErr());
    QoreStringValueHelper desc_str(on_complete_xsink.getExceptionDesc());
    const char* class_name = pinfo.spop_obj ? pinfo.spop_obj->getClassName() : "null";
    const char* owner = pinfo.owner.empty() ? "-" : pinfo.owner.c_str();
    ExceptionSink logger_xsink;
    bool logged = logWithSink(&logger_xsink, QORE_LOG_LEVEL_ERROR,
        "AsyncIoController onComplete exception in the module cleanup: %s: %s (class=%s owner=%s)",
        *err_str ? err_str->c_str() : "?", *desc_str ? desc_str->c_str() : "?", class_name, owner);
    if (logged && !logger_xsink) {
        on_complete_xsink.clear();
        return;
    }
    // a callback that called thread_exit leaves no exception, and nothing is reported for it
    if (on_complete_xsink.isException()) {
        printe("unhandled exception in an AsyncIoController onComplete (class=%s owner=%s)%s:\n", class_name, owner,
            logged ? ", which the logger could not log" : "");
    }
    on_complete_xsink.handleExceptions();
    if (logger_xsink) {
        printe("exception raised by the logger while logging the exception of the AsyncIoController onComplete:\n");
        logger_xsink.handleExceptions();
    }
}

void AsyncIoControllerPriv::doCancelIntern(PollInfo& pinfo, ExceptionSink* xsink, QoreHashNode* cancel_ex,
        bool inline_on_complete, AsyncIoExceptionRef op_ex) {
    // the exception of the result for onComplete() goes only to an operation that has one (qore#9181); its values
    // can have destructors (see AsyncIoHeldException)
    if (!pinfo.has_qore_on_complete) {
        releaseHeldException(op_ex, pinfo.sandbox_ctx, xsink);
    }
    // the abort(), the completion and the result of the canceled operation are raised for its submitter (qore#7286)
    AsyncIoWorkScope origin(pinfo.sandbox_ctx, pinfo.access_refusals);
    // an operation that the module cleanup cancels (directly, or with a command that it created: see
    // Command::module_cleanup_delegate) is canceled for the cleanup: its abort(), its onComplete() and the release of
    // its references are work that the cleanup hands over, which can enter the Programs of the modules after the
    // cleanup has closed them (see qore_close_module_programs()); with the context captured when it was submitted, a
    // worker would be refused entry into the Program of the module that submitted it (qore#6510)
    applyModuleCleanupCancel(pinfo);

    // Call abort on the poll operation.
    // Dispatch Qore abort() and C++ wrappers that can call Qore/blocking code
    // to the worker pool to avoid blocking the I/O thread.
    bool worker_abort = pinfo.has_qore_abort || (pinfo.spop_base && pinfo.spop_base->needsWorkerDispatch());
    // an abort() dispatched to a worker is dispatched below, with the delivery of the result, which must follow it
    bool async_abort = worker_abort && on_async_io_thread;
    if (!async_abort && !pinfo.abort_called) {
        // C++ built-in or not on I/O thread - safe to call directly; the abort() of an operation that the module
        // cleanup canceled cannot start new asynchronous work (see checkModuleCleanupNewWork(), qore#7027)
        ModuleCleanupAsyncCallbackHelper canceled_work(async_io_module_cleanup_canceled(pinfo.sandbox_ctx));
        callAbort(pinfo.spop_obj, xsink);
        // a child that the abort() forked does not touch the controller's state, whose locks can be held by threads
        // that do not exist in it (see forked(), qore#7224): the operation belongs to the parent
        if (forked()) {
            pinfo.abort_called = true;
            pinfo.completion_delivered = true;
            return;
        }
        // the streams that the abort ended are told, as after a poll step: a listener of a stream (a WebSocket or
        // server-sent events over HTTP/2 or HTTP/3) learns that its connection is gone at once, not at its next
        // heartbeat; no further step runs for a canceled operation (qoretechnologies/qore#7241)
        if (pinfo.spop_base && pinfo.spop_obj) {
            dispatchStreamNotifications(pinfo.spop_base, pinfo.spop_obj, pinfo.owner, pinfo.sandbox_ctx,
                pinfo.app_pgm_id);
        }
    }

    bool handled = pinfo.spop_base ? pinfo.spop_base->handleCompletion(true, nullptr, xsink) : false;
    bool deliver_result = pinfo.queue || pinfo.has_qore_on_complete || !handled;

    // the last state event precedes the result
    deliverStateEnd(pinfo);

    // Build result hash
    QoreHashNode* result = deliver_result ? buildResultHash(pinfo, true, cancel_ex, xsink) : nullptr;

    if (async_abort) {
        ensureCallDispatcher();
        // the result is delivered by the worker after abort() has returned; see AbortThenDeliverTask
        AsyncIoNativeTask* after_abort = deliver_result
            ? new AbortThenDeliverTask(this, makeDeferredDelivery(std::string(), pinfo, result, std::move(op_ex)))
            : nullptr;
        pinfo.spop_obj->ref();
        call_dispatcher.load(std::memory_order_acquire)->dispatchAbortAsync(pinfo.spop_obj,
            pinfo.owner, pinfo.sandbox_ctx, after_abort, pinfo.has_qore_on_complete && result, pinfo.app_pgm_id);
    } else if (inline_on_complete && pinfo.has_qore_on_complete && pinfo.spop_obj && result) {
        if (pinfo.queue) {
            pinfo.queue->push(xsink, pinfo.queue_obj, result->hashRefSelf());
        }
        if (pinfo.spop_obj->isCurrent()) {
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
            // the exception of the callback is reported, as a worker reports it; it does not end the cancellation
            ExceptionSink on_complete_xsink;
            // an inline completion is a cancellation without an exception of the operation's own (qore#9181)
            assert(!op_ex);
            QoreHashNode* op_result = async_io_result_for_op(result, op_ex, &on_complete_xsink);
            if (op_result) {
                args->push(op_result, xsink);
                ValueHolder rv(pinfo.spop_obj->evalMethod("onComplete", *args, &on_complete_xsink),
                    &on_complete_xsink);
            }
            if (on_complete_xsink) {
                if (qore_es_private::isDeletedObjectExceptionOnly(&on_complete_xsink, pinfo.spop_obj)
                        && !pinfo.spop_obj->isCurrent()) {
                    on_complete_xsink.clear();
                } else {
                    reportInlineOnCompleteException(pinfo, on_complete_xsink);
                }
            }
        } else {
            result->deref(xsink);
        }
    } else if (deliver_result) {
        // Deliver result — dispatches onComplete to worker thread if overridden
        if (pinfo.spop_obj) {
            pinfo.spop_obj->ref();
        }
        deliverResult(pinfo.queue, pinfo.queue_obj, pinfo.spop_obj, pinfo.has_qore_on_complete, result, xsink,
            pinfo.owner, pinfo.sandbox_ctx, pinfo.sync_release.get(), pinfo.app_pgm_id, std::move(op_ex));
    }
    // one that was not handed to a delivery above (see AsyncIoHeldException)
    releaseHeldException(op_ex, pinfo.sandbox_ctx, xsink);
    // A terminal completion has now been committed for this op; the
    // cleanup() backstop must not synthesize a duplicate.
    pinfo.completion_delivered = true;
}

AsyncIoControllerPriv::DeferredDelivery AsyncIoControllerPriv::makeDeferredDelivery(const std::string& key,
        PollInfo& pinfo, QoreHashNode* result, AsyncIoExceptionRef op_ex) {
    DeferredDelivery dd;
    dd.key = key;
    dd.app_pgm_id = pinfo.app_pgm_id;
    dd.queue = pinfo.queue;
    if (dd.queue) {
        dd.queue->ref();
    }
    dd.queue_obj = pinfo.queue_obj;
    if (dd.queue_obj) {
        dd.queue_obj->ref();
    }
    dd.spop_obj = pinfo.spop_obj;
    if (dd.spop_obj) {
        dd.spop_obj->ref();
    }
    dd.has_on_complete = pinfo.has_qore_on_complete;
    dd.result = result;
    dd.owner = pinfo.owner;
    dd.sandbox_ctx = pinfo.sandbox_ctx;
    dd.sync_release = pinfo.sync_release;
    dd.op_ex = std::move(op_ex);
    return dd;
}

void AsyncIoControllerPriv::deliverDeferred(DeferredDelivery& dd, ExceptionSink* xsink) {
    ASYNC_IO_TRACE("deliverResult key='%s' onComplete=%d\n",
        dd.key.c_str(), (int)dd.has_on_complete);
    // taken before the context is moved
    const AsyncIoSandboxContext dd_ctx = dd.queue_obj ? dd.sandbox_ctx : AsyncIoSandboxContext();
    deliverResult(dd.queue, dd.queue_obj, dd.spop_obj, dd.has_on_complete, dd.result, xsink, dd.owner,
        std::move(dd.sandbox_ctx), dd.sync_release.get(), dd.app_pgm_id, std::move(dd.op_ex));
    dd.spop_obj = nullptr;
    dd.result = nullptr;
    if (dd.queue) {
        dd.queue->deref(xsink);
        dd.queue = nullptr;
    }
    if (dd.queue_obj) {
        // the last reference to the Queue's object can be this one; see releaseOffIoThread()
        AsyncIoDeferredRelease refs;
        refs.queue_obj = dd.queue_obj;
        refs.setContext(dd_ctx);
        dd.queue_obj = nullptr;
        releaseOffIoThread(refs, xsink, dd.sync_release.get());
    }
    dd.sync_release.reset();
}

AsyncIoControllerPriv::AbortThenDeliverTask::AbortThenDeliverTask(AsyncIoControllerPriv* ctrl,
        DeferredDelivery&& dd) : ctrl(ctrl), dd(std::move(dd)) {
}

AsyncIoControllerPriv::AbortThenDeliverTask::~AbortThenDeliverTask() {
    // run() or discard() is always called before the task is deleted
    assert(delivered);
}

void AsyncIoControllerPriv::AbortThenDeliverTask::deliver(bool call_on_complete, ExceptionSink* xsink) {
    if (delivered) {
        return;
    }
    delivered = true;
    // as in deliverResult(): a result that could not be built is neither passed to onComplete() nor pushed to the
    // result queue of an operation with onComplete()
    if (dd.has_on_complete && dd.spop_obj && !dd.result && dd.spop_obj->isCurrent()) {
        ctrl->log(QORE_LOG_LEVEL_ERROR, "AbortThenDeliverTask: no result could be built for %s; skipping its "
            "delivery and onComplete dispatch", dd.spop_obj->getClassName());
    }
    bool on_complete = dd.has_on_complete && dd.spop_obj && dd.result;
    bool op_current = on_complete && dd.spop_obj->isCurrent();
    bool will_call_on_complete = op_current && call_on_complete;
    if (dd.queue && (on_complete || !dd.has_on_complete || !dd.spop_obj)) {
        // Keep the pre-existing release order on discard (call_on_complete == false); hand the operation's
        // reference to deliverResult() only when onComplete() is absent or dropped because the op is deleted.
        bool keep_for_later = on_complete && (!call_on_complete || op_current);
        QoreHashNode* queue_result = keep_for_later ? dd.result->hashRefSelf() : dd.result;
        QoreObject* spop_obj = keep_for_later ? nullptr : dd.spop_obj;
        if (!keep_for_later) {
            dd.result = nullptr;
            dd.spop_obj = nullptr;
        }
        ctrl->deliverResult(dd.queue, dd.queue_obj, spop_obj, false, queue_result, xsink, dd.owner, dd.sandbox_ctx,
            dd.sync_release.get(), dd.app_pgm_id);
    }
    if (will_call_on_complete) {
#ifdef DEBUG
        if (qore_dbg_callback_before_call_hold_armed.load(std::memory_order_relaxed)) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::OnCompleteBeforeCall, dd.spop_obj);
        }
#endif
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        // the exception of the result as the code of the operation's object sees it, converted here, on the worker
        // that runs that code (qore#9181)
        // (a result that cannot be copied for it is not passed to onComplete(): the error is the delivery's, and the
        // remaining references are released below)
        QoreHashNode* op_result = async_io_result_for_op(dd.result, dd.op_ex, xsink);
        dd.result = nullptr;
        if (op_result) {
            args->push(op_result, xsink);
            ValueHolder rv(dd.spop_obj->evalMethod("onComplete", *args, xsink), xsink);
        }
        // a child that onComplete() forked does not release the parent's operation (qore#7579)
        if (ctrl->forked()) {
            return;
        }
    }
    // the remaining references; the last ones to the operation and everything it holds can be these (see
    // releaseOffIoThread())
    AsyncIoDeferredRelease refs;
    refs.spop_obj = dd.spop_obj;
    refs.other = dd.result;
    refs.queue = dd.queue;
    refs.queue_obj = dd.queue_obj;
    // the exception kept for onComplete(), used or not (qore#9181)
    refs.op_ex = std::move(dd.op_ex);
    refs.setContext(dd.sandbox_ctx);
    dd.spop_obj = nullptr;
    dd.result = nullptr;
    dd.queue = nullptr;
    dd.queue_obj = nullptr;
    ctrl->releaseOffIoThread(refs, xsink, dd.sync_release.get());
    dd.sync_release.reset();
}

#ifdef DEBUG
void AsyncIoControllerPriv::dbgSetOwnerShuttingDown(const std::string& owner, bool mark) {
    ensureCallDispatcher();
    // as in flushCallbacksByOwner(): the dispatcher's lock is not taken with the controller's held
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (!cd) {
        return;
    }
    if (mark) {
        cd->markOwnerShuttingDown(owner);
    } else {
        cd->clearOwnerShuttingDown(owner);
    }
}

void AsyncIoControllerPriv::dbgHoldCallbackFlush(bool hold) {
    ensureCallDispatcher();
    // as in flushCallbacks(): the dispatcher's lock is not taken with the controller's held
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    if (cd) {
        cd->dbgHoldCallbackFlush(hold);
    }
}

bool AsyncIoControllerPriv::dbgWaitCallbackFlushHeld(int timeout_ms) {
    ensureCallDispatcher();
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    return cd ? cd->dbgWaitCallbackFlushHeld(timeout_ms) : false;
}

bool AsyncIoControllerPriv::dbgWaitFlushBlocked(int timeout_ms, int count) {
    ensureCallDispatcher();
    // as in flushCallbacks(): the dispatcher's lock is not taken with the controller's held
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    return cd ? cd->dbgWaitIdleWaiter(timeout_ms, count) : false;
}

void AsyncIoControllerPriv::dbgHoldBeforeCommands(IoThreadContext& t) {
    AutoLocker al(m);
    if (!t.dbg_hold_commands) {
        return;
    }
    t.dbg_commands_held = true;
    t.dbg_cond.broadcast();
    while (t.dbg_hold_commands) {
        if (!t.dbg_actions.empty()) {
            std::function<void()> action = std::move(t.dbg_actions.front());
            t.dbg_actions.pop_front();
            {
                // the action takes the controller's lock itself, as code on the I/O thread does
                AutoUnlocker aul(m);
                action();
            }
            continue;
        }
        t.dbg_cond.wait(m);
    }
    // actions not run are ended: their waiters see that they did not run
    t.dbg_actions.clear();
    t.dbg_commands_held = false;
    t.dbg_cond.broadcast();
}

void AsyncIoControllerPriv::dbgHoldIoCommands(bool hold) {
    AutoLocker al(m);
    for (auto& tp : io_threads) {
        tp->dbg_hold_commands = hold;
        tp->dbg_cond.broadcast();
        // a thread that waits in its event loop is woken, to be held before its command queue
        if (hold && tp->notifier && readsCommands(*tp)) {
            tp->notifier->notify();
        }
    }
}

bool AsyncIoControllerPriv::dbgWaitIoCommandsHeld(int timeout_ms, bool all) {
    AutoLocker al(m);
    if (io_threads.empty()) {
        return false;
    }
    if (!all) {
        IoThreadContext& t = *io_threads[0];
        while (!t.dbg_commands_held) {
            if (!t.dbg_hold_commands || t.dbg_cond.wait(m, timeout_ms) == ETIMEDOUT) {
                return t.dbg_commands_held;
            }
        }
        return true;
    }
    // one deadline for all of them (qore#8962)
    const int64 deadline_us = get_epoch_us() + static_cast<int64>(timeout_ms) * 1000;
    for (auto& tp : io_threads) {
        IoThreadContext& t = *tp;
        while (t.tid && !t.dbg_commands_held) {
            int64 remaining_us = deadline_us - get_epoch_us();
            if (!t.dbg_hold_commands || remaining_us <= 0) {
                return false;
            }
            t.dbg_cond.wait(m, static_cast<int>((remaining_us + 999) / 1000));
        }
    }
    return true;
}

int AsyncIoControllerPriv::dbgRunOnHeldIoThread(std::function<void(ExceptionSink*)> action, int timeout_ms,
        ExceptionSink* xsink) {
    struct State {
        bool done = false;
        ExceptionSink xsink;
    };
    std::shared_ptr<State> state = std::make_shared<State>();
    AutoLocker al(m);
    if (io_threads.empty() || !io_threads[0]->dbg_commands_held) {
        xsink->raiseException("DBG-ERROR", "the I/O thread is not held (dbg_async_io_hold_io_commands())");
        return -1;
    }
    IoThreadContext& t = *io_threads[0];
    t.dbg_actions.push_back([state, action, this]() {
        ExceptionSink action_xsink;
        action(&action_xsink);
        AutoLocker al(m);
        state->xsink.assimilate(action_xsink);
        state->done = true;
        io_threads[0]->dbg_cond.broadcast();
    });
    t.dbg_cond.broadcast();
    while (!state->done) {
        if (!t.dbg_commands_held) {
            xsink->raiseException("DBG-ERROR", "the I/O thread was released before the action ran");
            return -1;
        }
        if (t.dbg_cond.wait(m, timeout_ms) == ETIMEDOUT && !state->done) {
            xsink->raiseException("DBG-ERROR", "the action on the held I/O thread did not complete in %d ms",
                timeout_ms);
            return -1;
        }
    }
    if (state->xsink) {
        xsink->assimilate(state->xsink);
        return -1;
    }
    return 0;
}

//! the restriction of code on the I/O thread that runs for the given application (-1 none, 0 trusted code)
static AioAppRestriction dbg_io_thread_restriction(int64 app_id) {
    AioAppRestriction r;
    if (app_id) {
        r.restricted = true;
        r.app_id = app_id < 0 ? QORE_NO_PROGRAM_ID : static_cast<qore_program_id_t>(app_id);
    }
    return r;
}

int AsyncIoControllerPriv::dbgCancelOwnerOnIoThread(const std::string& owner, int64 app_id, int timeout_ms,
        ExceptionSink* xsink) {
    // shared with the action, which can outlive a wait that timed out
    std::shared_ptr<int> count = std::make_shared<int>(0);
    AioAppRestriction r = dbg_io_thread_restriction(app_id);
    if (dbgRunOnHeldIoThread([this, owner, r, count](ExceptionSink* axsink) {
            // fails closed for no application, as cancelByOwner() does
            if (r.restricted && r.app_id == QORE_NO_PROGRAM_ID) {
                return;
            }
            *count = cancelByOwnerIntern(owner, r, axsink);
        }, timeout_ms, xsink)) {
        return -1;
    }
    return *count;
}

int AsyncIoControllerPriv::dbgQueueCancelOwner(const std::string& owner, int64 app_id, ExceptionSink* xsink) {
    AioAppRestriction r = dbg_io_thread_restriction(app_id);
    AutoLocker al(m);
    if (io_threads.empty() || !io_threads[0]->dbg_commands_held) {
        xsink->raiseException("DBG-ERROR", "the I/O thread is not held (dbg_async_io_hold_io_commands())");
        return -1;
    }
    IoThreadContext& tp = *io_threads[0];
    // as cancelByOwner() on an I/O thread queues it for another I/O thread, but not waited for
    Command cmd;
    cmd.cmd = IoCommand::CancelOwner;
    cmd.owner = owner;
    cmd.restrict_app = r;
    ++submit_seq;
    cmd.seq_at_push = ++tp.submit_seq;
    tp.cmdq.push(std::move(cmd));
    tp.notifier->notify();
    return 0;
}

int64 AsyncIoControllerPriv::dbgTimerAdderGen(int64_t id) {
    AutoLocker al(m);
    auto it = timer_info_map.find(id);
    return it == timer_info_map.end() ? -1 : static_cast<int64>(it->second.adder_gen);
}

bool AsyncIoControllerPriv::dbgWaitOwnerFlushBlocked(int timeout_ms) {
    ensureCallDispatcher();
    // as in flushCallbacksByOwner(): the dispatcher's lock is not taken with the controller's held
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    return cd ? cd->dbgWaitOwnerIdleWaiter(timeout_ms) : false;
}

bool AsyncIoControllerPriv::dbgWaitOnCompleteQueued(int64_t count, int timeout_ms) {
    ensureCallDispatcher();
    // as in flushCallbacks(): the dispatcher's lock is not taken with the controller's held
    QoreCallDispatcher* cd;
    {
        AutoLocker al(m);
        cd = call_dispatcher;
    }
    return cd ? cd->dbgWaitOnCompleteQueued(count, timeout_ms) : false;
}
#endif

void AsyncIoControllerPriv::deliverBackstopCompletionIfUndelivered(PollInfo& pinfo,
        ExceptionSink* xsink) {
    // Deliver-exactly-once invariant backstop.  Only acts when this op owns a
    // result queue and no terminal completion was ever committed (a lost
    // completion: e.g. a Phase-3 / ContinuePollResult cache-miss after a
    // concurrent cancel, or a drop path).  Without this, a waiting
    // Queue::get() (which intentionally has no queue-level timeout) blocks
    // forever.  No controller mutex may be held here.
    if (!pinfo.queue || pinfo.completion_delivered) {
        return;
    }
    // Mark first so a throw below cannot cause re-entry / a delivery loop.
    pinfo.completion_delivered = true;

    log(QORE_LOG_LEVEL_ERROR, "AsyncIoController: synthesizing canceled completion for "
        "op (owner: '%s') torn down with an undelivered result — a completion was lost; "
        "freeing the waiter", pinfo.owner.c_str());

    // Build a canceled result (goal not reached → waiter treats as failure,
    // identical to a real cancel).  Guarantee a non-null hash so deliverResult
    // always pushes to the queue (its onComplete+null-result branch would skip
    // the queue push).
    QoreHashNode* result = buildResultHash(pinfo, true, nullptr, xsink);
    if (!result) {
        if (xsink && *xsink) {
            xsink->clear();
        }
        ExceptionSink fallback_xsink;
        result = new QoreHashNode(hashdeclSocketPollResultInfo, &fallback_xsink);
        if (fallback_xsink) {
            // Last resort: push a bare hash directly so the waiter unblocks.
            fallback_xsink.clear();
            pinfo.queue->push(xsink, pinfo.queue_obj, new QoreHashNode(autoTypeInfo));
            return;
        }
        result->setKeyValue("canceled", true, xsink);
    }

    // deliverResult consumes one spop_obj ref (cleanup() still owns/derefs the
    // pinfo's own ref afterward), so hand it a fresh ref — mirrors
    // doCancelIntern().
    if (pinfo.spop_obj) {
        pinfo.spop_obj->ref();
    }
    deliverResult(pinfo.queue, pinfo.queue_obj, pinfo.spop_obj, pinfo.has_qore_on_complete, result, xsink,
        pinfo.owner, pinfo.sandbox_ctx, pinfo.sync_release.get(), pinfo.app_pgm_id);
}

qore_socket_private* AsyncIoControllerPriv::getNativePollSocket(AbstractPollableIoObjectBase* pollable) {
    if (auto* so = dynamic_cast<QoreSocketObject*>(pollable)) {
        return qore_socket_private::get(*so->priv->socket);
    }
    if (auto* wrapper = dynamic_cast<AsyncIoRoutedPollable*>(pollable)) {
        return wrapper->getPollSocket();
    }
    return nullptr;
}

namespace {
//! Holds a reference to the pollable private data of an object that an operation waits for
/** The reference can be the last one, if another thread deletes the object: it is released for the operation's
    submitter, and not on the I/O thread (see AsyncIoControllerPriv::releasePollable())
*/
class AsyncIoPollableHolder {
public:
    //! The object is looked up without raising an exception if it has been deleted
    AsyncIoPollableHolder(QoreObject* obj, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink)
            : sock(static_cast<AbstractPollableIoObjectBase*>(
                obj->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE))), ctx(ctx), xsink(xsink) {
    }

    ~AsyncIoPollableHolder() {
        if (sock) {
            AsyncIoControllerPriv::releasePollable(sock, xsink, &ctx);
        }
    }

    AsyncIoPollableHolder(const AsyncIoPollableHolder&) = delete;
    AsyncIoPollableHolder& operator=(const AsyncIoPollableHolder&) = delete;

    AbstractPollableIoObjectBase* operator*() const {
        return sock;
    }

private:
    AbstractPollableIoObjectBase* sock;
    const AsyncIoSandboxContext& ctx;
    ExceptionSink* xsink;
};
}

int AsyncIoControllerPriv::holdOpenSocketWake(IoThreadContext& t, uint64_t op_id, int ev_flags, QoreObject* socket,
        const std::string& sock_hash, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    // a wake runs once, and the one of the last registration can have run already
    t.open_socket_holds.erase(op_id);
    if (ev_flags) {
        // the hold of the registered descriptor has the wake (see addSocketFd())
        return 0;
    }
    AsyncIoPollableHolder pollable(socket, ctx, xsink);
    qore_socket_private* priv = getNativePollSocket(*pollable);
    if (!priv || (priv->sock == QORE_INVALID_SOCKET && t.generation_holds.count(op_id))) {
        return 0;
    }
    try {
        // also if the descriptor is registered for another operation, whose registration can end before this wait
        if (std::shared_ptr<void> hold = priv->holdGenerationWake(makeCloseWake(t, sock_hash), true)) {
            t.open_socket_holds.emplace(op_id, std::move(hold));
        } else {
            // the socket was closed after the step: the operation runs again and sees the close
            t.wake_socket_hashes.insert(sock_hash);
        }
    } catch (const std::bad_alloc&) {
        return -1;
    }
    return 0;
}

AsyncIoControllerPriv::WaitRegistration AsyncIoControllerPriv::updateEventLoopRegistration(IoThreadContext& t,
        uint64_t op_id, QoreObject* socket, const std::string& sock_hash, int events, bool force_fd_reregister,
        const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    // Convert SOCK_POLLIN/SOCK_POLLOUT to QORE_EV_READ/QORE_EV_WRITE
    int ev_flags = 0;
    if (events & SOCK_POLLIN) {
        ev_flags |= QORE_EV_READ;
    }
    if (events & SOCK_POLLOUT) {
        ev_flags |= QORE_EV_WRITE;
    }

    // Track per-key events
    t.key_events[op_id] = ev_flags;

    updateEventLoopRegistrationIntern(t, op_id, ev_flags, socket, sock_hash, force_fd_reregister, ctx, xsink);

    // While resolving, the operation waits only on the resolver. Its socket has no descriptor
    // to carry the usual close wake. Subscribe to the socket itself for the duration of this wait.
    if (!ev_flags && !t.registered_fds.count(sock_hash)) {
        if (!t.generation_holds.count(op_id)) {
            AsyncIoPollableHolder pollable(socket, ctx, xsink);
            qore_socket_private* priv = getNativePollSocket(*pollable);
            if (priv && priv->sock == QORE_INVALID_SOCKET) {
                try {
#ifdef DEBUG
                    using WakeAllocation = qore_socket_private::WakeAllocation;
                    priv->dbgCheckWakeAllocation(WakeAllocation::Callback);
#endif
                    if (auto hold = priv->holdGenerationWake(makeCloseWake(t, sock_hash))) {
#ifdef DEBUG
                        priv->dbgCheckWakeAllocation(WakeAllocation::OperationMap);
#endif
                        t.generation_holds.emplace(op_id, std::move(hold));
                    }
#ifdef DEBUG
                    priv->dbgCheckWakeAllocation(WakeAllocation::Recheck);
#endif
                    // A close between the poll step and registration must also be observed.
                    t.wake_socket_hashes.insert(sock_hash);
                } catch (const std::bad_alloc&) {
                    // Unregistering the operation also drops any hold published before the failed insertion.
                    return WaitRegistration::NoMemory;
                }
            }
        }
    } else {
        t.generation_holds.erase(op_id);
    }

    if (holdOpenSocketWake(t, op_id, ev_flags, socket, sock_hash, ctx, xsink)) {
        return WaitRegistration::NoMemory;
    }

    // the descriptor of an object whose operations wait for its events is registered, unless the object has none
    if (!computeEventUnion(t, sock_hash) || t.registered_fds.count(sock_hash)) {
        return WaitRegistration::Registered;
    }
    AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
        socket->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
    if (!s) {
        // an object deleted after its lookup above: no event comes for it, as its descriptor was not registered, and
        // its operations run again, and are ended for it (see makeSocketWaitGenerationException(), qore#8092)
        t.recordWake(sock_hash);
        return WaitRegistration::Registered;
    }
    int fd = s->getPollableDescriptor();
    releasePollable(s, xsink, &ctx);
    if (fd >= 0) {
        // the hold of the descriptor failed: the object was closed or its descriptor replaced after it was read, and
        // its operations run again (see addSocketFd())
        return WaitRegistration::Registered;
    }
    // the object was closed before its descriptor could be registered, by a thread that closed it without the
    // controller (a module's object closed by its own API, for example), so no event can come for it, and the
    // operations waiting for it would wait until their timeout: they run again and see the close
    ASYNC_IO_TRACE("updateEventLoop[%d]: op=%llu sock='%s' has no descriptor\n", t.thread_idx,
        (unsigned long long)op_id, sock_hash.c_str());
    t.recordWake(sock_hash);
    return ev_flags ? WaitRegistration::Descriptorless : WaitRegistration::Registered;
}

bool AsyncIoControllerPriv::finishWaitRegistration(IoThreadContext& t, OpCache::node_t& node,
        WaitRegistration outcome, ExceptionSink* xsink) {
    if (outcome != WaitRegistration::NoMemory) {
        auto& waits = node.second.descriptorless_waits;
        waits = outcome == WaitRegistration::Descriptorless ? waits + 1 : 0;
        return true;
    }

    // Take the operation out of the cache before aborting it, as abort can call back into the controller.
    std::string key = node.first;
    PollInfo pinfo = retireOp(t, t.cache.find(key), xsink);
    ExceptionSink failure;
    failure.raiseException("OUT-OF-MEMORY", "could not register a socket close notification for the pending operation");
    // delivered to the receivers of the operation's submitter, for which it is converted (see AsyncIoReceiverView),
    // and to the onComplete() of its object, which converts it where it runs (qore#9181)
    QoreException* failure_ex = qore_exception_sink_ops(failure).getException();
    AsyncIoExceptionRef op_ex;
    ReferenceHolder<QoreHashNode> ex(async_io_step_exception(*failure_ex, pinfo.receiver_view,
        pinfo.has_qore_on_complete, pinfo.spop_obj ? pinfo.spop_obj->getProgram() : nullptr, pinfo.sandbox_ctx, op_ex),
        xsink);
    failure.clear();
    doCancelIntern(pinfo, xsink, *ex, false, std::move(op_ex));
    pinfo.cleanup(xsink);
    AutoLocker al(m);
    signalCancelLocked(key);
    return false;
}

QoreHashNode* AsyncIoControllerPriv::makeDescriptorlessWaitException(PollInfo& pinfo, ExceptionSink* xsink) {
    QoreValue v = pinfo.poll_info ? pinfo.poll_info->getKeyValue("socket") : QoreValue();
    const QoreObject* obj = v.getType() == NT_OBJECT ? v.get<const QoreObject>() : nullptr;
    ReferenceHolder<QoreHashNode> ex(new QoreHashNode(hashdeclExceptionInfo, xsink), xsink);
    if (!*xsink) {
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);
        desc->sprintf("the %s object that the operation waits for was closed before Socket async I/O could wait for "
            "it, and the operation waited for it again after the close", obj ? obj->getClassName() : "I/O");
        ex->setKeyValue("err", new QoreStringNode("SOCKET-CLOSED"), xsink);
        ex->setKeyValue("desc", desc.release(), xsink);
        ex->setKeyValue("type", new QoreStringNode("User"), xsink);
    }
    return *xsink ? nullptr : ex.release();
}

QoreHashNode* AsyncIoControllerPriv::makeOperationTimeoutException(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> ex(new QoreHashNode(hashdeclExceptionInfo, xsink), xsink);
    if (!*xsink) {
        ex->setKeyValue("err", new QoreStringNode("SOCKET-TIMEOUT"), xsink);
        ex->setKeyValue("desc", new QoreStringNode("socket operation timed out"), xsink);
        ex->setKeyValue("type", new QoreStringNode("User"), xsink);
    }
    return *xsink ? nullptr : ex.release();
}

void AsyncIoControllerPriv::updateEventLoopRegistrationIntern(IoThreadContext& t, uint64_t op_id, int ev_flags,
        QoreObject* socket, const std::string& sock_hash, bool force_fd_reregister, const AsyncIoSandboxContext& ctx,
        ExceptionSink* xsink) {
    // Get previous socket for this key
    auto prev_it = t.registered_sockets.find(op_id);
    QoreObject* prev_sock = prev_it != t.registered_sockets.end() ? prev_it->second : nullptr;
    // the hash it is registered under; see IoThreadContext::registered_hashes
    std::string prev_sock_hash;
    if (prev_sock) {
        auto hash_it = t.registered_hashes.find(op_id);
        if (hash_it != t.registered_hashes.end()) {
            prev_sock_hash = hash_it->second;
        }
    }

    ASYNC_IO_TRACE("updateEventLoop op=%llu sock='%s' ev_flags=%d prev_sock=%p\n",
        (unsigned long long)op_id, sock_hash.c_str(), ev_flags, (void*)prev_sock);

    if (prev_sock && prev_sock_hash == sock_hash) {
        // Same socket object - check if underlying fd changed (e.g., reconnection to
        // a different host during multi-step poll operations like OAuth2 token refresh)
        bool fd_changed = false;
        int union_events = computeEventUnion(t, sock_hash);
        // looked up without raising: another thread can delete the object after the caller's lookup; its operations
        // are then woken (see updateEventLoopRegistration() and applyEventUnion(), qore#8092)
        AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
            socket->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
        if (s) {
            // a registered descriptor is held open (see addSocketFd()), so its registration is changed on the
            // object's own descriptor, even if another thread closes the object meanwhile
            int curr_fd = s->getPollableDescriptor();
            ASYNC_IO_TRACE("updateEventLoop op=%llu same_sock fd=%d\n", (unsigned long long)op_id, curr_fd);
            auto fd_it = t.registered_fds.find(sock_hash);
            if (curr_fd < 0 || !union_events) {
                if (fd_it != t.registered_fds.end()) {
                    releaseFdIfOwner(t, fd_it->second, sock_hash, xsink);
                    eraseRegisteredFd(t, sock_hash);
                    fd_changed = true;
                }
                t.registered_events[sock_hash] = union_events;
            } else if (fd_it == t.registered_fds.end()) {
                addSocketFd(t, s, socket, sock_hash, curr_fd, union_events, xsink);
                t.registered_events[sock_hash] = union_events;
                fd_changed = true;
            } else if (fd_it->second != curr_fd) {
                fd_changed = true;
                printd(2, "AsyncIoControllerPriv::updateEventLoopRegistration() "
                    "fd changed for socket '%s': %d -> %d\n",
                    sock_hash.c_str(), fd_it->second, curr_fd);
                // Release the old fd from the event loop; it is held open until it has been removed, so its number
                // cannot belong to another connection meanwhile (e.g., after migrateConnection() replaced it)
                releaseFdIfOwner(t, fd_it->second, sock_hash, xsink);
                eraseRegisteredFd(t, sock_hash);
                // Add new fd to EventLoop
                addSocketFd(t, s, socket, sock_hash, curr_fd, union_events, xsink);
                t.registered_events[sock_hash] = union_events;
            } else if (force_fd_reregister && union_events) {
                // The fd number can be reused after close(), especially in
                // Happy Eyeballs fallback.  epoll/kqueue may have dropped the
                // old registration even though the integer fd is unchanged.
                t.loop->addRegistration(curr_fd, regKey(t, sock_hash), union_events, socket, xsink);
                t.registered_events[sock_hash] = union_events;
                fd_changed = true;
            }
            // an operation that waits again for its object, which is a regular file (a File), has consumed its
            // readiness, for example by reading from it: the file is reported ready again (see
            // QoreEventLoop::always_ready_count); an extra descriptor is not, as an operation waits for one again
            // without reading it while it waits for its object
            if (curr_fd >= 0 && union_events) {
                t.loop->rearmAlwaysReady(curr_fd);
            }
            releasePollable(s, xsink, &ctx);
        }
        if (!fd_changed) {
            applyEventUnion(t, socket, sock_hash, ctx, xsink);
        }
        return;
    }

    // Different socket (or new registration)
    if (prev_sock) {
        t.generation_holds.erase(op_id);
        t.open_socket_holds.erase(op_id);
        // Remove key from previous socket's reverse index
        auto sit = t.sock_hash_to_ops.find(prev_sock_hash);
        if (sit != t.sock_hash_to_ops.end()) {
            sit->second.erase(op_id);
            if (sit->second.empty()) {
                t.sock_hash_to_ops.erase(sit);
            }
        }

        // Decrement refcount for previous socket
        auto rit = t.socket_refcounts.find(prev_sock_hash);
        if (rit != t.socket_refcounts.end()) {
            if (rit->second <= 1) {
                // Last reference - remove from EventLoop using the registered
                // fd, guarded against fd-recycling via releaseFdIfOwner().
                auto fd_it = t.registered_fds.find(prev_sock_hash);
                if (fd_it != t.registered_fds.end()) {
                    releaseFdIfOwner(t, fd_it->second, prev_sock_hash, xsink);
                } else {
                    // a deleted object has no descriptor to release (qore#8092)
                    AbstractPollableIoObjectBase* ps = static_cast<AbstractPollableIoObjectBase*>(
                        prev_sock->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
                    if (ps) {
                        int pfd = ps->getPollableDescriptor();
                        if (pfd >= 0) {
                            releaseFdIfOwner(t, pfd, prev_sock_hash, xsink);
                        }
                        releasePollable(ps, xsink, &ctx);
                    }
                }
                t.registered_events.erase(prev_sock_hash);
                eraseRegisteredFd(t, prev_sock_hash);
                t.socket_refcounts.erase(rit);
                clearSocketRouteIfOwner(prev_sock_hash, prev_sock, t.thread_idx);
            } else {
                rit->second--;
                applyEventUnion(t, prev_sock, prev_sock_hash, ctx, xsink);
            }
        }

        // the operation has given up the poll info that it waited with: this can be the last reference
        releaseObject(prev_sock, ctx, xsink);
    }

    // Add key to new socket's reverse index
    t.sock_hash_to_ops[sock_hash].insert(op_id);
    socket->ref();
    t.registered_sockets[op_id] = socket;
    t.registered_hashes[op_id] = sock_hash;

    // Increment refcount for new socket
    auto rit = t.socket_refcounts.find(sock_hash);
    if (rit == t.socket_refcounts.end() || rit->second == 0) {
        // First registration
        int union_events = computeEventUnion(t, sock_hash);
        // looked up without raising: another thread can delete the object after the caller's lookup; its operations
        // are then woken (see updateEventLoopRegistration(), qore#8092)
        AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
            socket->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
        if (s) {
            int fd = s->getPollableDescriptor();
            ASYNC_IO_TRACE("updateEventLoop NEW op=%llu sock='%s' fd=%d events=%d\n",
                (unsigned long long)op_id, sock_hash.c_str(), fd, union_events);
            if (fd >= 0 && union_events) {
                // the descriptor is held open while it is registered; see addSocketFd()
                addSocketFd(t, s, socket, sock_hash, fd, union_events, xsink);
            }
            releasePollable(s, xsink, &ctx);
        } else {
            ASYNC_IO_TRACE("updateEventLoop NEW op=%llu sock='%s' NO_FD (not pollable)\n",
                (unsigned long long)op_id, sock_hash.c_str());
        }
        t.socket_refcounts[sock_hash] = 1;
        t.registered_events[sock_hash] = union_events;
        // Register socket→thread and obj→sock_hash mappings for wakeSocket routing
        publishSocketRoute(sock_hash, socket, t.thread_idx, false);
    } else {
        t.socket_refcounts[sock_hash]++;
        applyEventUnion(t, socket, sock_hash, ctx, xsink);
        // another operation waits for the object already: if it is a regular file, its readiness can have been
        // reported to that operation only, and the new one is reported it too (see rearmIfAlwaysReady())
        if (ev_flags) {
            rearmIfAlwaysReady(t, sock_hash);
        }
    }
}

void AsyncIoControllerPriv::unregisterFromEventLoop(IoThreadContext& t, uint64_t op_id,
        const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    t.generation_holds.erase(op_id);
    t.open_socket_holds.erase(op_id);
    t.key_events.erase(op_id);

    auto prev_it = t.registered_sockets.find(op_id);
    if (prev_it == t.registered_sockets.end()) {
        return;
    }

    QoreObject* prev_sock = prev_it->second;
    // the hash it is registered under: a deleted object cannot be asked, and its registration must go all the same
    std::string prev_sock_hash;
    auto hash_it = t.registered_hashes.find(op_id);
    if (hash_it != t.registered_hashes.end()) {
        prev_sock_hash = std::move(hash_it->second);
        t.registered_hashes.erase(hash_it);
    }

    t.registered_sockets.erase(prev_it);

    if (!prev_sock_hash.empty()) {
        // Remove key from reverse index
        auto sit = t.sock_hash_to_ops.find(prev_sock_hash);
        if (sit != t.sock_hash_to_ops.end()) {
            sit->second.erase(op_id);
            if (sit->second.empty()) {
                t.sock_hash_to_ops.erase(sit);
            }
        }

        // Decrement refcount
        auto rit = t.socket_refcounts.find(prev_sock_hash);
        if (rit != t.socket_refcounts.end()) {
            if (rit->second <= 1) {
                // Last reference - remove the socket's own registration of the
                // registered fd with releaseFdIfOwner(): when a socket is closed
                // its fd is released and may be recycled by a new socket that has
                // since registered with the controller, whose registration has
                // another key and must stay — removing the descriptor itself
                // deregistered the new socket, which caused
                // HttpServerHttp3Migration.qtest to hang on macOS when the
                // streaming-test client fd was recycled by the upload-test
                // client's post-migration fd.
                auto fd_it = t.registered_fds.find(prev_sock_hash);
                if (fd_it != t.registered_fds.end()) {
                    releaseFdIfOwner(t, fd_it->second, prev_sock_hash, xsink);
                }
                t.registered_events.erase(prev_sock_hash);
                eraseRegisteredFd(t, prev_sock_hash);
                t.socket_refcounts.erase(rit);
                clearSocketRouteIfOwner(prev_sock_hash, prev_sock, t.thread_idx);
            } else {
                rit->second--;
                applyEventUnion(t, prev_sock, prev_sock_hash, ctx, xsink);
            }
        }
    }

    releaseObject(prev_sock, ctx, xsink);
}

int AsyncIoControllerPriv::computeEventUnion(const IoThreadContext& t,
        const std::string& sock_hash) const {
    int result = 0;
    auto it = t.sock_hash_to_ops.find(sock_hash);
    if (it != t.sock_hash_to_ops.end()) {
        for (uint64_t op_id : it->second) {
            auto eit = t.key_events.find(op_id);
            if (eit != t.key_events.end()) {
                result |= eit->second;
            }
        }
    }
    return result;
}

void AsyncIoControllerPriv::applyEventUnion(IoThreadContext& t, QoreObject* socket,
        const std::string& sock_hash, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    int union_events = computeEventUnion(t, sock_hash);
    auto it = t.registered_events.find(sock_hash);
    int prev_events = it != t.registered_events.end() ? it->second : 0;
    if (union_events != prev_events) {
        auto fd_it = t.registered_fds.find(sock_hash);
        if (!union_events) {
            if (fd_it != t.registered_fds.end()) {
                releaseFdIfOwner(t, fd_it->second, sock_hash, xsink);
                eraseRegisteredFd(t, sock_hash);
            }
        } else {
            // the private data is looked up without raising an exception if the object has been deleted
            AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
                socket->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
            if (!s) {
                if (fd_it != t.registered_fds.end()) {
                    // the object has been deleted: its descriptor can be closed meanwhile, and its number can belong
                    // to another connection, so the registration is left as it is; it is removed when the object's
                    // last operation is unregistered
                    return;
                }
                // the object was deleted before its descriptor was registered: no event comes for it, and its
                // operations run again, and are ended for it (see makeSocketWaitGenerationException(), qore#8092)
                t.recordWake(sock_hash);
            }
            if (s) {
                // a registered descriptor is held open (see addSocketFd()), so it is the object's own descriptor
                int fd = s->getPollableDescriptor();
                if (fd_it != t.registered_fds.end() && fd_it->second == fd) {
                    t.loop->addRegistration(fd, regKey(t, sock_hash), union_events, socket, xsink);
                } else {
                    if (fd_it != t.registered_fds.end()) {
                        // the registered descriptor is no longer the object's: it was closed or replaced
                        releaseFdIfOwner(t, fd_it->second, sock_hash, xsink);
                        eraseRegisteredFd(t, sock_hash);
                    }
                    if (fd >= 0) {
                        addSocketFd(t, s, socket, sock_hash, fd, union_events, xsink);
                    } else {
                        // the object was closed before its descriptor could be registered: the operations waiting
                        // for it run again and see the close (see updateEventLoopRegistration())
                        t.recordWake(sock_hash);
                    }
                }
                releasePollable(s, xsink, &ctx);
            }
        }
        t.registered_events[sock_hash] = union_events;
    }
}

uint64_t AsyncIoControllerPriv::regKey(IoThreadContext& t, const std::string& sock_hash) {
    auto it = t.reg_keys.find(sock_hash);
    if (it != t.reg_keys.end()) {
        return it->second;
    }
    uint64_t key = t.next_reg_key++;
    assert(!(key & ExtraRegKeyBit));
    t.reg_keys.emplace(sock_hash, key);
    t.key_hashes.emplace(key, sock_hash);
    return key;
}

void AsyncIoControllerPriv::removeExtraFdRegistration(IoThreadContext& t, int fd, uint64_t op_id,
        ExceptionSink* xsink) {
    auto xit = t.extra_fd_to_key_events.find(fd);
    if (xit != t.extra_fd_to_key_events.end()) {
        xit->second.erase(op_id);
        if (xit->second.empty()) {
            t.extra_fd_to_key_events.erase(xit);
        }
    }
    // only the operation's own registration of the descriptor is removed; the descriptor stays registered for any
    // other object or operation that waits for it
    // with a sink of its own: the failure is not the caller's, and an exception that the caller's sink holds stays
    ExceptionSink remove_xsink;
    t.loop->removeRegistration(fd, extraRegKey(op_id), &remove_xsink);
    if (remove_xsink) {
        printd(2, "removeExtraFdRegistration() failed to remove fd %d; continuing\n", fd);
        remove_xsink.clear();
    }
    // the registration is removed: an owner that gave the descriptor up meanwhile has it closed now
    t.extra_fd_holds.erase({op_id, fd});
}

//! What an entry of a poll info's extra_fds list (ExtraPollFdInfo) gives, if not a descriptor (see qore_extra_poll_entry_fd())
enum : int {
    //! a pollable object that has no descriptor: it has been closed
    QEPE_CLOSED = -1,
    //! a pollable object that has no builtin pollable private data (implemented in %Qore); refused before the I/O thread
    //! sees it (qore_extra_poll_entries_check())
    QEPE_UNSUPPORTED = -2,
    //! an entry with neither a descriptor nor a pollable object
    QEPE_NONE = -3,
};

//! Returns the descriptor of an entry of a poll info's extra_fds list (ExtraPollFdInfo), or a QEPE_* code
/** An entry gives a descriptor number (\c fd) or a pollable object (\c pollable), whose descriptor is read through
    its C++ private data, as the descriptor of an operation's own socket is (no Qore code runs on an I/O thread).

    @param h the entry
    @param pollable_out if not nullptr, receives the entry's pollable object, referenced, when it has a descriptor
    @param ctx the context of the operation's submitter, for which the object's reference is released
    @param xsink for the release of the object's reference
*/
static int qore_extra_poll_entry_fd(const QoreHashNode* h, AbstractPollableIoObjectBase** pollable_out,
        const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    if (pollable_out) {
        *pollable_out = nullptr;
    }
    QoreValue pv = h->getKeyValue("pollable");
    if (pv.getType() == NT_OBJECT) {
        AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
            const_cast<QoreObject*>(pv.get<const QoreObject>())->getReferencedPrivateDataIfExists(
                CID_ABSTRACTPOLLABLEIOOBJECTBASE));
        if (!s) {
            return QEPE_UNSUPPORTED;
        }
        int fd = s->getPollableDescriptor();
        if (pollable_out && fd >= 0) {
            *pollable_out = s;
        } else {
            AsyncIoControllerPriv::releasePollable(s, xsink, &ctx);
        }
        return fd >= 0 ? fd : QEPE_CLOSED;
    }
    QoreValue fv = h->getKeyValue("fd");
    if (fv.isNothing()) {
        return QEPE_NONE;
    }
    int fd = (int)fv.getAsBigInt();
    return fd >= 0 ? fd : QEPE_NONE;
}

bool AsyncIoControllerPriv::extraFdsChanged(const IoThreadContext& t, uint64_t op_id,
        const QoreHashNode* poll_info, const AsyncIoSandboxContext& ctx) const {
    QoreValue v = poll_info->getKeyValue("extra_fds");
    const QoreListNode* list = v.getType() == NT_LIST ? v.get<const QoreListNode>() : nullptr;
    size_t list_size = list ? list->size() : 0;

    // Fast path for the steady state: this operation wants no extra fds and no operation
    // on this I/O thread has any registered, so there is nothing to reconcile
    if (!list_size && t.key_extra_fds.empty()) {
        return false;
    }

    auto prev_it = t.key_extra_fds.find(op_id);
    const std::unordered_set<int>* prev_fds = prev_it == t.key_extra_fds.end()
        ? nullptr
        : &prev_it->second;

    // the entries that have a descriptor, with their events; a closed pollable object is a change (updateExtraFds()
    // runs the operation again for it), and an entry without a descriptor is not waited for
    std::vector<std::pair<int, int>> entries;
    if (list) {
        // a sink of its own: a reference released here can be the last one of its object
        ExceptionSink local_xsink;
        ConstListIterator li(list);
        while (li.next()) {
            QoreValue ev = li.getValue();
            if (ev.getType() != NT_HASH) {
                // malformed entry; let updateExtraFds() handle it as before
                return true;
            }
            const QoreHashNode* h = ev.get<const QoreHashNode>();
            int fd = qore_extra_poll_entry_fd(h, nullptr, ctx, &local_xsink);
            local_xsink.clear();
            if (fd == QEPE_CLOSED) {
                return true;
            }
            if (fd < 0) {
                continue;
            }
            int events = (int)h->getKeyValue("events").getAsBigInt();
            if (!events) {
                events = QORE_EV_READ;  // matches updateExtraFds()'s default
            }
            entries.emplace_back(fd, events);
        }
    }

    // Nothing to register now; only a change if something is still registered
    if (entries.empty()) {
        return prev_fds && !prev_fds->empty();
    }
    if (!prev_fds || prev_fds->size() != entries.size()) {
        return true;
    }

    // Same count: compare fds and their event masks
    for (auto& [fd, events] : entries) {
        if (!prev_fds->count(fd)) {
            return true;
        }
        auto fd_it = t.extra_fd_to_key_events.find(fd);
        if (fd_it == t.extra_fd_to_key_events.end()) {
            return true;
        }
        auto key_it = fd_it->second.find(op_id);
        if (key_it == fd_it->second.end() || key_it->second != events) {
            return true;
        }
    }
    return false;
}

//! Returns true if a value is neither an object itself nor missing, but can be a weak reference to an object
static inline bool qore_is_indirect_object(const QoreValue v) {
    return !v.isNullOrNothing() && (v.isOpaque() || v.getType() != NT_OBJECT);
}

//! Replaces a poll info by a copy that only the controller has, with the targets of its weak references (qore#9759)
/** The poll info that an operation implemented in %Qore returns, its extra_fds list, and the entries of the list can be
    referenced elsewhere: a program can keep a weak reference to each of them, through which they are changed in place
    whatever their reference counts are, and the list, its entries and all pollable objects can be weak references
    themselves.  The values are therefore copied once, on the thread that ran the step: the checks and the I/O thread
    then read the same values, which no other code can reach.

    @param poll_info the poll info; replaced by the copy
    @param xsink for exceptions, and the release of the values that are replaced
*/
static void qore_poll_info_take(QoreHashNode*& poll_info, ExceptionSink* xsink) {
    {
        QoreHashNode* copy = poll_info->copy();
        poll_info->deref(xsink);
        poll_info = copy;
    }
    const QoreValue socket = poll_info->getKeyValue("socket");
    if (qore_is_indirect_object(socket)) {
        ValueHolder target(socket.resolveIndirectRef(), xsink);
        if (target->getType() != NT_OBJECT) {
            xsink->raiseException("SOCKET-POLL-ERROR", "the 'socket' value of the poll information is a weak reference "
                "to an object that was deleted");
            return;
        }
        qore_hash_private::setKeyValueAsStored(*poll_info, "socket", target.release(), xsink);
    }
    const QoreValue stored = poll_info->getKeyValue("extra_fds");
    if (stored.isNullOrNothing()) {
        return;
    }
    ValueHolder extra(stored.resolveIndirectRef(), xsink);
    // other threads can change the list through weak references meanwhile (qore#9670)
    QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(extra->getType() == NT_LIST
        ? extra->get<const QoreListNode>() : nullptr, xsink);
    const QoreListNode* l = *snapshot;
    ReferenceHolder<QoreListNode> list(new QoreListNode(hashdeclExtraPollFdInfo->getTypeInfo()), xsink);
    for (size_t i = 0, e = l ? l->size() : 0; i < e && !*xsink; ++i) {
        ValueHolder entry(l->retrieveEntry(i).resolveIndirectRef(), xsink);
        if (entry->getType() != NT_HASH) {
            // nothing to wait for
            continue;
        }
        ReferenceHolder<QoreHashNode> h(entry->get<const QoreHashNode>()->copy(), xsink);
        // a value is stored as it is: a deleted object is no error here, and gives nothing to wait for.  It is not set
        // if there is none: the entry can be a weak reference to a hash that was freed, whose copy is empty and
        // cannot be changed
        const QoreValue pollable = h->getKeyValue("pollable");
        if (qore_is_indirect_object(pollable)) {
            qore_hash_private::setKeyValueAsStored(**h, "pollable", pollable.resolveIndirectRef(), xsink);
        }
        list->push(h.release(), xsink);
    }
    qore_hash_private::setKeyValueAsStored(*poll_info, "extra_fds", list.release(), xsink);
}

//! Returns -1 and raises SOCKET-POLL-ERROR if an entry of the poll info's extra_fds gives an unsupported pollable object
/** Called on the thread that ran the operation's step, where the exception ends the operation: the I/O thread, which
    reads the descriptors of the entries, cannot call the Qore code of a pollable object implemented in %Qore.
*/
static int qore_extra_poll_entries_check(const QoreHashNode* poll_info, ExceptionSink* xsink) {
    QoreValue v = poll_info->getKeyValue("extra_fds");
    if (v.getType() != NT_LIST) {
        return 0;
    }
    ConstListIterator li(v.get<const QoreListNode>());
    while (li.next()) {
        QoreValue ev = li.getValue();
        if (ev.getType() != NT_HASH) {
            continue;
        }
        QoreValue pv = ev.get<const QoreHashNode>()->getKeyValue("pollable");
        if (pv.getType() != NT_OBJECT) {
            continue;
        }
        const QoreObject* obj = pv.get<const QoreObject>();
        if (!obj->getClass()->getClass(CID_ABSTRACTPOLLABLEIOOBJECTBASE)) {
            xsink->raiseException("SOCKET-POLL-ERROR", "extra_fds[%zu].pollable is an object of class '%s', which "
                "is not a builtin pollable object (such as a Socket); the async I/O controller reads the descriptor "
                "of an extra pollable object without calling Qore code", li.index(), obj->getClassName());
            return -1;
        }
    }
    return 0;
}

void AsyncIoControllerPriv::updateExtraFds(IoThreadContext& t, uint64_t op_id,
        QoreObject* socket, QoreHashNode* poll_info, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink) {
    // Map fd -> events (from ExtraPollFdInfo)
    std::unordered_map<int, int> new_fd_events;
    // the pollable objects of the entries that give one, by descriptor (referenced); their descriptors are held with
    // the objects' own holds while they are registered, as an operation's own socket's descriptor is
    std::unordered_map<int, AbstractPollableIoObjectBase*> new_fd_pollables;
    struct PollablesHelper {
        std::unordered_map<int, AbstractPollableIoObjectBase*>& m;
        const AsyncIoSandboxContext& ctx;
        ExceptionSink* xsink;
        ~PollablesHelper() {
            for (auto& [fd, s] : m) {
                releasePollable(s, xsink, &ctx);
            }
        }
    } pollables_helper{new_fd_pollables, ctx, xsink};
    // true if the operation is run again: an extra pollable object was closed
    bool wake = false;

    // Parse extra_fds from poll_info
    QoreValue v = poll_info->getKeyValue("extra_fds");
    if (v.getType() == NT_LIST) {
        QoreListNode* list = v.get<QoreListNode>();
        ConstListIterator li(list);
        while (li.next()) {
            QoreValue entry = li.getValue();
            if (entry.getType() != NT_HASH) {
                // nothing to wait for
                continue;
            }
            const QoreHashNode* h = entry.get<const QoreHashNode>();
            AbstractPollableIoObjectBase* pollable;
            int fd = qore_extra_poll_entry_fd(h, &pollable, ctx, xsink);
            if (fd == QEPE_CLOSED) {
                // a pollable object that has been closed: the operation runs again, as for its main object
                wake = true;
                continue;
            }
            if (fd < 0) {
                // nothing to wait for (an unsupported object was refused when the step returned it)
                continue;
            }
            if (pollable) {
                auto pit = new_fd_pollables.find(fd);
                if (pit == new_fd_pollables.end()) {
                    new_fd_pollables[fd] = pollable;
                } else {
                    releasePollable(pollable, xsink, &ctx);
                }
            }
            int ev = (int)h->getKeyValue("events").getAsBigInt();
            if (!ev) {
                ev = QORE_EV_READ;  // Default for backward compatibility
            }
            new_fd_events[fd] = ev;
        }
    }

    auto& prev_fds = t.key_extra_fds[op_id];

    // Remove stale fds (were registered before, not in new set)
    for (int fd : prev_fds) {
        if (!new_fd_events.count(fd)) {
            removeExtraFdRegistration(t, fd, op_id, xsink);
        }
    }

    // Build new fd set for key_extra_fds
    std::unordered_set<int> new_fds;
    for (auto& [fd, ev] : new_fd_events) {
        new_fds.insert(fd);
    }

    // Each extra fd of the operation is a registration of its own (see extraRegKey()), whose events are reported to
    // the operation; the Socket QoreObject* is the registration's udata.  Collect fds that fail to add in a separate
    // set to avoid erasing from new_fds during iteration (undefined behavior with unordered_set)
    std::vector<int> failed_fds;
    for (auto& [fd, ev_flags] : new_fd_events) {
        if (!prev_fds.count(fd)) {
            // a regular file is always ready (see QoreEventLoop::always_ready_count): waiting for one would run the
            // operation at once whenever it waits, also while it cannot use the file (a stream that cannot send);
            // it is not waited for, and the operation uses it when it runs for its object or its other descriptors
            struct stat st;
            if (!fstat(fd, &st) && S_ISREG(st.st_mode)) {
                failed_fds.push_back(fd);
                continue;
            }
        }
        // an owned descriptor (a connection attempt, a c-ares socket) is held open while it is registered: the hold
        // is taken before the descriptor is registered and released when the registration is removed
        // (removeExtraFdRegistration())
        if (!prev_fds.count(fd)) {
            auto pit = new_fd_pollables.find(fd);
            if (pit != new_fd_pollables.end()) {
                // a pollable object's descriptor is held with the object's hold; a hold refused means that the object
                // was closed after its descriptor was read, so the number is not registered
                std::shared_ptr<void> hold;
                if (pit->second->holdPollableDescriptor(fd, hold)) {
                    failed_fds.push_back(fd);
                    wake = true;
                    continue;
                }
                if (hold) {
                    // a close of the object that bypasses the controller wakes the operation, also one made since the
                    // hold was taken (qore#7003)
                    OpCache::node_t* node = t.cache.findId(op_id);
                    if (node) {
                        qore_descriptor_hold_set_close_wake(hold, makeCloseWake(t, closeWakeKey(node->second)));
                    }
                    t.extra_fd_holds[{op_id, fd}] = std::move(hold);
                }
            } else {
                std::shared_ptr<void> hold = qore_owned_descriptor_hold(fd);
                if (hold) {
                    t.extra_fd_holds[{op_id, fd}] = std::move(hold);
                }
            }
        }
        t.extra_fd_to_key_events[fd][op_id] = ev_flags;
        t.loop->addRegistration(fd, extraRegKey(op_id), ev_flags, socket, xsink);
        if (*xsink) {
            // Non-fatal: the event loop refuses a descriptor that the system cannot wait for and that is not a
            // regular file (a directory, a character device without polling, or a stale registration whose number
            // now has such a file); a regular file is always ready (see QoreEventLoop::always_ready_count).  The I/O
            // loop still drives streaming via POLLOUT on the socket fd
            printd(2, "updateExtraFds() failed to update fd %d in event loop; skipping\n", fd);
            xsink->clear();
            // the operation does not wait for the descriptor: a registration of the operation's that the event loop
            // keeps for it (the descriptor was registered before and can no longer be changed, for example because
            // its number now has another file) is removed, and then its hold is released
            t.loop->removeRegistration(fd, extraRegKey(op_id), xsink);
            xsink->clear();
            t.extra_fd_holds.erase({op_id, fd});
            failed_fds.push_back(fd);
            auto xit = t.extra_fd_to_key_events.find(fd);
            if (xit != t.extra_fd_to_key_events.end()) {
                xit->second.erase(op_id);
                if (xit->second.empty()) {
                    t.extra_fd_to_key_events.erase(xit);
                }
            }
        }
    }
    for (int fd : failed_fds) {
        new_fds.erase(fd);
    }

    if (new_fds.empty()) {
        t.key_extra_fds.erase(op_id);
    } else {
        prev_fds = std::move(new_fds);
    }

    // an operation that waits for a closed object runs again, as when its main object is closed, so that it sees
    // the close at once (it must stop waiting for the object, or it runs again at each step)
    if (wake && socket) {
        AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
            socket->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
        if (s) {
            t.recordWake(getSocketHash(s));
            releasePollable(s, xsink, &ctx);
        }
    }
}

void AsyncIoControllerPriv::unregisterOp(IoThreadContext& t, uint64_t op_id, const AsyncIoSandboxContext& ctx,
        ExceptionSink* xsink) {
    unregisterExtraFds(t, op_id, xsink);
    unregisterFromEventLoop(t, op_id, ctx, xsink);
}

AsyncIoControllerPriv::PollInfo AsyncIoControllerPriv::retireOp(IoThreadContext& t, OpCache::iterator it,
        ExceptionSink* xsink) {
    unregisterOp(t, it->second.op_id, it->second.sandbox_ctx, xsink);
    return t.takeUnregisteredOp(it);
}

bool AsyncIoControllerPriv::socketHasOperation(IoThreadContext& t, const std::string& sock_hash) {
    auto sit = t.sock_hash_to_ops.find(sock_hash);
    if (sit != t.sock_hash_to_ops.end()) {
        for (uint64_t op_id : sit->second) {
            if (t.cache.findId(op_id)) {
                return true;
            }
        }
    }
    // reached only when the registration's operations have gone; an operation that has not had its first result is
    // not in the index yet
    for (auto& [key, pinfo] : t.cache) {
        if (pollsSocket(pinfo, sock_hash)) {
            return true;
        }
    }
    return false;
}

void AsyncIoControllerPriv::removeOrphanRegistration(IoThreadContext& t, int fd, uint64_t key) {
    // the second event of a descriptor reported for both reading and writing finds the registration removed
    if (!t.loop->hasRegistration(fd, key)) {
        return;
    }
    ++t.orphan_registrations;
    log(QORE_LOG_LEVEL_DEBUG, "removing the event loop registration of descriptor %d for key %llx, for which nothing "
        "is running", fd, (unsigned long long)key);
    // the failures here are not any operation's, and the registration is gone from the event loop's records anyway
    ExceptionSink xsink;
    if (key & ExtraRegKeyBit) {
        uint64_t op_id = key & ~ExtraRegKeyBit;
        unregisterExtraFds(t, op_id, &xsink);
        // a registration that the thread's records do not have
        removeExtraFdRegistration(t, fd, op_id, &xsink);
    } else {
        t.loop->removeRegistration(fd, key, &xsink);
        auto hit = t.key_hashes.find(key);
        if (hit != t.key_hashes.end()) {
            // a copy: the entry is erased with the registered descriptor below
            const std::string sock_hash = hit->second;
            auto sit = t.sock_hash_to_ops.find(sock_hash);
            if (sit != t.sock_hash_to_ops.end()) {
                for (uint64_t op_id : sit->second) {
                    t.key_events.erase(op_id);
                    t.registered_hashes.erase(op_id);
                    auto rit = t.registered_sockets.find(op_id);
                    if (rit != t.registered_sockets.end()) {
                        QoreObject* sock_obj = rit->second;
                        t.registered_sockets.erase(rit);
                        clearSocketRouteIfOwner(sock_hash, sock_obj, t.thread_idx);
                        // no operation of the cache uses the object: this can be the last reference
                        releaseObject(sock_obj, getOperationContext(t, op_id), &xsink);
                    }
                }
                t.sock_hash_to_ops.erase(sit);
            }
            t.registered_events.erase(sock_hash);
            t.socket_refcounts.erase(sock_hash);
            eraseRegisteredFd(t, sock_hash);
        }
    }
    xsink.clear();
}

void AsyncIoControllerPriv::setRegistrationInfo(QoreHashNode* entry, const IoThreadContext& t, ExceptionSink* xsink) {
    size_t extra_fds = 0;
    for (const auto& [op_id, fds] : t.key_extra_fds) {
        extra_fds += fds.size();
    }
    entry->setKeyValue("extra_fds", (int64)extra_fds, xsink);
    entry->setKeyValue("orphan_registrations", (int64)t.orphan_registrations, xsink);
    entry->setKeyValue("polls", (int64)t.polls, xsink);
    entry->setKeyValue("immediate_polls", (int64)t.immediate_polls, xsink);
}

void AsyncIoControllerPriv::unregisterExtraFds(IoThreadContext& t, uint64_t op_id,
        ExceptionSink* xsink) {
    auto it = t.key_extra_fds.find(op_id);
    if (it != t.key_extra_fds.end()) {
        for (int fd : it->second) {
            removeExtraFdRegistration(t, fd, op_id, xsink);
        }
        t.key_extra_fds.erase(it);
    }
}

void AsyncIoControllerPriv::releaseFdIfOwner(IoThreadContext& t, int old_fd,
        const std::string& expected_hash, ExceptionSink* xsink) {
    // Only the socket's own registration (its key) is removed: if the descriptor was closed and the kernel has given
    // its number to another object since, that object's registration has another key and stays as it is, and so do
    // the registrations of other objects for the same descriptor.
    //
    // Empty expected_hash means the caller could not determine ownership (e.g. the registered socket for a key has
    // already been cleared); nothing is removed then
    if (expected_hash.empty()) {
        return;
    }
    auto kit = t.reg_keys.find(expected_hash);
    if (kit == t.reg_keys.end() || !t.loop->hasRegistration(old_fd, kit->second)) {
        return;
    }
    ASYNC_IO_TRACE("releaseFdIfOwner[%d]: remove fd=%d sock='%s'\n", t.thread_idx, old_fd, expected_hash.c_str());
    t.loop->removeRegistration(old_fd, kit->second, xsink);
}

void AsyncIoControllerPriv::eraseRegisteredFd(IoThreadContext& t, const std::string& sock_hash) {
    ASYNC_IO_TRACE("eraseRegisteredFd[%d]: sock='%s' hold=%d\n", t.thread_idx, sock_hash.c_str(),
        (int)t.fd_holds.count(sock_hash));
    t.registered_fds.erase(sock_hash);
    // the descriptor is no longer registered for the object: a close made by another thread meanwhile closes it now,
    // unless another registration still holds it
    t.fd_holds.erase(sock_hash);
    // the registration has been removed from the event loop: its key is no longer needed
    auto kit = t.reg_keys.find(sock_hash);
    if (kit != t.reg_keys.end()) {
        t.key_hashes.erase(kit->second);
        t.reg_keys.erase(kit);
    }
}

void AsyncIoControllerPriv::rearmIfAlwaysReady(IoThreadContext& t, const std::string& sock_hash) {
    if (!t.loop->hasAlwaysReady()) {
        return;
    }
    auto fd_it = t.registered_fds.find(sock_hash);
    if (fd_it != t.registered_fds.end()) {
        t.loop->rearmAlwaysReady(fd_it->second);
    }
}

int AsyncIoControllerPriv::addSocketFd(IoThreadContext& t, AbstractPollableIoObjectBase* s, QoreObject* socket,
        const std::string& sock_hash, int fd, int events, ExceptionSink* xsink) {
    std::shared_ptr<void> hold;
    if (s->holdPollableDescriptor(fd, hold)) {
        // the object was closed after its descriptor was read: the number may already belong to another object, so
        // it is not registered; the operations on the object run again and see the close
        ASYNC_IO_TRACE("addSocketFd[%d]: hold refused fd=%d sock='%s'\n", t.thread_idx, fd, sock_hash.c_str());
        t.recordWake(sock_hash);
        return -1;
    }
    ASYNC_IO_TRACE("addSocketFd[%d]: add fd=%d sock='%s' hold=%d\n", t.thread_idx, fd, sock_hash.c_str(),
        hold ? 1 : 0);
    if (hold) {
        // a close of the socket that bypasses the controller wakes its operations, also one made since the hold was
        // taken (qore#7003)
        qore_descriptor_hold_set_close_wake(hold, makeCloseWake(t, sock_hash));
    }
    t.loop->addRegistration(fd, regKey(t, sock_hash), events, socket, xsink);
    t.registered_fds[sock_hash] = fd;
    // the registration's own hold; an object that takes no hold (a pollable that Socket::poll() polls by number, a
    // File) has none, and the holds of other registrations of the same descriptor are not touched
    if (hold) {
        t.fd_holds[sock_hash] = std::move(hold);
    } else {
        t.fd_holds.erase(sock_hash);
    }
    return 0;
}

bool AsyncIoControllerPriv::enqueueCmdLocked(IoCommand cmd, const std::string& key,
        const std::string& owner) {
    // Caller must hold lock
    if (cmd == IoCommand::Quit) {
        // Quit goes to every thread that processes commands: a stopped thread has nothing to stop and a stopping one
        // stops by itself; a Quit left in their queues would stop them as soon as they are started again
        bool pushed = false;
        for (auto& tp : io_threads) {
#ifdef DEBUG
            // a thread held by the test hook stops (see dbgHoldIoCommands())
            tp->dbg_hold_commands = false;
            tp->dbg_cond.broadcast();
#endif
            if (!readsCommands(*tp)) {
                continue;
            }
            Command c;
            c.cmd = cmd;
            tp->cmdq.push(std::move(c));
            pushed = true;
        }
        return pushed;
    }
    if (anyThreadExiting() || !ctx().tid) {
        // Need to restart
        ExceptionSink xsink;
        startIntern(&xsink);
        if (xsink) {
            xsink.clear();
            return false;
        }
    }
    {
        // Route to the target thread (Cancel/CancelOwner go to thread that owns the key)
        IoThreadContext& target = key.empty() ? ctx() : getThreadForKey(key);
        Command c;
        c.cmd = cmd;
        c.key = key;
        c.owner = owner;
        target.cmdq.push(std::move(c));
    }
    return true;
}

void AsyncIoControllerPriv::waitCancel(const std::string& key) {
    AutoLocker al(m);
    auto it = cancel_cond_map.find(key);
    if (it == cancel_cond_map.end()) {
        return;  // already processed
    }
    // Pin the cond across the wait so it survives even if the map entry is
    // erased (and map ref dropped) while we're still inside pthread_cond_wait.
    CancelCond* cc = it->second;
    ++cc->refs;
    // Wait until OUR cc is erased from the map.  We cannot use
    // `cancel_cond_map.count(key)` alone: a different cancelByKey() for the
    // same key may insert a new cc while we sleep, leaving the count at 1
    // pointing at the replacement — we would then wait on our (no-longer-
    // broadcast) cc forever.
    while (true) {
        auto cur = cancel_cond_map.find(key);
        if (cur == cancel_cond_map.end() || cur->second != cc) {
            break;
        }
        cc->cond.wait(m);
    }
    if (--cc->refs == 0) {
        delete cc;
    }
}

bool AsyncIoControllerPriv::log(int level, const char* fmt, ...) const {
    va_list args;
    va_start(args, fmt);
    bool logged = logV(nullptr, level, fmt, args);
    va_end(args);
    return logged;
}

bool AsyncIoControllerPriv::logWithSink(ExceptionSink* logger_xsink, int level, const char* fmt, ...) const {
    va_list args;
    va_start(args, fmt);
    bool logged = logV(logger_xsink, level, fmt, args);
    va_end(args);
    return logged;
}

bool AsyncIoControllerPriv::logV(ExceptionSink* logger_xsink, int level, const char* fmt, va_list args) const {
    // no logger can take the message: no lock is taken (see qore_async_io_logger_count)
    if (!qore_async_io_any_logger()) {
        return false;
    }
    va_list own_args;
    va_copy(own_args, args);
    bool logged = logOwnV(level, fmt, own_args, logger_xsink);
    va_end(own_args);
    if (!logged) {
        // No per-controller logger — delegate to global async I/O logger (outside lock)
        va_list global_args;
        va_copy(global_args, args);
        logged = qore_async_io_log_v(level, fmt, global_args, logger_xsink);
        va_end(global_args);
    }
    return logged;
}

bool AsyncIoControllerPriv::logOwnV(int level, const char* fmt, va_list args, ExceptionSink* logger_xsink) const {
    // Snapshot and ref the logger under lock, then release the lock before calling
    // any user-provided methods (isEnabledFor, logArgs) to avoid deadlock if the
    // logger re-enters the controller.
    QoreLoggerBridge* lgr;
    {
        AutoLocker al(m);
        if (!logger) {
            return false;
        }
        lgr = logger;
        lgr->ref();
    }

    // an exception that the logger raises is the caller's to report; a logger that cannot take the message leaves it
    // to the caller, which reports it otherwise (qore#7698)
    QoreLoggerBridgeLoggedHolder holder(lgr, logger_xsink != nullptr);
    return lgr->logV(level, fmt, args, logger_xsink);
}

bool qore_async_io_controller_log_v(int level, const char* fmt, va_list args, ExceptionSink* logger_xsink) {
    AsyncIoControllerPriv* ctrl;
    {
        AutoLocker al(aio_singleton_lock);
        ctrl = aio_singleton;
        if (!ctrl) {
            return false;
        }
        ctrl->ref();
    }
    bool rv = ctrl->logOwnV(level, fmt, args, logger_xsink);
    ExceptionSink xsink;
    ctrl->deref(&xsink);
    xsink.clear();
    return rv;
}

const std::string& AsyncIoControllerPriv::getSocketHash(AbstractPollableIoObjectBase* sock) {
    return sock->getIoIdentityHash();
}

int AsyncIoControllerPriv::checkPollInfoServerSockets(const QoreHashNode* poll_info, ExceptionSink* xsink) {
    auto check = [xsink] (QoreValue v) -> int {
        if (v.getType() != NT_OBJECT) {
            return 0;
        }
        const QoreObject* obj = v.get<const QoreObject>();
        TryPrivateDataRefHolder<AbstractPollableIoObjectBase> p(obj, CID_ABSTRACTPOLLABLEIOOBJECTBASE, xsink);
        if (*xsink) {
            return -1;
        }
        return qore_pollable_server_guard(obj, *p, xsink);
    };
    if (check(poll_info->getKeyValue("socket"))) {
        return -1;
    }
    QoreValue extra = poll_info->getKeyValue("extra_fds");
    if (extra.getType() == NT_LIST) {
        const QoreListNode* l = extra.get<const QoreListNode>();
        for (size_t i = 0, e = l->size(); i < e; ++i) {
            QoreValue entry = l->retrieveEntry(i);
            if (entry.getType() == NT_HASH && check(entry.get<const QoreHashNode>()->getKeyValue("pollable"))) {
                return -1;
            }
        }
    }
    return 0;
}

QoreObject* AsyncIoControllerPriv::getSocketFromPollInfo(QoreHashNode* poll_info,
        std::string& sock_hash, int& events, const AsyncIoSandboxContext& ctx, ExceptionSink* xsink,
        bool* has_pending_data) {
    if (!poll_info) {
        return nullptr;
    }

    QoreValue v = poll_info->getKeyValue("socket");
    QoreObject* obj = v.getType() == NT_OBJECT ? v.get<QoreObject>() : nullptr;
    if (!obj) {
        return nullptr;
    }

    v = poll_info->getKeyValue("events");
    events = (int)v.getAsBigInt();

    // another thread can delete the object after the step that returned it and before its wait is registered here:
    // that is no error of this thread, whose exception would be left pending; the object is then gone without
    // raising, and the caller re-polls the operation, which is ended for it, as one whose object was deleted while it
    // waited (qore#8092)
    AbstractPollableIoObjectBase* s = static_cast<AbstractPollableIoObjectBase*>(
        obj->getReferencedPrivateDataIfExists(CID_ABSTRACTPOLLABLEIOOBJECTBASE));
    if (s) {
        sock_hash = getSocketHash(s);
        if (has_pending_data) {
            *has_pending_data = s->hasPendingData();
        }
        releasePollable(s, xsink, &ctx);
    } else if (!is_pollable_object_gone(obj)) {
        // a live object that is not pollable: the operation's error, which is raised
        s = static_cast<AbstractPollableIoObjectBase*>(
            obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, xsink));
        if (s) {
            sock_hash = getSocketHash(s);
            releasePollable(s, xsink, &ctx);
        }
    }

    return obj;
}

void AsyncIoControllerPriv::enqueueContinuePollResult(const std::string& key, uint64_t op_id, int thread_idx,
        QoreHashNode* new_poll_info, QoreHashNode* ex_hash, AsyncIoStepEnd end, const std::string* state,
        AsyncIoExceptionRef op_ex, const AsyncIoSandboxContext& ctx) {
#ifdef DEBUG
    // a test can hold the result and send it later (see dbgHoldStepResults())
    if (dbgHoldStepResult(key, op_id, thread_idx, new_poll_info, ex_hash, end, state, op_ex, ctx)) {
        return;
    }
#endif
    enqueueContinuePollResultIntern(key, op_id, thread_idx, new_poll_info, ex_hash, end, state,
        commandModuleCleanupDelegation(), std::move(op_ex), ctx);
}

void AsyncIoControllerPriv::enqueueContinuePollResultIntern(const std::string& key, uint64_t op_id, int thread_idx,
        QoreHashNode* new_poll_info, QoreHashNode* ex_hash, AsyncIoStepEnd end, const std::string* state,
        bool module_cleanup_delegate, AsyncIoExceptionRef op_ex, const AsyncIoSandboxContext& ctx) {
    // Route to the I/O thread that dispatched the continuePoll() and holds the operation; the operation key does not
    // identify it, since operations are routed by their socket
    bool do_signal = false;
    IoThreadContext* target = nullptr;
    try {
        AutoLocker al(m);
        // the thread count cannot change while an I/O thread runs, but a result can arrive after the controller has
        // stopped and been resized
        if (thread_idx >= 0 && (size_t)thread_idx < io_threads.size()) {
            target = io_threads[thread_idx].get();
        }
        if (target && target->running.load(std::memory_order_acquire)) {
            Command c;
            c.cmd = IoCommand::ContinuePollResult;
            c.module_cleanup_delegate = module_cleanup_delegate;
            c.key = key;
            c.continue_poll_op_id = op_id;
            c.continue_poll_result = new_poll_info;
            c.continue_poll_ex = ex_hash;
            // shared until the command is queued, so that it is released here if it is not
            c.continue_poll_op_ex = op_ex;
            c.continue_poll_ctx = ctx;
            c.continue_poll_end = end;
            if (state) {
                c.continue_poll_has_state = true;
                c.continue_poll_state = *state;
            }
            target->cmdq.push(std::move(c));
            do_signal = true;
            // the I/O thread holds it now
            op_ex.reset();
            // notify() does not block; notifying under m keeps the context alive until it returns
            target->notifier->notify();
        }
    } catch (std::bad_alloc&) {
        // a result that was not queued is still ours (a Command does not release what it holds); the lock has been
        // released
        if (!do_signal) {
            ExceptionSink xsink;
            if (new_poll_info) {
                new_poll_info->deref(&xsink);
            }
            if (ex_hash) {
                ex_hash->deref(&xsink);
            }
            // on the thread that made the step (a callback worker in the Program of the operation's object), or
            // the thread that ends a debug hold (qore#9181)
            async_io_release_exception(op_ex, &xsink);
        }
        throw;
    }
    if (!do_signal) {
        ExceptionSink xsink;
        if (new_poll_info) {
            new_poll_info->deref(&xsink);
        }
        if (ex_hash) {
            ex_hash->deref(&xsink);
        }
        async_io_release_exception(op_ex, &xsink);
    }
}

void AsyncIoControllerPriv::enqueueStreamDataDispatch(QoreObject* spop_obj,
        const std::string& stream_key, const std::string& owner, AsyncIoSandboxContext sandbox_ctx,
        qore_program_id_t app_pgm_id) {
    ensureCallDispatcher();
    spop_obj->ref();
    call_dispatcher.load(std::memory_order_acquire)->dispatchStreamDataAsync(spop_obj, stream_key,
        owner, std::move(sandbox_ctx), app_pgm_id);
}

void AsyncIoControllerPriv::callAbort(QoreObject* spop_obj, ExceptionSink* xsink) {
    if (!spop_obj || !spop_obj->isCurrent()) {
        return;
    }
#ifdef DEBUG
    dbg_abort_calls.fetch_add(1, std::memory_order_acq_rel);
#endif
    // a destructor can cancel operations on its own thread
    RObject::DestructorCodeHelper dch;
    ValueHolder rv(spop_obj->evalMethod("abort", nullptr, xsink), xsink);
    if (*xsink) {
        xsink->clear();
    }
}

void AsyncIoControllerPriv::deliverResult(Queue* queue, QoreObject* queue_obj, QoreObject* spop_obj,
        bool has_on_complete, QoreHashNode* result, ExceptionSink* xsink,
        const std::string& owner, AsyncIoSandboxContext sandbox_ctx, AsyncIoSyncRelease* sync_release,
        qore_program_id_t app_pgm_id, AsyncIoExceptionRef op_ex) {
    ASYNC_IO_TRACE("deliverResult: has_on_complete=%d spop_obj=%p queue=%p class=%s\n",
        (int)has_on_complete, (void*)spop_obj, (void*)queue,
        spop_obj ? spop_obj->getClassName() : "null");
    bool dispatch_on_complete = has_on_complete && spop_obj;
    // Drop onComplete() dispatch quietly if the poll operation's object is being destroyed or deleted (qore#9112)
    bool call_on_complete = dispatch_on_complete && spop_obj->isCurrent();
    // taken before the context is moved to a dispatched onComplete()
    const AsyncIoSandboxContext refs_ctx = sandbox_ctx;
    // the exception kept for onComplete() goes with a dispatched onComplete(); otherwise it is released off the I/O
    // thread, as its values can have destructors (see AsyncIoHeldException; qore#9181)
    if (!call_on_complete || !result) {
        releaseHeldException(op_ex, sandbox_ctx, xsink);
    }
    // the references dropped here can be the last ones; see releaseOffIoThread()
    auto release_refs = [&](QoreObject* obj, QoreHashNode* hash) {
        AsyncIoDeferredRelease refs;
        refs.spop_obj = obj;
        refs.other = hash;
        refs.setContext(refs_ctx);
        releaseOffIoThread(refs, xsink);
    };
    if (dispatch_on_complete && !result) {
        // buildResultHash failed — don't dispatch onComplete with null result
        // (the Qore method would receive NOTHING, causing PSEUDO-METHOD-DOES-NOT-EXIST
        // when accessing result members)
        if (call_on_complete) {
            log(QORE_LOG_LEVEL_ERROR, "deliverResult: buildResultHash returned null for %s; "
                "skipping onComplete dispatch", spop_obj->getClassName());
        }
        release_refs(spop_obj, nullptr);
        return;
    }

    if (queue) {
        QoreHashNode* queue_result = call_on_complete && result
            ? result->hashRefSelf()
            : result;
        // the reference to the operation is not used for the push (the result holds its own), so it is handed over
        // before it: a thread that receives the result, drops its own references to the operation and flushes the
        // callbacks (flushCallbacks()) then sees the operation released, whatever this thread does after the push;
        // a synchronous caller, which can end its wait as soon as the result is pushed, takes it (see
        // AsyncIoSyncRelease)
        if (!call_on_complete && spop_obj) {
            AsyncIoDeferredRelease refs;
            refs.spop_obj = spop_obj;
            refs.setContext(refs_ctx);
            releaseOffIoThread(refs, xsink, sync_release);
            spop_obj = nullptr;
        }
#ifdef DEBUG
        // taken before the push, so that the thread that receives the result sees that it was taken
        const bool dbg_pause = dbgTakeDeliveryPause(DBG_PAUSE_DELIVERY);
        // the time of the push, for dbg_get_async_io_completion_timing() (qore#7694)
        dbgNoteCompletionEnqueued(owner);
#endif
        // pushed with the Queue's object, as Queue::push() does: the collector then sees the references the result
        // holds (to the operation, for one), so a result left in a Queue that the operation references is collected
        queue->push(xsink, queue_obj, queue_result);
#ifdef DEBUG
        if (dbg_pause) {
            dbgWaitAfterDelivery(DBG_PAUSE_DELIVERY);
        }
#endif
        if (!call_on_complete) {
            assert(!spop_obj);
            return;
        }
    }

    if (call_on_complete) {
        // Dispatch onComplete() to worker pool — no Qore code on the I/O thread.
        // The closure's captured program context ensures proper execution.
        ensureCallDispatcher();
        // with the exception of the result for the code of the operation's object, which the worker converts there
        // (qore#9181); the result queue got the submitter's
        call_dispatcher.load(std::memory_order_acquire)->dispatchOnCompleteAsync(spop_obj, result,
            owner, std::move(sandbox_ctx), app_pgm_id, std::move(op_ex));
    } else if (dispatch_on_complete) {
        // The poll operation's object was already deleted and there is no result queue; drop quietly (qore#9112)
        release_refs(spop_obj, result);
    } else {
        // No onComplete callback and no queue — result is dropped.
        // This should not happen: submit() creates a safety-net queue when
        // has_qore_on_complete is false.  Log for diagnostics.
        ASYNC_IO_TRACE("deliverResult: DROPPING result=%p spop=%p (no onComplete, no queue)\n",
            (void*)result, (void*)spop_obj);
        log(QORE_LOG_LEVEL_ERROR, "deliverResult: dropping result for %s — no onComplete "
            "and no queue", spop_obj ? spop_obj->getClassName() : "null");
        release_refs(spop_obj, result);
    }
}

void AsyncIoControllerPriv::noteOperationState(PollInfo& pinfo, const char* state) {
    assert(pinfo.state_queue);
    // getState() returns an empty string for a null state
    const char* str = state ? state : "";
    if (pinfo.state_seen && pinfo.last_state == str) {
        return;
    }
    pinfo.state_seen = true;
    pinfo.last_state = str;
    // a change into a state that is not to be reported is still the operation's last state: a later change back
    // into a reported state is a change
    if (!pinfo.notify_states.empty()
            && std::find(pinfo.notify_states.begin(), pinfo.notify_states.end(), pinfo.last_state)
                == pinfo.notify_states.end()) {
        return;
    }
    pushStateEvent(pinfo.state_queue, pinfo.state_queue_obj, pinfo.sock_obj, pinfo.spop_obj, &pinfo.last_state, false,
        pinfo.other, pinfo.owner);
}

void AsyncIoControllerPriv::deliverStateEnd(PollInfo& pinfo) {
    if (!pinfo.state_queue || pinfo.state_end_delivered) {
        return;
    }
    pinfo.state_end_delivered = true;
    pushStateEvent(pinfo.state_queue, pinfo.state_queue_obj, pinfo.sock_obj, pinfo.spop_obj,
        pinfo.state_seen ? &pinfo.last_state : nullptr, true, pinfo.other, pinfo.owner);
}

void AsyncIoControllerPriv::pushStateEvent(Queue* state_queue, QoreObject* state_queue_obj, QoreObject* sock_obj,
        QoreObject* spop_obj, const std::string* state, bool done, QoreHashNode* other, const std::string& owner) {
    assert(state_queue);
    // a sink of its own: the caller's can be the I/O thread's long-lived sink (see buildResultHash())
    ExceptionSink event_xsink;
    ReferenceHolder<QoreHashNode> event(new QoreHashNode(hashdeclSocketPollStateInfo, &event_xsink), &event_xsink);
    if (!event_xsink) {
        // the objects that the operation was submitted with, as submitted: an operation or a socket deleted to
        // end it is kept, so that the last event ("done") is pushed (qore#7779)
        if (sock_obj) {
            qore_hash_private::setKeyValueAsStored(**event, "sock", sock_obj->refSelf(), &event_xsink);
        }
        if (spop_obj) {
            qore_hash_private::setKeyValueAsStored(**event, "spop", spop_obj->refSelf(), &event_xsink);
        }
        if (state) {
            event->setKeyValue("state", new QoreStringNode(*state), &event_xsink);
        }
        if (done) {
            event->setKeyValue("done", true, &event_xsink);
        }
        if (other) {
            event->setKeyValue("other", other->refSelf(), &event_xsink);
        }
    }
    if (!event_xsink) {
        // the queue has no maximum size (see submit()): the push does not wait; the event's references are not the
        // last ones to its objects, as the caller holds the operation's, so a failed push releases nothing that runs
        // a destructor
        state_queue->push(&event_xsink, state_queue_obj, event.release());
    }
    if (event_xsink) {
        // the error of a state queue can be text that sandboxed code set (Queue::setError()): marked and escaped,
        // as the owner that the submitter chose (qore#7139)
        QoreString mark, err_text, desc_text, owner_text;
        qore_log_exception_text(event_xsink, mark, err_text, desc_text);
        qore_append_escaped_report_text(owner_text, owner.c_str());
        log(QORE_LOG_LEVEL_ERROR, "%sAsyncIoController: failed to report a state event for an operation "
            "(owner: '%s'): %s: %s", mark.c_str(), owner_text.c_str(), err_text.c_str(), desc_text.c_str());
        event_xsink.clear();
    }
}

void AsyncIoControllerPriv::logAndClearStrayException(const char* phase, ExceptionSink* xsink) const {
    if (!xsink || !*xsink) {
        return;
    }
    // the exception of code that is sandboxed or acts for sandboxed code is logged marked, with its text escaped
    // (qore#7139)
    QoreString mark, err_text, desc_text;
    qore_log_exception_text(*xsink, mark, err_text, desc_text);
    log(QORE_LOG_LEVEL_ERROR, "%sAsyncIoController: discarding an exception left pending by %s: %s: %s", mark.c_str(),
        phase, err_text.c_str(), desc_text.c_str());
    xsink->clear();
}

QoreHashNode* AsyncIoControllerPriv::buildResultHash(PollInfo& pinfo, bool canceled,
        QoreHashNode* ex_hash, ExceptionSink* xsink) {
    // use a temporary ExceptionSink for hash construction AND for every key assignment; the caller's sink is a
    // long-lived one (the I/O thread reuses a single sink for an entire loop iteration), so it can already hold
    // an unrelated exception on entry.  Key assignment must never be silently skipped here: a partially
    // populated result reaches onComplete() as a completion with no "sock"/"canceled"/"ex", which the Qore-level
    // callbacks read as a successful completion of nothing at all - the connection is then simply dropped
    ExceptionSink hash_xsink;
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(hashdeclSocketPollResultInfo, &hash_xsink), xsink);
    if (hash_xsink) {
        xsink->assimilate(hash_xsink);
        return nullptr;
    }
    int rc = 0;
    // the objects that the operation was submitted with, as submitted: an operation deleted to cancel it, or a
    // socket deleted while it is polled, is kept (qore#7779)
    if (pinfo.sock_obj) {
        rc |= qore_hash_private::setKeyValueAsStored(**result, "sock", pinfo.sock_obj->refSelf(), &hash_xsink);
    }
    if (pinfo.spop_obj) {
        rc |= qore_hash_private::setKeyValueAsStored(**result, "spop", pinfo.spop_obj->refSelf(), &hash_xsink);
    }
    if (canceled) {
        rc |= result->setKeyValue("canceled", true, &hash_xsink);
    }
    if (ex_hash) {
        rc |= result->setKeyValue("ex", ex_hash->refSelf(), &hash_xsink);
    }
    if (pinfo.other) {
        rc |= result->setKeyValue("other", pinfo.other->refSelf(), &hash_xsink);
    }
    if (rc) {
        // must not happen: the member types are fixed and the values always match them.  Report it rather than
        // delivering a malformed completion silently; the result is still returned so that the deliver-exactly-once
        // invariant holds and any waiter is released
        // marked and escaped, as the owner that the submitter chose (qore#7139)
        QoreString mark, err_text, desc_text, owner_text;
        qore_log_exception_text(hash_xsink, mark, err_text, desc_text);
        qore_append_escaped_report_text(owner_text, pinfo.owner.c_str());
        log(QORE_LOG_LEVEL_ERROR, "%sAsyncIoController: failed to populate the result hash for an operation "
            "(owner: '%s'): %s: %s; delivering an incomplete completion", mark.c_str(), owner_text.c_str(),
            err_text.c_str(), desc_text.c_str());
    }
    hash_xsink.clear();
    return result.release();
}
