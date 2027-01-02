/* -*- mode: c++; indent-tabs-mode: nil -*- */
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

#ifndef _QORE_THREADPOOL_H
#define _QORE_THREADPOOL_H

#define QTP_DEFAULT_RELEASE_MS 5000

#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreSandboxPollOps.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreDiagnosticOutput.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <vector>
#include <qore/qlist>

class ThreadTask;
class ThreadPoolThread;

typedef std::deque<ThreadTask*> taskq_t;
typedef qlist<ThreadPoolThread*> tplist_t;

//! A task run by a thread pool worker
/** The task captures the sandbox that governs the thread that submits it, so that the task is governed by the same
    sandbox on the worker thread: a task submitted by module code (for example, an HTTP server listener created by a
    Qore-language module) runs in the module's Program, whose Program context does not include the sandboxed caller.

    The captured context also records whether the submitting thread runs the module cleanup at the end of the process,
    or work that the cleanup handed over (QoreSandboxContext::module_cleanup_delegate): the task is then part of the
    cleanup, and can enter the Programs of the modules, which the cleanup closes to other threads (see
    qore_close_module_programs()).

    It also captures the run-time parse options of the submitting code, which the task's code runs with on the worker
    thread, so that a task that is a call reference to builtin code, which sets no options of its own, runs with the
    restrictions of the code that submitted it (qore#6208).
*/
class ThreadTask {
public:
    //! Creates the task; must be called in the submitting thread, as it captures the thread's sandbox and options
    /** With \a count_module_cleanup, a task that is part of the module cleanup is counted until it is deleted: the
        cleanup waits for it before it deletes the next module (an asynchronous I/O controller task, qore#7027)

        @param cd the task's cancel data, whose reference the task takes over: the second argument of the pool's task
        cancel callback (ThreadPool::setTaskCancelCallback()) and of its task error callback
        (ThreadPool::setTaskErrorCallback())
    */
    DLLLOCAL ThreadTask(ResolvedCallReferenceNode* c, ResolvedCallReferenceNode* cc, bool count_module_cleanup = false,
            QoreValue cd = QoreValue(), QoreSandboxManager* n_charge_sbx = nullptr)
            : code(c), cancelCode(cc), cancel_data(cd), charge_sbx(n_charge_sbx),
            count_module_cleanup(count_module_cleanup),
            module_cleanup_work(count_module_cleanup && sandbox_context.module_cleanup_delegate) {
        if (charge_sbx) {
            charge_sbx->ref();
        }
    }

    //! The sandbox manager of the code that submitted the task, or nullptr; the worker that starts for this task
    //! counts against its thread limit (qore#9437)
    DLLLOCAL QoreSandboxManager* sandboxManager() const {
        return charge_sbx;
    }

    //! The sandbox of the submitting thread that the task captured
    DLLLOCAL const QoreSandboxContext& sandboxContext() const {
        return sandbox_context;
    }

    //! Sets the place of the task among the waiting tasks of its sandbox, given back when the task starts or is deleted
    DLLLOCAL void setQueueSlot(QoreAsyncQueueSlotPtr&& slot) {
        queue_slot = std::move(slot);
    }

    DLLLOCAL ~ThreadTask() {
        if (charge_sbx) {
            charge_sbx->deref(nullptr);
        }
        assert(!code);
        assert(!cancelCode);
        assert(!cancel_data);
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        // releasing the code can run destructors in the Programs of the modules
        QoreModuleCleanupDelegateHelper delegate(sandbox_context.module_cleanup_delegate);
        code->deref(xsink);
        if (cancelCode)
            cancelCode->deref(xsink);
        cancel_data.discard(xsink);
        cancel_data = QoreValue();
#ifdef DEBUG
        code = nullptr;
        cancelCode = nullptr;
#endif
        delete this;
    }

    //! Runs the task's code
    /** @param xsink for the exceptions of the code
        @param entry set to the thread count that the task took in its Program, if any: the worker keeps it until all
        that the task leaves behind has been released (its result, its code and data, and the thread-local data), so
        that all of its destructors can run in the Program, also if one of them deletes it (qore#9890); it is then
        left with qore_program_private::decThreadCount()
    */
    DLLLOCAL QoreValue run(ExceptionSink* xsink, QoreReferenceProgramEntry& entry) {
        // the task does not wait any more
        queue_slot.reset();
        // Get the program from the call reference and set up program context
        // This ensures tlpd is set up for thread pool threads
        // a call reference to builtin code has no Program: it runs in the context of the worker
        QoreProgram* pgm = code->getProgram();
#ifdef DEBUG
        // a task of the module cleanup that the controller runs is held by the test hook until the cleanup waits for
        // it (qore#7027); before it enters its Program, whose teardown would wait for it
        if (count_module_cleanup && sandbox_context.module_cleanup_delegate) {
            qore_dbg_hold_module_cleanup_task(module_cleanup_work);
        }
#endif
        // declared before the Program is entered, which can be the Program of a module
        QoreModuleCleanupDelegateHelper delegate(sandbox_context.module_cleanup_delegate);
        // the origin of the submitter's call chain, captured with the task (qore#8257)
        QoreChainOriginScope origin_scope(sandbox_context.chain_origin);
        // the submitter's options, installed before the Program is entered, whose thread entry handler and
        // initialization run then (qore#6208)
        QoreThreadRuntimeParseOptionsHelper po_helper(&runtime_po);
        // an internal entry: a C++ exception of the entry is raised in xsink (issue #6255)
        ProgramThreadCountContextHelper pch(xsink, pgm, true);
        if (*xsink) {
            return QoreValue();
        }
        SandboxScope sandbox_scope(sandbox_context);
        pch.noteSandboxApplied();
        // a task that the code of an async I/O callback submitted for the callback's application continues for it:
        // the sandbox and the restrictions that it carries already are that code's, and an operation or timer that
        // the task adds belongs to the same application; any other task runs for no callback's application (qore#9225)
        CallbackAppScope callback_app_scope(callback_app);
        // the task's code has the caller of the code that submitted it as its caller (qore#6852)
        QoreCallerProgramScope caller_scope(&caller);
        // a task that the cleanup counts cannot start another one after its deadline (qore#7027)
        struct CleanupTaskScope {
            bool prev;
            CleanupTaskScope(bool set) : prev(qore_module_cleanup_task_running) {
                qore_module_cleanup_task_running = prev || set;
            }
            ~CleanupTaskScope() {
                qore_module_cleanup_task_running = prev;
            }
        } cleanup_task_scope(module_cleanup_work);
        ValueHolder rv(code->invoke(0, xsink), xsink);
        // no other entry is made: the count that this one took is handed over
        entry = pch.takeCountedEntry();
        return rv.release();
    }

    //! Returns true if the task is part of the module cleanup; see qore_module_cleanup_delegation()
    DLLLOCAL bool isModuleCleanupDelegate() const {
        return sandbox_context.module_cleanup_delegate;
    }

    //! Runs the cancel callbacks of a task that its pool cancels: the task's own, then the pool's
    /** Both run with the context of the task's submission (its sandbox scope, run-time parse options, caller
        Program and the application of the async I/O callback that submitted it, if one did), as the task's own code
        would have.  The pool's callback gets the task's callable and its cancel data as its arguments and runs with a
        sink of its own, so that it runs also when the task's own callback raises an exception; its exceptions are then
        added to \a xsink.

        @param pool_cb the pool's callback for every canceled task (ThreadPool::setTaskCancelCallback()), or nullptr
        @param host_cb true if the pool's callback is one of the host (see CallbackScope)
        @param xsink the sink for the exceptions of both callbacks
    */
    DLLLOCAL void cancel(const ResolvedCallReferenceNode* pool_cb, bool host_cb, ExceptionSink* xsink) {
        if (!cancelCode && !pool_cb) {
            return;
        }
        QoreModuleCleanupDelegateHelper delegate(sandbox_context.module_cleanup_delegate);
        QoreChainOriginScope origin_scope(sandbox_context.chain_origin);
        QoreThreadRuntimeParseOptionsHelper po_helper(&runtime_po);
        if (cancelCode) {
            ExceptionSink task_xsink;
            {
                // the submitter chose this callback, so it pays for the call as for the call of the task's code
                CallbackScope scope(*this, *cancelCode, false, &task_xsink);
                if (scope) {
                    cancelCode->invoke(0, &task_xsink).discard(&task_xsink);
                }
            }
            xsink->assimilate(task_xsink);
        }
        if (pool_cb) {
            ExceptionSink pool_xsink;
            {
                CallbackScope scope(*this, *pool_cb, host_cb, &pool_xsink);
                if (scope) {
                    // the argument list is released in the submitter's context, before the scope ends
                    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &pool_xsink);
                    args->push(code->refRefSelf(), &pool_xsink);
                    args->push(cancel_data.refSelf(), &pool_xsink);
                    pool_cb->invoke(*args, &pool_xsink).discard(&pool_xsink);
                }
            }
            xsink->assimilate(pool_xsink);
        }
    }

    //! Calls the pool's task error callback for the exception that the task raised, which is in \a xsink (qore#8116)
    /** Called by the worker that ran the task, after the task's code has returned, before the task's data is
        released; the callback runs with the context of the task's submission, as cancel() does, and gets the task's
        callable, its cancel data and the exception's information (an ExceptionInfo hash).  It runs with a sink of its
        own: if it returns a value that is true as a boolean and raises no exception, the task's exception is handled
        and removed from \a xsink, with any further exceptions of the task; otherwise it stays there, and the
        callback's exceptions are added after it, so that the worker reports them all as the unhandled exceptions of
        the task.

        @param pool_cb the pool's task error callback
        @param host_cb true if the pool's callback is one of the host (see CallbackScope)
        @param xsink the sink with the task's exception (its first exception is the one given to the callback)
    */
    DLLLOCAL void error(const ResolvedCallReferenceNode* pool_cb, bool host_cb, ExceptionSink* xsink);

    //! Appends the Qore values held by the task to \a rv for the sandbox trusted-value check; returns false if the
    //! task carries a sandbox context (fails closed)
    DLLLOCAL bool appendValuesForCheck(QoreListNode& rv) const {
        if (sandbox_context.manager || sandbox_context.policy_manager) {
            return false;
        }
        if (code) {
            rv.push(code->refSelf(), nullptr);
        }
        if (cancelCode) {
            rv.push(cancelCode->refSelf(), nullptr);
        }
        if (cancel_data) {
            rv.push(cancel_data.refSelf(), nullptr);
        }
        return true;
    }

protected:
    ResolvedCallReferenceNode* code;
    ResolvedCallReferenceNode* cancelCode;
    //! The data that the pool's task cancel callback gets with the task, if it cancels the task, and its task error
    //! callback, if the task raises an exception
    QoreValue cancel_data;
    //! The sandbox manager of the code that called ThreadPool::submit() (not the provenance of the pool object, which
    //! the task's own context includes), with a reference of its own, or nullptr: the worker that starts for the task
    //! counts against its thread limit (qore#9437)
    QoreSandboxManager* charge_sbx;
    //! The sandbox of the submitting thread, and whether the task is part of the module cleanup
    const QoreSandboxContext sandbox_context;
    //! The run-time parse options of the submitting code (qore#6208)
    // a task runs as part of the lent Program call that submits it, if any (qore#7693); whether the submitter acts
    // for a borrower that does not hold the DEBUGGER domain is decided once, with sandbox_context, which is
    // initialized before it (qore#8782)
    const QoreThreadRuntimeParseOptions runtime_po
        = QoreThreadRuntimeParseOptions::captureWithLentCall(sandbox_context);
    //! the application of the async I/O callback that submitted the task, if the submitting code acted for it
    //! (qore#9225)
    const std::optional<qore_program_id_t> callback_app = captureCallbackApp(sandbox_context);
    //! the caller Program of the code that submitted the task (qore#6852)
    const QoreCallerProgramCapture caller;
    //! True for a task of the asynchronous I/O controller, which the module cleanup counts (qore#7027)
    const bool count_module_cleanup;
    //! Counts the task as work of the module cleanup until it is deleted, if it was created for it (qore#7027)
    QoreModuleCleanupWorkFlag module_cleanup_work;
    //! The place of a task of sandboxed code among the waiting tasks of its sandbox; see QoreAsyncQueueSlot
    QoreAsyncQueueSlotPtr queue_slot;

    //! Returns the application of the async I/O callback that the submitting code runs in, if it acts for it
    /** Only an application that the submitting code acts for itself is continued (see
        AsyncIoControllerPriv::callerAppId()): not where the code runs for no application in the callback (the
        initialization of library code), nor where it acts for another application (the sandboxed code of another
        application Program that the callback calls), nor for a callback of no application.

        When a sandbox governs the submitting code, uses the application already computed by \a sbx
        (QoreSandboxContext::app_id) so both captures agree by construction.
    */
    DLLLOCAL static std::optional<qore_program_id_t> captureCallbackApp(const QoreSandboxContext& sbx) {
        const qore_program_id_t* app_id = qore_aio_callback_app_id();
        if (!app_id || !*app_id || *app_id == QORE_NO_PROGRAM_ID) {
            return std::nullopt;
        }
        qore_program_id_t caller_app = (sbx.manager || sbx.policy_manager || sbx.provenance_manager
                || sbx.provenance_policy_manager)
            ? sbx.app_id
            : qore_aio_caller_app_id(-1);
        if (caller_app != *app_id) {
            return std::nullopt;
        }
        return *app_id;
    }

    //! Runs the task's code for the application of the async I/O callback that submitted it while the object exists
    /** For a task that was not submitted by code acting for the application of an async I/O callback, no callback
        application is set, even where the thread runs for one (as when the cancel callbacks of the tasks of a pool
        run in the callback of an operation that stops the pool); the thread's application and whether one was set
        are restored when the object is destroyed, so that a later task of the same worker thread never runs for a
        callback application that it did not capture (qore#9225).

        Destructors run in ThreadTask::del() and the release of the task's return value run outside CallbackAppScope,
        consistent with SandboxScope.
    */
    class CallbackAppScope {
    public:
        DLLLOCAL CallbackAppScope(const std::optional<qore_program_id_t>& app_id) : old_id(aio_callback_app_id),
                old_set(aio_callback_app_set) {
            aio_callback_app_set = app_id.has_value();
            if (app_id) {
                aio_callback_app_id = *app_id;
            }
        }

        DLLLOCAL ~CallbackAppScope() {
            aio_callback_app_id = old_id;
            aio_callback_app_set = old_set;
        }

        CallbackAppScope(const CallbackAppScope&) = delete;
        CallbackAppScope& operator=(const CallbackAppScope&) = delete;

    private:
        qore_program_id_t old_id;
        bool old_set;
    };

    //! Applies the sandbox of the submitting thread while the object exists, if a sandbox governed it
    /** Without one, the sandbox lookups of the worker resolve normally, so a task created by sandboxed code (a
        closure in a sandboxed Program) is still governed by its Program's own sandbox.
    */
    class SandboxScope {
    public:
        DLLLOCAL SandboxScope(const QoreSandboxContext& ctx) {
            // the task is work for its submitter: governed by the submitter's sandbox and the isolation of the
            // trusted build that submitted it, if any (qore#6536)
            if (ctx.manager || ctx.policy_manager || ctx.isolation) {
                helper.emplace(ctx);
            }
        }

    private:
        std::optional<QoreSandboxContextHelper> helper;
    };

    //! The context of a callback for the task: the Program of the callback, and then what the submitter's context has
    /** The Program is entered before the submitter's sandbox is applied, as for the task's code (see run()): its
        thread entry handler and its thread initialization do not run in that sandbox, the callback does.

        A callback of the pool that code of the host set is cleanup of the host, not a call that the submitter's code
        makes.  If it is code of the host, it has calls of its own after a limit or an interrupt of the sandbox, as the
        abort() and onComplete() methods of an asynchronous operation have (see ThreadData::takeHostRestCall()).  The
        submitter's code pays for a callback that sandboxed code can choose: one given with the task, or one of the
        pool that sandboxed code set, or that was set by code of which this can't be told.  A callback that is
        sandboxed code has what is left for its sandbox.
    */
    class CallbackScope {
    public:
        //! Enters the context
        /** @param task the task
            @param cb the callback
            @param own_calls true for a callback of the pool that code of the host set
            @param xsink an empty sink, for the exceptions of entering the Program (the callback must not be called
            then) and of leaving it; it must outlive this object
        */
        DLLLOCAL CallbackScope(const ThreadTask& task, const ResolvedCallReferenceNode& cb, bool own_calls,
                ExceptionSink* xsink) {
            assert(!*xsink);
            // a callback that is builtin code has no Program
            pch.set(xsink, cb.getProgram(), true);
            if (*xsink) {
                return;
            }
            sandbox_scope.emplace(task.sandbox_context);
            if (!own_calls) {
                pch.noteSandboxApplied();
            }
            callback_app_scope.emplace(task.callback_app);
            caller_scope.emplace(&task.caller);
        }

        //! Returns true if the callback can be called
        DLLLOCAL explicit operator bool() const {
            return caller_scope.has_value();
        }

    private:
        // left in the reverse order
        ProgramThreadCountContextHelper pch;
        std::optional<SandboxScope> sandbox_scope;
        std::optional<CallbackAppScope> callback_app_scope;
        std::optional<QoreCallerProgramScope> caller_scope;
    };
};

class ThreadTaskHolder {
protected:
   ThreadTask* task;
   ExceptionSink* xsink;

public:
   DLLLOCAL ThreadTaskHolder(ThreadTask* t, ExceptionSink* xs) : task(t), xsink(xs) {
   }

   DLLLOCAL ~ThreadTaskHolder() {
      if (task) {
         task->del(xsink);
      }
   }

   DLLLOCAL ThreadTask* get() const {
      return task;
   }

   DLLLOCAL ThreadTask* release() {
      ThreadTask* rv = task;
      task = 0;
      return rv;
   }
};

class ThreadPool;

class ThreadPoolThread {
protected:
    int id;
    bool os_limited = false;
    ThreadPool& tp;
    ThreadTask* task = nullptr;
    QoreCondition c,
        *stopCond = nullptr;
    QoreThreadLock m;
    tplist_t::iterator pos;
    bool stopflag = false,
        stopped = false;
    //! True once the task running on this worker took it out of the pool (ThreadPool::detachCurrentThread());
    //! read and written with the pool's lock held
    bool detached = false;
    //! The sandbox manager whose thread slot this worker holds, with a reference of its own, or nullptr (qore#9437)
    /** The worker releases the slot itself when its thread ends, so that it is released whatever way the worker
        leaves the pool, and before the pool counts the worker as stopped.
    */
    QoreSandboxManager* slot_sbx = nullptr;
#ifdef DEBUG
    //! True while the worker's thread holds \a m in worker(); only that thread uses it (see releaseSlot())
    bool dbg_locked = false;
#endif

    DLLLOCAL void finalize(ExceptionSink* xsink);

    //! Ends the worker in a child process that its task created with fork(), without a lock of the pool
    /** The worker, its slot and its reference to the pool stay as they are, as the pool itself does (see
        ThreadPool::inForkedChild())

        @param entry the thread count that the task took in its Program, if any; it is given back here
        @param xsink for the exceptions of the task and of the destructors
    */
    DLLLOCAL void endInForkedChild(const QoreReferenceProgramEntry& entry, ExceptionSink* xsink);

    //! Releases the thread slot of the worker and wakes the pools waiting for one; no pool lock may be held
    DLLLOCAL void releaseSlot() {
#ifdef DEBUG
        // the release takes the locks of the waiting pools, which take a worker's lock while they hold their own
        assert(!dbg_locked);
#endif
        if (slot_sbx) {
            QoreSandboxManager* sm = slot_sbx;
            slot_sbx = nullptr;
            qore_sandbox_manager_ops(sm).releaseThreadSlot();
            sm->deref(nullptr);
        }
    }

public:
    //! The worker whose task runs in the current thread, or nullptr
    DLLLOCAL static thread_local constinit ThreadPoolThread* current;

    //! Returns true if the current thread runs or releases a task of an async I/O controller's pool
    DLLLOCAL static bool onIoTaskWorker();

    //! Starts the worker thread
    /** @param charge_sbx the sandbox manager whose OS thread limit the thread counts against until it is joined, or
        nullptr (the manager of the task that the worker starts for, or of the pool's creator for an idle worker)
    */
    DLLLOCAL ThreadPoolThread(ThreadPool& n_tp, QoreSandboxManager* charge_sbx, ExceptionSink* xsink);

    DLLLOCAL ~ThreadPoolThread() {
        delete stopCond;
        assert(!task);
        assert(!slot_sbx);
    }

    //! Takes over the thread slot that the pool took for the worker, with the reference of  sm
    DLLLOCAL void setSlot(QoreSandboxManager* sm) {
        assert(!slot_sbx);
        slot_sbx = sm;
    }

    DLLLOCAL void setPos(tplist_t::iterator p) {
        pos = p;
    }

    DLLLOCAL bool valid() const {
        return id != -1;
    }

    //! True if the worker was not started because the OS threads of the pool's sandbox, which include the threads
    //! that ended and are not joined yet, are at its thread limit (qore#9437); no exception is raised
    DLLLOCAL bool osLimited() const {
        return os_limited;
    }

    DLLLOCAL void worker(ExceptionSink* xsink);

    DLLLOCAL void stop() {
        AutoLocker al(m);
        assert(!stopflag);
        stopflag = true;
        c.signal();
        //printd(5, "ThreadPoolThread::stop() signaling stop for id %d\n", id);
    }

    DLLLOCAL void stopWait() {
        assert(!stopCond);
        stopCond = new QoreCondition;

        //printd(5, "ThreadPoolThread::stopWait() stopping id %d\n", id);
        AutoLocker al(m);

        assert(!stopflag);
        stopflag = true;
        c.signal();
    }

    DLLLOCAL void stopConfirm(ExceptionSink* xsink) {
        {
            AutoLocker al(m);
            assert(stopflag);
            assert(stopCond);
            while (!stopped)
                stopCond->wait(m);
        }

        //printd(5, "ThreadPoolThread::stopConfirm() stopped id %d\n", id);
        finalize(xsink);
    }

    DLLLOCAL void submit(ThreadTask* t) {
        AutoLocker al(m);
        assert(!stopflag);
        assert(!task);
        task = t;
        c.signal();
    }

    DLLLOCAL int getId() const {
        return id;
    }

    DLLLOCAL tplist_t::iterator getPos() const {
        return pos;
    }

    DLLLOCAL ThreadPool& getPool() const {
        return tp;
    }

    //! Returns true if the worker left the pool; must be called with the pool's lock held
    DLLLOCAL bool isDetached() const {
        return detached;
    }

    //! Marks the worker as out of the pool; must be called with the pool's lock held
    DLLLOCAL void setDetached() {
        detached = true;
    }

    //! Appends the currently running task's values to \a rv for sandbox registration checks (qore#6948)
    /** Lock order: ThreadPool::m -> ThreadPoolThread::m (same as submit()/stop()/stopWait()).
        @return true on success, false if the running task carries a sandbox context
    */
    DLLLOCAL bool appendTaskValuesForCheck(QoreListNode& rv) {
        AutoLocker al(m);
        if (task) {
            return task->appendValuesForCheck(rv);
        }
        return true;
    }
};

class ThreadPool : public AbstractPrivateData, public AbstractDestructorPrivateData {
protected:
    //! true if the manager thread holds a reference to the pool, which it releases at the end of worker() (qore#6253)
    bool manager_ref = false;
    //! see dbgHoldDispatch()
    bool dbg_hold_dispatch = false;
    //! the number of worker starts that fail from now on (dbgFailWorkerStarts()); read and written with \a m held
    int dbg_fail_worker_starts = 0;
    //! the number of worker starts that failed since dbgFailWorkerStarts() was called; read and written with \a m held
    int dbg_failed_worker_starts = 0;
    //! the number of worker allocations that fail from now on (dbgFailWorkerAllocations()); read and written with
    //! \a m held
    int dbg_fail_worker_allocations = 0;
    //! true if a failed worker start was reported and no worker has been started since (reportWorkerStartFailure());
    //! read and written with \a m held
    bool start_failure_reported = false;
    //! Last retry delay for queued work, reset when a worker starts or the queue empties; protected by m
    int retry_ms = 0;

    //! The callback called for every task that the pool cancels (setTaskCancelCallback()), or nullptr
    /** Read and written with \a m held; the manager thread takes it over when it marks the pool stopped (worker()) and
        releases it after the cancellations, and it cannot be set once the pool has stopped
    */
    ResolvedCallReferenceNode* task_cancel_cb = nullptr;
    //! True if code of the host set \a task_cancel_cb (see setTaskCallback()); as \a task_cancel_cb with \a m held
    bool task_cancel_cb_host = false;

    //! The callback called for every task that raises an exception (setTaskErrorCallback()), or nullptr (qore#8116)
    /** Read and written with \a m held, like \a task_cancel_cb: a worker takes a reference of its own to call it
        (runTaskErrorCallback()), and the manager thread takes it over when it marks the pool stopped, after every
        worker has ended, and releases it with \a task_cancel_cb; it cannot be set once the pool is stopping
    */
    ResolvedCallReferenceNode* task_error_cb = nullptr;
    //! True if code of the host set \a task_error_cb; as \a task_cancel_cb_host
    bool task_error_cb_host = false;

    //! The process that created the pool (see inForkedChild())
    const unsigned fork_generation = qore_fork_get_generation();

    //! The ID of the Program that created the pool, the only one that can set \a task_cancel_cb and \a task_error_cb
    qore_program_id_t owner_pgm_id;

    //! true if stopFromOwnWorker() counted the cancellations in \a thread_counter, which the manager thread ends
    bool cancel_count = false;

    //! true if the pool had a task cancel or task error callback when it stopped: its stops wait for the end of the
    //! manager thread's work (see waitStopped()); set by the manager thread with \a m held when it takes the callbacks
    //! over
    bool cancel_wait = false;

    //! The end of the manager thread's work: set when it has run the cancel callbacks of the canceled tasks
    /** Shared with the manager thread, which signals it after its last use of the pool: a thread that stops or
        destroys the pool (stop(), stopWait(), the destructor) waits for it and releases \a task_cancel_cb itself,
        which the manager hands over to it, so that the release, which can run Qore code of the callback's Program
        (the destructors of the objects that it holds), runs in that thread, which the end of a Program (its own
        thread, which destroys the Program's global variables) or the code that stops the pool keeps running, and
        never in the manager thread after the Program was closed to other threads (qore#7784).

        It also identifies the pool's manager thread (\a current_manager_state) and records the pool whose stop that
        thread waits for (\a waits_for), so that the state, which the manager thread and every waiting thread hold,
        is never used after it was freed, also when the pool itself was destroyed.
    */
    struct FinishState {
        std::mutex mx;
        std::condition_variable cv;
        //! true once the manager thread has run the cancellations
        bool finished = false;
        //! the number of threads waiting for \a finished
        int waiters = 0;
        //! the pool's task cancel callback, which the manager hands over to a waiting thread to release
        ResolvedCallReferenceNode* cb = nullptr;
        //! the pool's task error callback, which the manager hands over to a waiting thread to release
        ResolvedCallReferenceNode* error_cb = nullptr;
        //! the state of the pool whose stop this pool's manager thread waits for in a cancel callback, or nullptr;
        //! guarded by \a wait_graph_mx
        std::shared_ptr<FinishState> waits_for;

        DLLLOCAL ~FinishState() {
            // a waiting thread takes them
            assert(!cb);
            assert(!error_cb);
        }
    };
    std::shared_ptr<FinishState> finish_state = std::make_shared<FinishState>();

    //! The state of the pool whose manager thread is the current thread, or nullptr
    DLLLOCAL static thread_local std::shared_ptr<FinishState> current_manager_state;

    //! Guards \a FinishState::waits_for of every pool
    DLLLOCAL static std::mutex& wait_graph_mx;

    //! Waits for the pool to stop, and for a pool that had a task cancel or task error callback, unless called by its
    //! own manager thread (a cancel callback), for the end of its work, and releases the callbacks if the manager
    //! handed them over; \a sl holds \a m, which is released while waiting
    /** A pool without a task cancel or task error callback keeps the behavior of a pool without them: the stop
        returns when the pool has stopped, and the cancel callbacks of its tasks run in its own thread afterwards.  The
        callbacks cannot be set once the pool is stopping, so the decision made before the pool has stopped holds; a
        stop that starts after the manager took the callbacks over waits as well (\a cancel_wait).

        The manager thread of another pool (a cancel callback of that pool stops this one) does not wait if this
        pool's manager thread waits for the caller's pool, directly or through the manager threads of other pools
        (cancel callbacks of pools that stop each other): the wait would never end.

        @param xsink for the exceptions of the release of the callbacks; nullptr to report them
    */
    DLLLOCAL void waitStopped(SafeLocker& sl, ExceptionSink* xsink) {
        std::shared_ptr<FinishState> fs;
        // the state of the manager thread that calls, which waits for this pool, if any
        std::shared_ptr<FinishState> caller;
        if ((task_cancel_cb || task_error_cb || cancel_wait) && current_manager_state != finish_state) {
            fs = finish_state;
            caller = current_manager_state;
            if (caller) {
                std::lock_guard<std::mutex> lg(wait_graph_mx);
                for (FinishState* p = fs->waits_for.get(); p; p = p->waits_for.get()) {
                    if (p == caller.get()) {
                        // this pool's manager thread waits for the caller's pool
                        fs.reset();
                        break;
                    }
                }
                if (fs) {
                    caller->waits_for = fs;
                } else {
                    caller.reset();
                }
            }
            if (fs) {
                // registered before the manager can finish, so that it hands the callback over to this thread
                std::lock_guard<std::mutex> lg(fs->mx);
                ++fs->waiters;
                // for qore_test_thread_pool_wait_stop_waiters()
                fs->cv.notify_all();
            }
        }
        while (!stopped) {
            stopCond.wait(m);
        }
        if (!fs) {
            return;
        }
        sl.unlock();
        ResolvedCallReferenceNode* cb;
        ResolvedCallReferenceNode* error_cb;
        {
            std::unique_lock<std::mutex> l(fs->mx);
            while (!fs->finished) {
                fs->cv.wait(l);
            }
            --fs->waiters;
            cb = fs->cb;
            fs->cb = nullptr;
            error_cb = fs->error_cb;
            fs->error_cb = nullptr;
        }
        if (caller) {
            std::lock_guard<std::mutex> lg(wait_graph_mx);
            caller->waits_for.reset();
        }
        if (cb || error_cb) {
            ExceptionSink release_xsink;
            ExceptionSink* rxsink = xsink ? xsink : &release_xsink;
            if (cb) {
                cb->deref(rxsink);
            }
            if (error_cb) {
                error_cb->deref(rxsink);
            }
            release_xsink.handleExceptions();
        }
        sl.lock();
    }

    //! Sets \a slot, a task callback of the pool, to \a cb; see setTaskCancelCallback() and setTaskErrorCallback()
    /** \a slot_host is set to \a caller_host: the code that sets the callback chooses it.  The pool's creation does not
        tell: a Program can get its sandbox afterwards
    */
    DLLLOCAL int setTaskCallback(ResolvedCallReferenceNode*& slot, bool& slot_host, const char* meth,
            ResolvedCallReferenceNode* cb, qore_program_id_t caller_pgm_id, bool caller_host, ExceptionSink* xsink) {
        // the new callback, until the pool takes it, then the one that it replaces; released without the lock, as its
        // release can run destructors
        ReferenceHolder<ResolvedCallReferenceNode> holder(cb, xsink);
        // the callback gets the callables of every submitter's tasks: only the pool's owner sets it, not code that
        // the pool is lent to
        if (caller_pgm_id != owner_pgm_id) {
            xsink->raiseException("PERMISSION-DENIED", "ThreadPool::%s() can only be called by code of the Program "
                "that created the ThreadPool", meth);
            return -1;
        }
        ResolvedCallReferenceNode* old;
        {
            AutoLocker al(m);
            if (stopped || stopflag || shutdown) {
                xsink->raiseException("THREADPOOL-ERROR", "ThreadPool::%s() cannot be called once the ThreadPool is "
                    "stopping or has stopped", meth);
                return -1;
            }
            old = slot;
            slot = holder.release();
            slot_host = caller_host;
        }
        holder = old;
        return 0;
    }

public:
    //! test support (qore_test_thread_pool_wait_stop_waiters()): waits until at least \a count threads wait for
    //! the end of the manager thread's work (see waitStopped())
    /** @return true if they do, false at the timeout
    */
    DLLLOCAL bool dbgWaitForStopWaiters(int count, int64 timeout_ms) {
        std::shared_ptr<FinishState> fs = finish_state;
        std::unique_lock<std::mutex> l(fs->mx);
        // a loop, not wait_for() with a predicate: a lambda as a template argument of wait_for() makes libqore export
        // that instance, which DLLLOCAL on this function does not prevent (qore#8563)
        const std::chrono::steady_clock::time_point end
            = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (fs->waiters < count) {
            if (fs->cv.wait_until(l, end) == std::cv_status::timeout) {
                return fs->waiters >= count;
            }
        }
        return true;
    }

    //! Marks the pool as the one that an async I/O controller runs tasks in; called before the first task is submitted
    /** @param service true if the threads that wait for tasks do not keep a child process without a main thread alive
        (see AsyncIoControllerPriv::hasServiceThreads())
    */
    DLLLOCAL void setIoTaskPool(bool service) {
        AutoLocker al(m);
        io_task_pool = true;
        service_pool = service;
    }

    //! Returns true for the task pool of an async I/O controller
    DLLLOCAL bool isIoTaskPool() const {
        return io_task_pool;
    }

protected:
    //! see setIoTaskPool(); not changed once the pool has a task
    bool io_task_pool = false;

    //! see setIoTaskPool(); read and written with \a m held
    bool service_pool = false;

    //! the number of threads counted in countServiceThreadsLocked(); read and written with \a m held
    int service_threads = 0;

    //! Counts the pool's own thread and its idle workers as service threads while no task is queued (qore#10408)
    /** In a child process without a main thread only (see QoreThreadList::addServiceThreads()), and only for a pool
        whose threads do not keep such a child alive (setIoTaskPool()): called with \a m held when a task is queued,
        when a worker becomes idle or leaves the idle ones, before the pool's own thread waits and when the pool stops.
        None is counted while a task is queued, so that it keeps the child alive, as it is run before the end of any
        other process

        @return true if the process has no other thread left; the caller then ends it without the lock
    */
    DLLLOCAL bool countServiceThreadsLocked();

    int max,        // maximum number of threads in pool (if <= 0 then unlimited)
        minidle,     // minimum number of idle threads
        maxidle,     // maximum number of idle threads
        release_ms;  // number of milliseconds before idle threads are released when > minidle

    // mutex for atomicity
    QoreThreadLock m;

    // worker thread condition variable
    QoreCondition cond;

    // stop condition variable
    QoreCondition stopCond;

#ifdef DEBUG
    //! signaled when a worker start fails (dbgTakeWorkerStartFailure()), with \a m
    QoreCondition dbg_start_failure_cond;
    //! see dbgHoldSlotNotification()
    bool dbg_hold_slot_notification = false;
    //! true while the pool's thread is held; see dbgHoldSlotNotification()
    bool dbg_slot_notification_held = false;
    QoreCondition dbg_slot_notification_cond;
    //! see dbgExaminedTasks()
    int64 dbg_examined_tasks = 0;
#endif

    tplist_t ah,  // allocated thread list
        fh,        // free thread list
        dh;        // detached thread list: workers whose task took them out of the pool (detachCurrentThread())

    // quit flag
    bool quit = false;

    // master task queue
    taskq_t q;

    // task waiting flag
    bool waiting = false;

    bool shutdown = false,     // shutdown flag
        stopflag = false,      // stop flag
        stopped = false,       // stopped flag
        detach = false;        // detach flag

    //! The sandbox manager of the Program that created the pool, or nullptr if it has none
    /** The pool's own thread holds a thread slot of this manager until the pool has stopped and the cancellation code
        of its queued tasks, which this thread runs, has ended, and so does, until its thread ends, each idle
        worker that the pool starts for its \a minidle (addIdleWorker()), so the threads that the creator asks for
        count against the thread limit of its sandbox.  A worker that the pool starts for a queued task holds a slot of
        the sandbox manager of the code that submitted that task instead (ThreadTask::sandboxManager()), as the pool
        is shared by every submitter: a pool that the code of one sandbox happened to create first is not charged for
        the workers of the code that uses it later, whose own sandbox limits it (qore#9437).  Each worker releases its
        slot when its thread ends (ThreadPoolThread::releaseSlot()).
    */
    QoreSandboxManager* sbx;

    //! The sandbox manager of which submit() reserved a slot for a worker that the pool has not started yet, with a
    //! reference of its own, or nullptr
    /** submit() reserves a slot of the submitter's sandbox manager when the pool has no worker, so that a task is
        never queued in a pool that has no worker and cannot start one; a task queued in a pool with workers waits for
        one of them when no slot is free.  The slot is taken over only by a worker that starts for a task of the same
        sandbox, and it is released when no such task is queued anymore (releaseUnusedReservationUnlocked()).
    */
    QoreSandboxManager* reserved_sbx = nullptr;

    //! True if this pool released a slot with \a m held and has not yet notified the pools waiting for a slot
    /** A slot released with the pool's lock held is released quietly, and the waiting pools are notified once the
        lock has been released (flushSlotNotification()), as notifying a pool takes its lock and pool locks must never
        nest.
    */
    bool notify_pending = false;

    //! The sandbox manager whose slot this pool released with \a m held (with a reference of its own), or nullptr
    //! (see \a notify_pending)
    QoreSandboxManager* pending_sbx = nullptr;

    //! True if slots of more than one manager were released with \a m held: every waiting pool is notified
    bool pending_all = false;

    //! True if a slot was released that a sandbox manager found full by the pool's search for a task may take now
    /** Set with \a m held by notifySlotReleased() for a pool registered for the manager, and by the pool for a slot
        that it released itself (releaseUnusedReservationUnlocked()); see TaskSearch
    */
    bool slot_notified = false;

    //! The search for the first queued task that a worker can be started for; used only with \a m held
    /** It keeps what it found while the pool has queued tasks: the number of tasks at the front of the queue that
        cannot start, and their sandbox managers, which have no free slot.  The pool is registered as waiting for a slot
        of each of these managers, so a released slot starts the search again from the front; without one, only the
        tasks queued since the last search are looked at.  A task that is queued, or a slot that is released, while the
        pool has released its lock is therefore never missed, and a long queue of a sandbox at its limit is not gone
        through again for each task that is queued behind it (qore#9437).
    */
    class TaskSearch {
    public:
        DLLLOCAL TaskSearch(ThreadPool& tp) : tp(tp) {
            tp.slot_notified = false;
        }

        DLLLOCAL ~TaskSearch() {
            reset();
        }

        //! Returns true if a task may be found that the last search did not find
        DLLLOCAL bool pending() const {
            return tp.slot_notified || passed < tp.q.size();
        }

        //! Starts a search and returns the position of the first task to look at
        DLLLOCAL size_t start() {
            if (tp.slot_notified) {
                tp.slot_notified = false;
                reset();
            }
            return passed;
        }

        //! Notes that the next task cannot start
        DLLLOCAL void pass() {
            ++passed;
        }

        //! Notes that the task at \a pos is removed from the queue
        DLLLOCAL void removed(size_t pos) {
            if (pos < passed) {
                --passed;
            }
        }

        //! Returns true if \a sm was found to have no free slot
        DLLLOCAL bool isFull(const QoreSandboxManager* sm) const {
            return std::any_of(full.begin(), full.end(), [sm](const QoreSandboxManager* m) {
                return QoreSandboxComposition::same(m, sm);
            });
        }

        //! Notes that \a sm has no free slot, before a slot is tried, and registers the pool as waiting for one
        /** The pool is registered before it tries to take a slot, so that a slot released after a failed attempt always
            notifies it; see notifySlotReleased()
        */
        DLLLOCAL void addFull(QoreSandboxManager* sm) {
            assert(sm);
            assert(!isFull(sm));
            // the memory is allocated first, so that a registration is always removed again
            full.reserve(full.size() + 1);
            ThreadPool::registerSlotWaiter(&tp, sm);
            sm->ref();
            full.push_back(sm);
        }

        //! Removes the manager added last, which had a free slot
        DLLLOCAL void removeLastFull() {
            assert(!full.empty());
            QoreSandboxManager* sm = full.back();
            full.pop_back();
            ThreadPool::unregisterSlotWaiter(&tp, sm);
            // if this is the last reference to the manager, its destructor takes only leaf locks
            sm->deref(nullptr);
        }

    private:
        ThreadPool& tp;
        //! the number of tasks at the front of the queue that cannot start
        size_t passed = 0;
        //! the managers without a free slot, each with a reference, that the pool is registered for
        std::vector<QoreSandboxManager*> full;

        DLLLOCAL void reset() {
            while (!full.empty()) {
                removeLastFull();
            }
            passed = 0;
        }
    };

    //! Wakes every pool that waits for a slot of any sandbox manager, except \a except; no pool lock may be held
    DLLLOCAL static void notifyAllSlotWaiters(const AbstractPrivateData* except);

    //! Wakes the pools waiting for a slot of \a sm, or of any manager if it is nullptr; see notifySlotReleased()
    DLLLOCAL static void notifyWaiters(QoreSandboxManager* sm, const AbstractPrivateData* except);

    //! Registers a pool waiting for a slot of the sandbox manager \a sm; called with the pool's lock held
    /** For a composition, the pool is registered for each of its members: a slot of a member can be released by a
        thread that only that member governs, or that another composition governs
    */
    DLLLOCAL static void registerSlotWaiter(ThreadPool* tp, QoreSandboxManager* sm);

    //! Removes the registration of a pool waiting for a slot of \a sm; called with the pool's lock held
    DLLLOCAL static void unregisterSlotWaiter(ThreadPool* tp, QoreSandboxManager* sm);

    //! Notes that a slot of \a sm was released with \a m held, to notify the waiting pools without the lock
    DLLLOCAL void markSlotReleasedUnlocked(QoreSandboxManager* sm) {
        notify_pending = true;
        if (pending_all) {
            return;
        }
        if (!pending_sbx) {
            sm->ref();
            pending_sbx = sm;
        } else if (!QoreSandboxComposition::same(pending_sbx, sm)) {
            // compared by the members, as each task can have a composition of its own; more than one manager: every
            // waiting pool is woken, which only costs the spurious wake-up of the pools waiting for another manager; no
            // reference is needed for that
            pending_all = true;
        }
    }

    //! Notifies the waiting pools if this pool released a slot with its lock held; releases and reacquires the lock
    DLLLOCAL void flushSlotNotification(SafeLocker& sl) {
        if (notify_pending) {
            notify_pending = false;
            QoreSandboxManager* sm = pending_sbx;
            pending_sbx = nullptr;
            bool all = pending_all;
            pending_all = false;
            sl.unlock();
            // this pool released the slot itself: it does not need to be woken for it
            if (all) {
                ThreadPool::notifyAllSlotWaiters(this);
            }
            if (sm) {
                if (!all) {
                    qore_sandbox_manager_ops(sm).notifyThreadSlotReleased(this);
                }
                sm->deref(nullptr);
            }
            sl.lock();
#ifdef DEBUG
            // test hook (dbgHoldSlotNotification()): other threads take the lock while the pool is here
            while (dbg_hold_slot_notification) {
                dbg_slot_notification_held = true;
                dbg_slot_notification_cond.broadcast();
                dbg_slot_notification_cond.wait(m);
            }
            dbg_slot_notification_held = false;
#endif
        }
    }

    //! Takes a slot for a new worker that starts for a task of the sandbox manager \a sm; \a m must be held
    /** @param sm the manager of the task that the worker starts for, or of the pool's creator for an idle worker, or
        nullptr
        @param charged set to the manager that holds the slot, with a reference for the worker to take over (see
        ThreadPoolThread::setSlot()), or nullptr if the worker holds none

        @return true if the worker can be started: the code is not governed by a sandbox, the reserved slot was used,
        or a slot was acquired; false if the sandbox thread limit is reached, by the threads that run or by the OS
        threads, which include those that ended and are not joined yet
    */
    DLLLOCAL bool acquireWorkerSlotUnlocked(QoreSandboxManager* sm, QoreSandboxManager*& charged) {
        charged = nullptr;
        // the managers are compared by their members: with enclosing sandboxes, each task has a composition of its own
        if (reserved_sbx && QoreSandboxComposition::same(sm, reserved_sbx)) {
            // the slot that submit() took, of this submitter's sandbox: it starts a worker only for a task of that
            // sandbox (qore#9437)
            charged = reserved_sbx;
            reserved_sbx = nullptr;
            return true;
        }
        if (!sm) {
            return true;
        }
        // no slot is taken while no OS thread can start: a slot that is taken and released again wakes the pools that
        // wait for one, and two pools would wake each other until an OS thread is joined (qore#9437)
        if (!qore_sandbox_manager_ops(sm).canChargeOsThread()) {
            return false;
        }
        // the limit is a capacity of the pool here, like max: a failure is not an error of any caller
        ExceptionSink slot_xsink;
        bool released = false;
        int rc = qore_sandbox_manager_ops(sm).acquireThreadSlotQuiet(&slot_xsink, released);
        if (released) {
            markSlotReleasedUnlocked(sm);
        }
        if (rc) {
            slot_xsink.clear();
            return false;
        }
        sm->ref();
        charged = sm;
        return true;
    }

    //! Releases the slot that acquireWorkerSlotUnlocked() took for a worker that could not be started, and the
    //! reference to \a charged; \a m must be held
    /** The slot is released quietly: the pools waiting for a slot are notified after \a m has been released (see
        \a notify_pending).
    */
    DLLLOCAL void releaseWorkerSlotUnlocked(QoreSandboxManager* charged) {
        if (charged) {
            qore_sandbox_manager_ops(charged).releaseThreadSlotQuiet();
            markSlotReleasedUnlocked(charged);
            // if this is the last reference to the manager (that of a composition made for one task can be), its
            // destructor takes only leaf locks
            charged->deref(nullptr);
        }
    }

    //! Releases the reserved slot if no queued task of its sandbox is left to start a worker for; \a m must be held
    DLLLOCAL void releaseUnusedReservationUnlocked() {
        if (!reserved_sbx) {
            return;
        }
        for (ThreadTask* t : q) {
            if (QoreSandboxComposition::same(t->sandboxManager(), reserved_sbx)) {
                return;
            }
        }
        QoreSandboxManager* sm = reserved_sbx;
        reserved_sbx = nullptr;
        releaseWorkerSlotUnlocked(sm);
        // this pool is not notified of the slot that it releases itself
        slot_notified = true;
    }

    //! Holds the slot of a worker that is being started, and releases it if the start is not completed, also when an
    //! allocation fails; used only with \a m held
    class WorkerSlot {
    public:
        DLLLOCAL WorkerSlot(ThreadPool& tp) : tp(tp) {
        }

        DLLLOCAL ~WorkerSlot() {
            release();
        }

        DLLLOCAL bool acquire(QoreSandboxManager* sm) {
            assert(!charged);
            return tp.acquireWorkerSlotUnlocked(sm, charged);
        }

        DLLLOCAL QoreSandboxManager* get() const {
            return charged;
        }

        //! Gives the slot and its reference to the worker that was started
        DLLLOCAL void giveTo(ThreadPoolThread& tpt) {
            tpt.setSlot(charged);
            charged = nullptr;
        }

        DLLLOCAL void release() {
            tp.releaseWorkerSlotUnlocked(charged);
            charged = nullptr;
        }

    private:
        ThreadPool& tp;
        QoreSandboxManager* charged = nullptr;
    };

    //! Creates a worker, charged to the sandbox of the slot; see ThreadPoolThread::ThreadPoolThread()
    DLLLOCAL std::unique_ptr<ThreadPoolThread> newWorkerUnlocked(QoreSandboxManager* charged, ExceptionSink* xsink) {
#ifdef DEBUG
        if (dbgTakeWorkerAllocationFailure()) {
            throw std::bad_alloc();
        }
#endif
        return std::unique_ptr<ThreadPoolThread>(new ThreadPoolThread(*this, charged, xsink));
    }

    DLLLOCAL int checkStopUnlocked(const char* m, ExceptionSink* xsink) {
        if (shutdown) {
            xsink->raiseException("THREADPOOL-ERROR", "ThreadPool::%s() cannot be executed because the ThreadPool " \
                "is being destroyed", m);
            return -1;
        }
        return 0;
    }

    //! Starts an idle worker; must be called with \a m held
    /** @return 0 if a worker was started, 1 if the sandbox thread limit is reached (no exception is raised), -1 if
        the thread could not be started (an exception is raised)
    */
    DLLLOCAL int addIdleWorker(ExceptionSink* xsink) {
        assert(xsink);
        // the node of the list, allocated before the thread is started, so that adding the worker cannot fail
        tplist_t node;
        node.push_back(nullptr);
        // an idle worker counts against the sandbox of the pool's creator, who asked for it
        WorkerSlot slot(*this);
        if (!slot.acquire(sbx)) {
            return 1;
        }
        std::unique_ptr<ThreadPoolThread> tpth = newWorkerUnlocked(slot.get(), xsink);
        if (!tpth->valid()) {
            slot.release();
            // the OS threads of the sandbox are at its limit: like the thread limit, no exception (qore#9437)
            if (tpth->osLimited()) {
                return 1;
            }
            assert(*xsink);
            return -1;
        }
        // the worker holds the slot until its thread ends
        slot.giveTo(*tpth);

        ThreadPoolThread* tpt = tpth.release();
        node.front() = tpt;
        fh.splice(fh.end(), node);
        // a later failure is reported again
        start_failure_reported = false;
        retry_ms = 0;
#ifdef DEBUG
        // set to an invalid iterator
        tpt->setPos(fh.end());
#endif
        return 0;
    }

    //! As addIdleWorker(), with an allocation failure as a failed start
    DLLLOCAL int tryAddIdleWorker(ExceptionSink* xsink) {
        try {
            return addIdleWorker(xsink);
        } catch (std::bad_alloc&) {
            reportWorkerAllocationFailure();
            // handled here: the start is retried as after a thread limit
            return 1;
        }
    }

    //! Returns a worker and the queued task for it; \a sl must hold \a m, which is released while waiting
    /** An idle worker takes the task at the front of the queue.  A new worker counts against the sandbox of the code
        that submitted the task that it starts for (qore#9437), so the first queued task whose sandbox has a free
        thread slot is taken: a sandbox at its limit holds back its own tasks, which stay in their order, and not the
        tasks of others.

        @param sl the lock of the pool
        @param search the search for a task to start a worker for, kept while the pool has queued tasks
        @param xsink the exception of a worker that could not be started
        @param task_pos set to the position of the task in the queue

        @return the worker, or nullptr if the pool was stopped or a worker could not be started
    */
    DLLLOCAL ThreadPoolThread* getThreadUnlocked(SafeLocker& sl, TaskSearch& search, ExceptionSink* xsink,
            size_t& task_pos) {
        assert(xsink);
        assert(!q.empty());
        // the node of the list, allocated before a thread is started, so that adding the worker cannot fail
        tplist_t node;
        node.push_back(nullptr);
        // the slot of the new worker
        WorkerSlot slot(*this);
        // the new worker, started in the loop below
        std::unique_ptr<ThreadPoolThread> new_tpt;
        while (!stopflag && fh.empty()) {
            if (search.pending() && (!max || (int)ah.size() < max)) {
                for (size_t i = search.start(), e = q.size(); i < e; ++i) {
#ifdef DEBUG
                    ++dbg_examined_tasks;
#endif
                    // the task holds a reference to the manager while it is queued
                    QoreSandboxManager* task_sbx = q[i]->sandboxManager();
                    // the further tasks of a sandbox that has no free slot are passed over too
                    if (task_sbx && search.isFull(task_sbx)) {
                        search.pass();
                        continue;
                    }
                    // register before trying, so that a slot released after a failed attempt wakes this pool
                    // (also with a reserved slot: the OS thread count can be at the limit, qore#9437)
                    if (task_sbx) {
                        search.addFull(task_sbx);
                    }
                    if (slot.acquire(task_sbx)) {
                        std::unique_ptr<ThreadPoolThread> tpt_pt = newWorkerUnlocked(slot.get(), xsink);
                        if (tpt_pt->valid()) {
                            if (task_sbx) {
                                search.removeLastFull();
                            }
                            new_tpt = std::move(tpt_pt);
                            task_pos = i;
                            break;
                        }
                        slot.release();
                        if (!tpt_pt->osLimited()) {
                            assert(*xsink);
                            return nullptr;
                        }
                        // the OS threads of the sandbox, which include the threads that ended and are not joined
                        // yet, are at its limit: wait for a thread to be joined (notifySlotReleased()), like for a
                        // slot
                    }
                    // no sandbox is never full
                    assert(task_sbx);
                    search.pass();
                }
                if (new_tpt) {
                    break;
                }
                // every queued task's sandbox is at its thread limit: wait for a busy worker of the pool to become
                // free, as when max is reached, for another thread of one of those sandboxes to release a slot
                // (notifySlotReleased()), or for another task (submit())
            }
            // wake the other waiting pools first if a slot was released with the lock held; the lock is released for
            // that, so the loop condition and the search are checked again before the pool waits: a signal sent
            // meanwhile found nobody waiting.  The search is repeated only for a new task or for a slot that another
            // thread released, so a failed attempt and its own release cannot repeat without end
            if (notify_pending) {
                flushSlotNotification(sl);
                continue;
            }
            waiting = true;
            cond.wait(m);
            waiting = false;
        }

        if (stopflag) {
            // the lock was held from the start of the worker to this check, so the pool cannot have been stopped
            // meanwhile (stopflag is checked by the loop)
            assert(!new_tpt);
            return nullptr;
        }

        ThreadPoolThread* tpt;

        if (!new_tpt) {
            assert(!fh.empty());
            tpt = fh.front();
            fh.pop_front();
            node.front() = tpt;
            task_pos = 0;
        } else {
            // the worker holds the slot until its thread ends
            slot.giveTo(*new_tpt);
            tpt = new_tpt.release();
            node.front() = tpt;
            // a later failure is reported again
            start_failure_reported = false;
            retry_ms = 0;
        }

        ah.splice(ah.end(), node);
        tplist_t::iterator i = ah.end();
        --i;
        tpt->setPos(i);
        return tpt;
    }

public:
    //! The sandbox manager of the Program that created the pool, or nullptr
    DLLLOCAL QoreSandboxManager* sandboxManager() const {
        return sbx;
    }

    //! Creates the pool
    /** @param n_sbx the sandbox manager of the Program that creates the pool, which the pool takes over the reference
        of, or nullptr if the Program has none; the workers of the pool count against its thread limit
        @param n_owner_pgm_id the ID of the Program that creates the pool, the only one that can set its task cancel
        callback (setTaskCancelCallback())
    */
    DLLLOCAL ThreadPool(ExceptionSink* xsink, int n_max = 0, int n_minidle = 0, int m_maxidle = 0,
        int n_release_ms = QTP_DEFAULT_RELEASE_MS, QoreSandboxManager* n_sbx = nullptr,
        qore_program_id_t n_owner_pgm_id = 0);

    //! Returns true in a child process created with fork() after the pool was created
    /** The threads of the pool do not exist there, and its lock can be held by a thread of the parent: the child does
        not use the pool in any way.  Its object is left unreleased, with the tasks and the callbacks that it holds, as
        the registrations of the pool and the references of its threads are
    */
    DLLLOCAL bool inForkedChild() const {
        return fork_generation != qore_fork_get_generation();
    }

    //! Raises an exception if the pool belongs to the parent process; see inForkedChild()
    DLLLOCAL int checkForkedChild(const char* meth, ExceptionSink* xsink) const {
        if (!inForkedChild()) {
            return 0;
        }
        xsink->raiseException("THREADPOOL-ERROR", "ThreadPool::%s() cannot be called in a child process created with "
            "fork(): the ThreadPool was created before, and its threads run only in the parent process", meth);
        return -1;
    }

    DLLLOCAL ~ThreadPool() {
        if (!stopped) {
            stop();
        }
        assert(q.empty());
        assert(ah.empty());
        assert(fh.empty());
        assert(dh.empty());
        assert(!reserved_sbx);
        assert(!pending_sbx);
        // the manager thread released them, or they were never set (setTaskCancelCallback() and
        // setTaskErrorCallback() fail once the pool stopped)
        assert(!task_cancel_cb);
        assert(!task_error_cb);
        if (sbx) {
            sbx->deref(nullptr);
        }
    }

    //! Sets the callback called for every task that the pool cancels, replacing any; see QC_ThreadPool.qpp
    /** @param cb the callback, whose reference the pool takes over (also on error), or nullptr to clear it
        @param caller_pgm_id the ID of the Program of the calling code, which must be the one that created the pool
        @param caller_host true if the code that made the call is known and not sandboxed
        @param xsink for the exception raised and for the release of the callback that was replaced

        @return 0 for OK, -1 if the caller is not the Program that created the pool or if the pool is stopping (an
        exception is raised)
    */
    DLLLOCAL int setTaskCancelCallback(ResolvedCallReferenceNode* cb, qore_program_id_t caller_pgm_id,
            bool caller_host, ExceptionSink* xsink) {
        return setTaskCallback(task_cancel_cb, task_cancel_cb_host, "setTaskCancelCallback", cb, caller_pgm_id,
            caller_host, xsink);
    }

    //! Sets the callback called for every task that raises an exception, replacing any; see QC_ThreadPool.qpp
    /** As setTaskCancelCallback() (qore#8116)
    */
    DLLLOCAL int setTaskErrorCallback(ResolvedCallReferenceNode* cb, qore_program_id_t caller_pgm_id,
            bool caller_host, ExceptionSink* xsink) {
        return setTaskCallback(task_error_cb, task_error_cb_host, "setTaskErrorCallback", cb, caller_pgm_id,
            caller_host, xsink);
    }

    //! Calls the task error callback, if any, for a task that the calling worker ran and that left an exception or a
    //! thread exit in \a xsink (qore#8116)
    /** Called by the worker only on the error path, without any lock held; the worker holds a reference to the pool,
        and the manager thread takes the callback over only when every worker has ended, so the reference that this
        call takes is the last one only when the owner replaced the callback meanwhile.  See ThreadTask::error()
    */
    DLLLOCAL void runTaskErrorCallback(ThreadTask& task, ExceptionSink* xsink);

    DLLLOCAL void toString(QoreString& str) {
        if (inForkedChild()) {
            str.sprintf("ThreadPool %p of the parent process", this);
            return;
        }
        AutoLocker al(m);

        str.sprintf("ThreadPool %p total: %lu max: %d minidle: %d maxidle: %d release_ms: %d running: [", this,
            ah.size() + fh.size(), max, minidle, maxidle, release_ms);
        for (tplist_t::iterator i = ah.begin(), e = ah.end(); i != e; ++i) {
            if (i != ah.begin())
                str.concat(", ");
            str.sprintf("%d", (*i)->getId());
        }

        str.concat("] idle: [");

        for (tplist_t::iterator i = fh.begin(), e = fh.end(); i != e; ++i) {
            if (i != fh.begin())
                str.concat(", ");
            str.sprintf("%d", (*i)->getId());
        }

        str.concat("] detached: [");

        for (tplist_t::iterator i = dh.begin(), e = dh.end(); i != e; ++i) {
            if (i != dh.begin())
                str.concat(", ");
            str.sprintf("%d", (*i)->getId());
        }

        str.concat(']');
    }

    //! returns true if the calling thread is a worker of this pool, also a detached one (qore#6242)
    /** Stopping the pool waits for all of its workers, so a worker of the pool cannot stop it
    */
    DLLLOCAL bool isOwnWorker() const {
        ThreadPoolThread* tpt = ThreadPoolThread::current;
        return tpt && &tpt->getPool() == this;
    }

    //! stops the pool from a worker of its own without waiting for its workers (qore#6253)
    /** Called by the destructor of the pool's object when a task of the pool releases the last reference to it: the
        manager thread, which stops the workers, takes a reference to the pool, which it releases at the end of
        worker(), as it uses the pool until then.  No thread waits for the manager's work then, so the cancellations
        and the release of the task cancel callback are counted in \a thread_counter from here, while the calling
        task still counts, until the manager has done them (qore#7784)
    */
    DLLLOCAL void stopFromOwnWorker() {
        AutoLocker al(m);
        // the manager is still running: it waits for the calling worker before it ends
        assert(!stopped);
        ref();
        manager_ref = true;
        if (!cancel_count) {
            thread_counter.inc();
            cancel_count = true;
        }
        if (!stopflag) {
            detach = true;
            shutdown = true;
            stopflag = true;
            cond.signal();
        }
    }

    //! Stops the pool when its object ends; the caller releases the reference of the object afterwards
    /** In a child process created with fork() the pool is kept: its threads run only in the parent, so there is nothing
        to stop, and the destructor of the pool would wait for them without an end (see inForkedChild())
    */
    DLLLOCAL void objectEnded(ExceptionSink* xsink) {
        if (inForkedChild()) {
            ref();
        } else if (isOwnWorker()) {
            // a task of the pool released the last reference to the object: stopping the pool here would wait for the
            // worker running that task, so the manager thread stops it, as it would for a stop from another thread
            // (qore#6253)
            stopFromOwnWorker();
        } else {
            stop(xsink);
        }
    }

    //! Does what the destructor does for an object whose destructor is not run (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        objectEnded(xsink);
    }

    //! Reports a worker that could not be allocated, like reportWorkerStartFailure(), without allocating; \a m must
    //! be held
    DLLLOCAL void reportWorkerAllocationFailure(bool queued = false) {
        if (start_failure_reported) {
            return;
        }
        start_failure_reported = true;
        if (queued) {
            qore_stderr_printf("WARNING: ThreadPool %p: a worker thread could not be allocated (out of memory); "
                "the start is retried within %d ms\n", static_cast<void*>(this), retry_ms);
        } else {
            qore_stderr_printf("WARNING: ThreadPool %p: a worker thread could not be allocated (out of memory); the "
                "start is retried\n", static_cast<void*>(this));
        }
    }

    //! Reports a worker start that failed and clears \a xsink; \a m must be held
    /** The failure is handled by the pool, which starts the worker again later (see the ThreadPool class
        documentation), so it is not an unhandled exception: the first failure after a worker was started is reported
        as a warning on the standard error output that names the pool and the work that waits, and the failures of the
        retries are not reported again (qore#8063)

        @param xsink the exception of the failed start, which is cleared
        @param queued the number of queued tasks that wait for a worker, or 0 if the worker was an idle worker
    */
    DLLLOCAL void reportWorkerStartFailure(ExceptionSink* xsink, size_t queued);

#ifdef DEBUG
    //! test support (qore_test_thread_pool_fail_worker_starts()): makes the next \a count worker starts of the pool
    //! fail (THREAD-CREATION-FAILURE), as a thread or stack limit does (qore#8063)
    DLLLOCAL void dbgFailWorkerStarts(int count) {
        AutoLocker al(m);
        dbg_fail_worker_starts = count < 0 ? 0 : count;
        dbg_failed_worker_starts = 0;
    }

    //! test support (qore_test_thread_pool_fail_worker_allocations()): makes the next \a count allocations of a
    //! worker of the pool fail with std::bad_alloc, with the slot of the worker already taken
    DLLLOCAL void dbgFailWorkerAllocations(int count) {
        AutoLocker al(m);
        dbg_fail_worker_allocations = count < 0 ? 0 : count;
        dbg_failed_worker_starts = 0;
    }

    //! test support (qore_test_thread_pool_hold_slot_notification()): while \a hold is set, the pool's thread stays
    //! where it released its lock to notify other pools of a free slot, with the lock released
    DLLLOCAL void dbgHoldSlotNotification(bool hold) {
        AutoLocker al(m);
        dbg_hold_slot_notification = hold;
        dbg_slot_notification_cond.broadcast();
    }

    //! test support (qore_test_thread_pool_wait_slot_notification()): waits until the pool's thread is held by
    //! dbgHoldSlotNotification(), or until \a timeout_ms has passed
    DLLLOCAL bool dbgWaitSlotNotification(int64 timeout_ms) {
        AutoLocker al(m);
        while (!dbg_slot_notification_held) {
            if (dbg_slot_notification_cond.wait2(m, timeout_ms)) {
                return dbg_slot_notification_held;
            }
        }
        return true;
    }

    //! test support (qore_test_thread_pool_examined_tasks()): the number of queued tasks that the pool looked at to
    //! start workers
    DLLLOCAL int64 dbgExaminedTasks() {
        AutoLocker al(m);
        return dbg_examined_tasks;
    }

    //! test support (qore_test_thread_pool_hold_startup()): while true, the thread of a pool starts no worker until a
    //! task is queued
    DLLLOCAL static std::atomic<bool> dbg_hold_startup;

    //! returns true if the next allocation of a worker is to fail, and counts it as a failed start; \a m must be held
    DLLLOCAL bool dbgTakeWorkerAllocationFailure() {
        if (!dbg_fail_worker_allocations) {
            return false;
        }
        --dbg_fail_worker_allocations;
        ++dbg_failed_worker_starts;
        dbg_start_failure_cond.broadcast();
        return true;
    }

    //! test support (qore_test_thread_pool_wait_worker_start_failures()): waits until \a count worker starts have
    //! failed since dbgFailWorkerStarts() was called, or until \a timeout_ms has passed; when it returns true, the
    //! failures have been reported, as the pool's thread reports a failure before it releases \a m
    DLLLOCAL bool dbgWaitWorkerStartFailures(int count, int64 timeout_ms) {
        AutoLocker al(m);
        while (dbg_failed_worker_starts < count) {
            if (dbg_start_failure_cond.wait2(m, timeout_ms)) {
                return dbg_failed_worker_starts >= count;
            }
        }
        return true;
    }

    //! returns true, and counts it, if the next worker start is to fail (dbgFailWorkerStarts()); \a m must be held
    DLLLOCAL bool dbgTakeWorkerStartFailure() {
        if (!dbg_fail_worker_starts) {
            return false;
        }
        --dbg_fail_worker_starts;
        ++dbg_failed_worker_starts;
        dbg_start_failure_cond.broadcast();
        return true;
    }
#endif

    //! test support (qore_test_thread_pool_hold_dispatch()): in a debug build, the pool does not give its queued tasks
    //! to workers while \a hold is set, so that they stay queued until it stops and their cancel callbacks run
    DLLLOCAL void dbgHoldDispatch(bool hold) {
        AutoLocker al(m);
        dbg_hold_dispatch = hold;
        cond.signal();
    }

    //! does not return until the thread pool has been stopped, and, unless called by a cancel callback of the pool,
    //! until its queued tasks have been canceled and its task cancel callback released (see waitStopped())
    DLLLOCAL void stop(ExceptionSink* xsink = nullptr) {
        SafeLocker sl(m);
        if (!stopflag) {
            detach = true;
            shutdown = true;
            stopflag = true;
            cond.signal();
        }

        waitStopped(sl, xsink);
    }

    DLLLOCAL int stopWait(ExceptionSink* xsink) {
        SafeLocker sl(m);
        if (detach && !stopped) {
            xsink->raiseException("THREADPOOL-ERROR", "cannot call ThreadPool::stopWait() after ThreadPool::stop() " \
                "has been called since worker threads have been detached and can no longer be traced");
            return -1;
        }

        if (!shutdown) {
            shutdown = true;
            cond.signal();
        }

        waitStopped(sl, xsink);
        return 0;
    }

    //! Submits a task; see ThreadTask::ThreadTask() for \a count_module_cleanup and \a cd
    /** @param charge_sbx the sandbox manager of the code that submits the task, which the worker that starts for the
        task counts against, or nullptr if no sandbox governs the code
    */
    DLLLOCAL int submit(ResolvedCallReferenceNode* c, ResolvedCallReferenceNode* cc, ExceptionSink* xsink,
            bool count_module_cleanup = false, QoreValue cd = QoreValue(), QoreSandboxManager* charge_sbx = nullptr) {
        // optimistically create the task object outside the lock
        ThreadTaskHolder task(new ThreadTask(c, cc, count_module_cleanup, cd, charge_sbx), xsink);
        return submit(task, xsink);
    }

    //! Submits a task that was created in the current thread; it stays in \a task if it is refused
    DLLLOCAL int submit(ThreadTaskHolder& task, ExceptionSink* xsink) {
        // the sandbox that governs the submitting code, referenced here as the task can run and end, and release its own
        // reference, as soon as it is queued
        struct SubmitterSandbox {
            QoreSandboxManager* sm;

            SubmitterSandbox(QoreSandboxManager* sm) : sm(sm) {
                if (sm) {
                    sm->ref();
                }
            }

            ~SubmitterSandbox() {
                if (sm) {
                    sm->deref(nullptr);
                }
            }
        } submitter(task.get()->sandboxManager());
        // true if slots of a composition were taken and released again with the lock held
        bool released = false;
        int rc = submitUnlocked(task, submitter.sm, released, xsink);
        if (released) {
            qore_sandbox_manager_ops(submitter.sm).notifyThreadSlotReleased();
        }
        return rc;
    }

    //! Queues the task for submit(); takes \a m
    DLLLOCAL int submitUnlocked(ThreadTaskHolder& task, QoreSandboxManager* task_sbx, bool& released,
            ExceptionSink* xsink) {
        AutoLocker al(m);
        if (checkStopUnlocked("submit", xsink)) {
            return -1;
        }

        // a pool that has no worker reserves the slot of its first worker here when the submitting code is governed by
        // a sandbox, so that the sandbox thread limit raises THREAD-CREATION-FAILURE in the submitting code instead of
        // leaving the task in a pool that cannot start a worker; the code that the sandbox does not govern is never
        // refused, whatever sandbox the creator of the pool was governed by (qore#9437)
        // the node of the queue, allocated before a slot is reserved, so that queuing the task cannot fail after it
        q.push_back(task.get());
        if (task_sbx && !reserved_sbx && fh.empty() && ah.empty()) {
            if (qore_sandbox_manager_ops(task_sbx).acquireThreadSlotQuiet(xsink, released)) {
                q.pop_back();
                return -1;
            }
            task_sbx->ref();
            reserved_sbx = task_sbx;
        }
        task.release();
        // fewer threads wait without a task, which never ends the process
        (void)countServiceThreadsLocked();

        // Increment thread_counter at submit time (on the calling thread) so that
        // QoreProgramHelper::~QoreProgramHelper() waits for queued tasks before
        // program destruction. Decremented when the task completes or is cancelled.
        thread_counter.inc();

        // the pool is woken for every task: it can have a slot or a sandbox with a free slot that the tasks queued
        // before it do not have (qore#9437)
        cond.signal();

        return 0;
    }

    DLLLOCAL void threadCounts(int& idle, int& running) {
        AutoLocker al(m);
        idle = fh.size();
        running = ah.size();
    }

    DLLLOCAL int done(ThreadPoolThread* tpt) {
        // true if only threads that wait for work are left in a child process without a main thread
        bool process_ended = false;
        // true if the worker waits for the next task
        bool requeued = false;
        {
            AutoLocker al(m);
            // allow the thread to be removed from the active list by ThreadPool::worker() to avoid race conditions
            if (stopflag) {
                return 0;
            }

            tplist_t::iterator i = tpt->getPos();
            if (tpt->isDetached()) {
                // a worker that its task took out of the pool ends after the task, and releases its slot then
                dh.erase(i);
            } else {
                ah.erase(i);
            }

            // requeue thread if possible
            if (!tpt->isDetached()
                    && ((!maxidle && release_ms) || ((int)fh.size() < maxidle) || q.size() > fh.size())) {
                fh.push_back(tpt);
                if (waiting || (release_ms && (int)fh.size() > minidle))
                    cond.signal();
                requeued = true;
                process_ended = countServiceThreadsLocked();
            }
        }
        if (process_ended) {
            endChildProcess();
        }
        if (requeued) {
            return 0;
        }
        // the thread leaves the pool and ends: it releases its slot, and wakes the pools waiting for one, when it ends
        // (ThreadPoolThread::releaseSlot()), without any lock
        return -1;
    }

    DLLLOCAL void worker(ExceptionSink* xsink);

    //! Ends the child process after countServiceThreadsLocked() returned true; called without a lock
    /** Returns only if another thread ends the process already
    */
    DLLLOCAL static void endChildProcess();

    //! Takes the worker running the current task out of the pool; see ThreadPool::detachCurrentThread()
    /** @return true if the current thread is a worker of this pool and is detached from it (or already was), false
        if it is not a worker of this pool, or if the pool is stopping
    */
    DLLLOCAL bool detachCurrentThread();

    //! Wakes the pools waiting for a slot of the given sandbox manager after a slot of it was released
    /** Must be called without any pool lock held, as it takes the lock of each waiting pool; called by
        QoreSandboxManager::releaseThreadSlot() and by pools after a quiet release.
    */
    /** @param sm the manager whose slot was released
        @param except a pool not to wake, or nullptr
    */
    DLLLOCAL static void notifySlotReleased(QoreSandboxManager* sm, const AbstractPrivateData* except = nullptr);

    //! Returns the Qore values held by the pool (callbacks, queued tasks, and running tasks) for the sandbox
    //! trusted-value check, or nullptr if the pool is bound to a sandbox, a task has a sandbox context, or
    //! allocation fails
    DLLLOCAL QoreListNode* getValuesForCheck() {
        ExceptionSink xs;
        ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
        if (sbx || inForkedChild()) {
            return nullptr;
        }
        // Lock order: ThreadPool::m -> ThreadPoolThread::m; never held while running tasks or callbacks.
        AutoLocker al(m);
        try {
            ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
            if (task_cancel_cb) {
                rv->push(task_cancel_cb->refSelf(), nullptr);
            }
            if (task_error_cb) {
                rv->push(task_error_cb->refSelf(), nullptr);
            }
            for (const ThreadTask* t : q) {
                if (t && !t->appendValuesForCheck(**rv)) {
                    return nullptr;
                }
            }
            for (ThreadPoolThread* tpt : ah) {
                if (tpt && !tpt->appendTaskValuesForCheck(**rv)) {
                    return nullptr;
                }
            }
            return rv.release();
        } catch (std::bad_alloc&) {
            return nullptr;
        }
    }
};

DLLLOCAL inline QoreListNode* qore_thread_pool_check_values(AbstractPrivateData* pd) {
    return static_cast<ThreadPool*>(pd)->getValuesForCheck();
}

#endif
