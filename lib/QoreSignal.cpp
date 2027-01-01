/*
    QoreSignal.cpp

    Qore programming language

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
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/SystemEnvironment.h>
#include "qore/intern/QoreSignal.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreDiagnosticOutput.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreSignalManager> QSM_storage;
QoreSignalManager& QSM = QSM_storage.value;

// SIGINT handler
struct sigaction sa_int;

// True if the process was started with the signal ignored, as SIGHUP with nohup: it stays ignored (see init())
static bool sighup_ignored_at_start = false;
static bool sigterm_ignored_at_start = false;

//! Returns True if the signal was ignored when the process started
static bool wasIgnoredAtStart(int sig, const struct sigaction& sa) {
    return sa.sa_handler == SIG_IGN && (sig == SIGHUP || sig == SIGTERM);
}

static int qore_sigmask(int how, const sigset_t* set, sigset_t* oset) {
    return pthread_sigmask(how, set, oset);
}

//! Returns the set of signals that the signal thread waits for
/** Every signal that a Qore thread has blocked must reach the signal thread, or its default action never runs.  The
    other threads have them blocked, and the signal thread has only the signals in \c mask blocked, so that any other
    signal is delivered to it with its usual disposition.

    On macOS that does not hold while the thread waits: sigwait() blocks every signal that is not in its set for the
    duration of the wait, so a signal that no thread waits for stays pending for ever, and a process that gets \c SIGTERM
    or \c SIGUSR1 does not end.  So on macOS the thread waits for those signals too, and runs their disposition when it
    receives them (see signal_handler_thread()).  A signal that a module manages is left to the module.
*/
void QoreSignalManager::getWaitMask(sigset_t& wait_mask) {
#ifdef __APPLE__
    setMask(wait_mask);
    sigdelset(&wait_mask, SIGKILL);
    sigdelset(&wait_mask, SIGSTOP);
    for (const auto& i : fmap) {
        sigdelset(&wait_mask, i.first);
    }
    for (int sig = 1; sig < QORE_SIGNAL_MAX; ++sig) {
        if (sigismember(&mask, sig) == 1) {
            sigaddset(&wait_mask, sig);
        }
    }
#else
    memcpy(&wait_mask, &mask, sizeof(sigset_t));
#endif
}

void QoreSignalHandler::init() {
    funcref = 0;
    status = SH_OK;
    release_tid = -1;
}

// called outside the signal lock
void QoreSignalHandler::runHandler(const ResolvedCallReferenceNode& callback, int sig, ExceptionSink* xsink) {
    // create signal number argument
    ReferenceHolder<QoreListNode> args(new QoreListNode(bigIntTypeInfo), xsink);
    args->push(sig, nullptr);
    callback.invoke(*args, xsink).discard(xsink);
}

//! the signal that ends a blocked open(), or 0; set while the library is initialized or by the embedding application
static std::atomic<int> open_signal{0};

//! the copy of the name for the current open() of the thread; volatile, as the signal handler reads it
static thread_local constinit volatile char* volatile open_name = nullptr;

void qore_set_open_name(volatile char* name) {
    open_name = name;
    // the handler runs in this thread: only the compiler must not move the stores around the open()
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

int qore_get_open_signal() {
    return open_signal.load(std::memory_order_acquire);
}

extern "C" {
//! ends the open() of the thread: before the call, it finds an empty name (ENOENT); in the call, it returns EINTR
/** Async-signal-safe: it changes no errno and touches only data of its own thread, which exists since
    qore_set_open_name() was called.  Without an open(), it does nothing.
*/
static void qore_open_signal_handler(int) {
    volatile char* name = open_name;
    if (name) {
        *name = '\0';
    }
}
}

int qore_open_signal_init() {
    int sig = open_signal.load(std::memory_order_acquire);
    if (sig) {
        return sig;
    }
    int first = SIGURG;
    int last = SIGURG;
#if defined(__linux__) && defined(SIGRTMIN)
    first = SIGRTMIN + 2;
    last = SIGRTMAX;
#endif
    for (sig = first; sig <= last; ++sig) {
        struct sigaction old;
        // a signal that another component of the process handles, or that the process was started with ignored, is
        // left to it
        if (sigaction(sig, nullptr, &old) || (old.sa_flags & SA_SIGINFO) || old.sa_handler != SIG_DFL) {
            continue;
        }
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = qore_open_signal_handler;
        sigemptyset(&sa.sa_mask);
        // SA_ONSTACK: threads of other runtimes (ex: the JVM) can have small stacks; SA_RESTART: a call of another
        // kind is not disturbed.  An open() that is started again reads the emptied name
        sa.sa_flags = SA_RESTART | SA_ONSTACK;
        if (!sigaction(sig, &sa, nullptr)) {
            open_signal.store(sig, std::memory_order_release);
            return sig;
        }
    }
    return 0;
}

void qore_open_signal_del() {
    int sig = open_signal.exchange(0, std::memory_order_acq_rel);
    if (sig) {
        struct sigaction sa;
        // a handler that another component of the process has set since is left to it
        if (sigaction(sig, nullptr, &sa) || (sa.sa_flags & SA_SIGINFO) || sa.sa_handler != qore_open_signal_handler) {
            return;
        }
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = SIG_DFL;
        sigemptyset(&sa.sa_mask);
        sigaction(sig, &sa, nullptr);
    }
}

QoreSignalManager::QoreSignalManager() : is_enabled(false), tid(-1), block(false), waiting(0), num_handlers(0),
        thread_running(false), cmd(C_None), thread_joinable(false) {
    //printd(5, "QoreSignalManager::QoreSignalManager() QORE_SIGNAL_MAX: %d\n", QORE_SIGNAL_MAX);
    sigemptyset(&mask);
    sigemptyset(&default_wait_mask);
    sigemptyset(&thread_mask);
    sigemptyset(&ignored_with_handler);
    // initilize handlers
    for (int i = 0; i < QORE_SIGNAL_MAX; ++i) {
        handlers[i].init();
    }
}

namespace {
//! the signals raised synchronously in the thread that executes a faulting instruction
const int sync_fault_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};
}

void QoreSignalManager::setMask(sigset_t& mask) {
    // block all signals
    sigfillset(&mask);
#ifdef PROFILE
    // do not block SIGPROF if profiling is enabled
    sigdelset(&mask, SIGPROF);
    if (!is_enabled) {
        fmap[SIGPROF] = "QORE (system profiling)";
    }
#endif
    // do not block SIGALRM or SIGCHLD on UNIX platforms (any platform that supports signals)
    sigdelset(&mask, SIGALRM);
    sigdelset(&mask, SIGCHLD);
    // Signals raised synchronously by a fault in the thread that executes the faulting instruction must never be
    // blocked or caught by the library: a blocked fault signal cannot be delivered, so the thread executes the
    // faulting instruction again and again for ever - a stack overflow onto a guard page (SIGBUS on macOS), a
    // trap instruction or an arithmetic fault hangs the process instead of terminating it.  Other components in the
    // process also rely on handling them themselves (the JVM uses SIGSEGV for implicit null checks, for example), so
    // they are left entirely to the OS and to any handler installed in the process.
    for (int sig : sync_fault_signals) {
        sigdelset(&mask, sig);
    }
    // the signal that ends a blocked open() is sent to the thread in it, so no thread blocks it
    if (int sig = qore_get_open_signal()) {
        sigdelset(&mask, sig);
        if (!is_enabled) {
            fmap[sig] = "QORE (signal to end a blocked open())";
        }
    }
    if (!is_enabled) {
        // here we set signal that cannot be managed by Qore code
        fmap[QORE_STATUS_SIGNAL] = QORE_STATUS_SIGNAL_DESC;
        fmap[SIGALRM] = "QORE (SIGALRM for sleep()/usleep())";
        fmap[SIGCHLD] = "QORE (SIGCHLD for system())";
        fmap[SIGSEGV] = "OS (SIGSEGV cannot be handled by Qore code)";
        fmap[SIGBUS] = "OS (SIGBUS cannot be handled by Qore code)";
        fmap[SIGILL] = "OS (SIGILL cannot be handled by Qore code)";
        fmap[SIGFPE] = "OS (SIGFPE cannot be handled by Qore code)";
        fmap[SIGTRAP] = "OS (SIGTRAP cannot be handled by Qore code)";
    }
}

/** When new threads are created, they inherit their signal mask from the creating thread
 */
void QoreSignalManager::init(bool disable_signal_mask) {
    // set SIGPIPE to ignore
    struct sigaction sa;
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    // ignore SIGPIPE signals
    sigaction(SIGPIPE, &sa, nullptr);

    // get SIGINT handler
    sigaction(SIGINT, &sa, &sa_int);
    sigaction(SIGINT, &sa_int, nullptr);

    // a signal that ends the process without a handler stays ignored if it was ignored when the process started
    struct sigaction sa_start;
    if (!sigaction(SIGHUP, nullptr, &sa_start)) {
        sighup_ignored_at_start = wasIgnoredAtStart(SIGHUP, sa_start);
    }
    if (!sigaction(SIGTERM, nullptr, &sa_start)) {
        sigterm_ignored_at_start = wasIgnoredAtStart(SIGTERM, sa_start);
    }

    if (!disable_signal_mask) {
        qore_open_signal_init();
        setMask(mask);
        thread_mask = mask;
        is_enabled = true;

        qore_sigmask(SIG_SETMASK, &mask, 0);

        // set up default handler mask
        // NOTE: SIGSEGV is deliberately not included; the signal thread must not wait for it, as sigwait() in
        // the signal thread would consume a SIGSEGV delivered to the process and no Qore-language handler can
        // be set for it in any case (it is reserved), so it would simply be ignored, and any handler installed
        // by another component in the process (ex: the JVM) would never see it
        // NOTE: SIGCHLD is not included either.  No Qore-language handler can be set for it (it is reserved), so the
        // signal thread would discard every SIGCHLD it accepts.  A process-directed SIGCHLD is delivered to one
        // thread only, and a thread waiting for it with sigwait() is chosen like a thread that has it unblocked (on
        // macOS, the first such thread in creation order, which is the signal thread whenever the main thread has
        // SIGCHLD blocked, as while it runs a signal handler), so the signal thread took SIGCHLD from every component
        // that watches the end of its children through it (ex: Boost.Asio in the process module), and a child whose
        // SIGCHLD was taken was never seen to end.  SIGCHLD is unblocked in all threads (see setMask()) and its
        // default action is to ignore it, so it needs no thread to wait for it.  SIGALRM stays: its default action
        // ends the process.
        sigemptyset(&mask);
        sigaddset(&mask, QORE_STATUS_SIGNAL);
        sigaddset(&mask, SIGALRM);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGHUP);
        sigaddset(&mask, SIGTERM);
        default_wait_mask = mask;
        sys_fmap = fmap;

        ExceptionSink xsink;
        if (start_signal_thread(&xsink)) {
            xsink.handleExceptions();
            _Exit(1);
        }
    }
}

void QoreSignalManager::blockThreadSignals(sigset_t* old) const {
    sigset_t set = thread_mask;
    for (const auto& i : fmap) {
        // the library's own reserved signals stay in the set as they are in the mask of its threads
        sig_map_t::const_iterator si = sys_fmap.find(i.first);
        if (si == sys_fmap.end() || si->second != i.second) {
            sigdelset(&set, i.first);
        }
    }
    qore_sigmask(SIG_BLOCK, &set, old);
}

void QoreSignalManager::setThreadMask(sigset_t* old) const {
    qore_sigmask(SIG_SETMASK, &thread_mask, old);
}

void QoreSignalManager::del() {
    //printd(5, "QoreSignalManager::del() start\n");
    SafeLocker sl(&mutex);
    if (!enabled())
        return;

    is_enabled = false;

    ExceptionSink xsink;
    bool changed = false;

    // remove all signal handlers to ensure that all Programs are dereferenced
    for (int i = 0; i < QORE_SIGNAL_MAX; ++i) {
        if (i == QORE_STATUS_SIGNAL || !handlers[i].isSet())
            continue;
        sigdelset(&mask, i);
        changed = true;
    }
    if (changed) {
        reload();

        for (int i = 0; i < QORE_SIGNAL_MAX; ++i) {
            if (!handlers[i].isSet())
                continue;

            // a handler whose callback is running, including one already removed while it runs, is released by
            // the signal thread when the callback returns
            if (handlers[i].status != QoreSignalHandler::SH_OK) {
                handlers[i].status = QoreSignalHandler::SH_Delete;
            } else {
                // must be called in the signal lock
                CodePgm old = handlers[i].take();
                qore_program_private::delSignal(*old.pgm, i);
                --num_handlers;
                assert(num_handlers >= 0);
                sl.unlock();
                old.del(&xsink);
                sl.lock();
            }
        }
    }

    // can be called if it's already stopped...
    stop_signal_thread_unlocked();
    sl.unlock();
    wait_signal_thread_stopped();
    assert(!num_handlers);
    //printd(5, "QoreSignalManager::del() all handlers deleted\n");
}

// must only be called inside the lock
void QoreSignalManager::reload() {
    cmd = C_Reload;
    if (thread_running) {
        if (tid != ::q_gettid()) {
            wake_signal_thread_unlocked();
            // unlock lock and wait for condition
            while (cmd == C_Reload && thread_running) {
                cond.wait(mutex);
            }
        } else {
            // called from a signal handler running on the signal thread: update this thread's signal mask right away
            // so a newly handled signal sent before the handler returns stays pending for sigwait() instead of running
            // its default action, and a removed signal is unblocked at once; C_Reload still refreshes c_mask and
            // wait_mask when the handler returns to the signal loop (qore#10233)
            qore_sigmask(SIG_SETMASK, &mask, nullptr);
        }
    }
}

// Must be called with mutex held. A security policy can deny even a signal sent to another thread of this
// process. The command is already recorded under the lock; a timed wait lets the receiver observe it without
// relying on that signal. On platforms without timed signal waits, report the fatal failure instead of hanging.
#if defined(__linux__) && defined(SIGRTMIN)
int qore_get_status_signal() {
    // determined once: SIGRTMIN can rise after the start of the process if the C library hands out real-time
    // signals, and the signal thread must keep waiting for the signal that is sent
    static const int status_signal = SIGRTMIN + 1;
    return status_signal;
}
#endif

void QoreSignalManager::wake_signal_thread_unlocked() {
    int rc = pthread_kill(ptid, QORE_STATUS_SIGNAL);
#if defined(__linux__) && defined(SIGRTMIN) && defined(HAVE_SIGTIMEDWAIT)
    // the wake-up is a real-time signal, which is queued: EAGAIN means that the process's queue of pending real-time
    // signals is full (RLIMIT_SIGPENDING); the command is recorded under the lock, and the timed signal wait of the
    // signal thread (below) sees it without the signal, so it is not reported
    if (rc == EAGAIN) {
        // every change of signal handling waits for the signal thread's timed wait then; noted in debug builds
        printd(1, "QoreSignalManager::wake_signal_thread_unlocked(): the real-time signal queue is full (EAGAIN); "
            "the signal thread sees the command at its next timed wait\n");
        return;
    }
#endif
    if (rc) {
#ifdef HAVE_SIGTIMEDWAIT
        qore_stderr_printf("Qore signal manager: internal wakeup failed: %s; using timed signal wait\n", strerror(rc));
#else
        qore_stderr_printf("Qore signal manager: internal wakeup failed: %s\n", strerror(rc));
        _Exit(1);
#endif
    }
}

void QoreSignalManager::stop_signal_thread_unlocked() {
    QORE_TRACE("QoreSignalManager::stop_signal_thread_unlocked()");

    printd(5, "QoreSignalManager::stop_signal_thread_unlocked() pid: %d, thread_running: %d\n", getpid(),
        thread_running);

    cmd = C_Exit;
    if (thread_running) {
        wake_signal_thread_unlocked();
    }
}

void QoreSignalManager::stop_signal_thread() {
    QORE_TRACE("QoreSignalManager::stop_signal_thread()");

    SafeLocker sl(&mutex);
    stop_signal_thread_unlocked();

    // wait for thread to exit (may be already gone)
    sl.unlock();
    wait_signal_thread_stopped();
}

bool QoreSignalManager::stopForExit() {
    SafeLocker sl(mutex);
    // A callback may be waiting for the exiting application thread. Do not join it or run its cleanup here.
    if (handler_running) {
        return false;
    }
    stop_signal_thread_unlocked();
    sl.unlock();
    wait_signal_thread_stopped();
    return true;
}

void QoreSignalManager::wait_signal_thread_stopped() {
    qore_counter_ops(tcount).waitForZero();

    bool join = false;
    pthread_t join_ptid;
    {
        AutoLocker al(&mutex);
        if (thread_joinable) {
            join_ptid = ptid;
            thread_joinable = false;
            join = true;
        }
    }

    if (join && !pthread_equal(join_ptid, pthread_self())) {
#ifdef DEBUG
        int rc =
#endif
            pthread_join(join_ptid, nullptr);
#ifdef DEBUG
        if (rc) {
            printd(0, "pthread_join() returned %d: %s\n", rc, strerror(rc));
        }
        assert(!rc);
#endif
    }
}

#ifdef DEBUG
std::atomic<void (*)()> qore_qsm_block_wait_hook{nullptr};
#endif

void QoreSignalManager::waitForBlockUnlocked() {
    while (block) {
        ++waiting;
#ifdef DEBUG
        if (void (*hook)() = qore_qsm_block_wait_hook.load()) {
            hook();
        }
#endif
        cond.wait(&mutex);
        --waiting;
    }
}

void QoreSignalManager::preFork() {
    SafeLocker sl(&mutex);
    if (!enabled()) {
        return;
    }

    // if another block is already in progress then wait for it to complete
    waitForBlockUnlocked();
    // also if the signal thread does not run: no other thread can set a handler, and so start the signal thread, before
    // postFork() is called
    block = true;
    block_tid = ::q_gettid();
    block_restart = running();
    if (!block_restart) {
        return;
    }
    stop_signal_thread_unlocked();

    // wait for thread to exit (may be already gone)
    sl.unlock();
    wait_signal_thread_stopped();

    printd(5, "QoreSignalManager::preFork() pid: %d signal handling thread stopped\n", getpid());
}

void QoreSignalManager::postFork(bool new_process, ExceptionSink *xsink) {
    if (!enabled()) {
        return;
    }

    AutoLocker al(mutex);
    // set by this thread in preFork(); the child has it from the process that it is a copy of
    assert(block);
    bool restart = block_restart;
    // the block is lifted under the lock, and the threads that wait for it are woken; in the child they do not exist
    // (see forkChild())
    block = false;
    block_restart = false;
    block_tid = -1;
    if (waiting) {
        cond.broadcast();
    }

    // set new default signal mask for new process
#if !defined(__linux__) && !defined(__APPLE__)
    if (new_process) {
        // do not start signal thread after a fork(), pthread_create() is not async-signal safe
        is_enabled = false;
        // enable all signals
        sigset_t new_mask;
        sigemptyset(&new_mask);
        sigprocmask(SIG_SETMASK, &new_mask, 0);
        return;
    }
#endif

    printd(5, "QoreSignalManager::postFork() pid: %d, new_process: %d, restart: %d\n", getpid(), new_process,
        restart);

    // Only the thread that preFork() stopped is started again.  It did not run in a child that native code created with
    // fork(): the calling thread can have every signal unblocked there, and would take a signal that has a handler.  It
    // is started with the next signal handler, which blocks the signals first (see setHandler()).
    if (restart) {
        start_signal_thread(xsink);
    }
}

void QoreSignalManager::forkPrepare() {
    mutex.lock();
    qore_counter_ops(tcount).lockForFork();
}

void QoreSignalManager::forkParent() {
    qore_counter_ops(tcount).unlockForFork();
    mutex.unlock();
}

void QoreSignalManager::forkChild(int fork_tid) {
    // the threads that waited for the lock, the block or the signal thread do not exist in the child
    waiting = 0;
    idle_waiting = 0;
    if (block && block_tid != fork_tid) {
        // another thread's fork() set the block; its postFork() does not run in the child
        block = false;
        block_tid = -1;
        block_restart = false;
    }
    int signal_threads = 0;
    if (thread_running && fork_tid == tid) {
        // fork() was called by the signal thread itself, which goes on in the child
        signal_threads = 1;
    } else if (thread_running || tid != -1) {
        // the signal thread does not exist in the child (fork() was not called by Qore's fork(), which stops it); it
        // is started again with the next signal handler (see setHandler())
        thread_running = false;
        tid = -1;
        thread_joinable = false;
        cmd = C_None;
        handler_running = false;
        for (int i = 0; i < QORE_SIGNAL_MAX; ++i) {
            if (handlers[i].status == QoreSignalHandler::SH_InProgress) {
                // the handler was running in the signal thread
                handlers[i].status = QoreSignalHandler::SH_OK;
            }
            // no thread of the child waits to release a handler
            handlers[i].release_tid = -1;
        }
    }
    // the counter's lock and the mutex are held by this thread since forkPrepare(): released, so that the releases are
    // seen (by ThreadSanitizer, which otherwise considers them held by this thread for the rest of the child's life;
    // issue #6817), as QoreForkThreadLock::child() does
    qore_counter_ops(tcount).releaseAfterFork(signal_threads);
    qore_condition_ops(cond).reinitAfterFork();
    mutex.unlock();
}

namespace {
//! the fork handler of the signal manager (see QoreForkHandlers.h)
class QoreSignalManagerForkHandler : public QoreForkHandler {
public:
    QoreSignalManagerForkHandler() : QoreForkHandler(QFLR_SIGNAL_MANAGER, "signal_manager") {
    }

    void prepare() noexcept override {
        QSM.forkPrepare();
    }

    void parent() noexcept override {
        QSM.forkParent();
    }

    void child() noexcept override {
        QSM.forkChild(qore_fork_get_tid());
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<QoreSignalManagerForkHandler> qsm_fork_handler;
}

void QoreSignalManager::signal_handler_thread() {
    register_thread(tid, ptid, 0);

    printd(5, "QoreSignalManager::signal_handler_thread() pid: %d, signal handler thread started (TID %d) "
        "&ptid: %p\n", getpid(), tid, &ptid);

    // Only the runner's direct child reports a termination. Helpers started by the test inherit the
    // environment and may intentionally terminate without adding anything to their captured stderr.
    const QoreEnvironmentValue runner_pid("QORE_TEST_SIGNAL_PARENT");
    const bool trace_termination = runner_pid && runner_pid.str() == std::to_string(getppid());

    sigset_t c_mask;
    // the signals to wait for; see getWaitMask()
    sigset_t wait_mask;
    int sig;
    {
        ExceptionSink xsink;

        // acquire lock to copy signal mask
        SafeLocker sl(&mutex);

        // reload copy of the signal mask for the sigwait command
        memcpy(&c_mask, &mask, sizeof(sigset_t));
        getWaitMask(wait_mask);
        // block only signals we are catching in this thread
        qore_sigmask(SIG_SETMASK, &c_mask, 0);

        while (true) {
            if (cmd != C_None) {
                //printd(5, "QoreSignalManager::signal_handler_thread() cmd: %d\n", cmd);
                sig_cmd_e c = cmd;
                cmd = C_None;
                // check command
                if (c == C_Exit)
                    break;
                if (c == C_Reload) {
                    //printd(5, "QoreSignalManager::signal_handler_thread() C_Reload called:\n");
                    memcpy(&c_mask, &mask, sizeof(sigset_t));
                    getWaitMask(wait_mask);
                    // block only signals we are catching in this thread
                    qore_sigmask(SIG_SETMASK, &c_mask, 0);
                    // confirm that the mask has been updated so updates are atomic
                    // Concurrent handler changes can share this reload; release every caller whose
                    // predicate is now satisfied, not just one waiter.
                    cond.broadcast();
                }
            }

            // The bounded wait is also the independent wakeup path for a denied pthread_kill(). This is a
            // runtime management thread, not a cancellable program thread: exit/reload use cmd under mutex.
            sl.unlock();

#ifdef HAVE_SIGTIMEDWAIT
            const struct timespec timeout = {0, 500000000};
#ifdef __linux__
            siginfo_t info;
            sig = sigtimedwait(&wait_mask, trace_termination ? &info : nullptr, &timeout);
#else
            sig = sigtimedwait(&wait_mask, nullptr, &timeout);
#endif
            int wait_error = sig < 0 ? errno : 0;
#else
            int wait_error = sigwait(&wait_mask, &sig);
#endif

            // reacquire lock to check command and handler status
            sl.lock();
            if (wait_error) {
                if (wait_error == EINTR
#ifdef HAVE_SIGTIMEDWAIT
                        || wait_error == EAGAIN
#endif
                        ) {
                    continue;
                }
                qore_stderr_printf("Qore signal manager: signal wait failed: %s\n", strerror(wait_error));
                _Exit(1);
            }

            // on macOS, sigwait() succeeds without a signal when two signals arrive together
            if (!sig) {
                continue;
            }

            //printd(5, "sigwait() sig: %d (cmd: %d) set: %d\n", sig, cmd, handlers[sig].isSet());
            // Exit wins even if a user signal, rather than the internal wakeup, ended the wait. Once
            // stopForExit() has observed an idle thread, no new callback may start before the join.
            if (cmd == C_Exit || (sig == QORE_STATUS_SIGNAL && cmd != C_None)) {
                continue;
            }

            //printd(5, "signal %d received (handler: %d)\n", sig, handlers[sig].isSet());
            if (!handlers[sig].isSet()) {
                if (sig == SIGINT) {
                    if (sa_int.sa_handler == SIG_IGN) {
                        continue;
                    }
                    if (sa_int.sa_handler == SIG_DFL) {
                        // run the default action by raising the signal with the default setup
                        struct sigaction sa;
                        sa.sa_handler = SIG_DFL;
                        sigemptyset(&sa.sa_mask);
                        sa.sa_flags = SA_RESTART;
                        sigaction(SIGINT, &sa, nullptr);
                        // remove from the signal mask for sigwait
                        sigdelset(&c_mask, SIGINT);
                        qore_sigmask(SIG_SETMASK, &c_mask, 0);
                        raise(sig);
                    } else {
                        assert(sa_int.sa_handler);
                        handler_running = true;
                        sl.unlock();
                        (*sa_int.sa_handler)(SIGINT);
                        sl.lock();
                        setHandlerIdleUnlocked();
                    }
                } else if (sig == SIGTERM || sig == SIGHUP) {
                    // ends the process, with or without a handler that was removed, unless the process was started
                    // with the signal ignored, as with nohup
                    if (!(sig == SIGTERM ? sigterm_ignored_at_start : sighup_ignored_at_start)) {
                        if (trace_termination) {
                            const char* name = sig == SIGTERM ? "SIGTERM" : "SIGHUP";
#if defined(__linux__) && defined(HAVE_SIGTIMEDWAIT)
                            // Only user-generated signals identify a sending process.
                            if ((info.si_code == SI_USER || info.si_code == SI_QUEUE || info.si_code == SI_TKILL)
                                    && info.si_pid > 0) {
                                qore_stderr_printf("TEST SIGNAL: terminated by signal (%s): pid %ld received %s "
                                    "from pid %ld uid %lu; exiting %d\n", info.si_pid == getpid() ? "self" : "external",
                                    (long)getpid(), name, (long)info.si_pid, (unsigned long)info.si_uid, 128 + sig);
                            } else
#endif
                            {
                                qore_stderr_printf("TEST SIGNAL: terminated by signal: pid %ld received %s; "
                                    "exiting %d\n", (long)getpid(), name, 128 + sig);
                            }
                        }
                        qore_exit_process(128 + sig);
                    }
                } else if (sigismember(&default_wait_mask, sig) != 1) {
                    // only on macOS: a signal that the thread waits for only to run its disposition, which it does as
                    // it runs outside of the wait; see getWaitMask()
                    handler_running = true;
                    sl.unlock();
                    raise(sig);
                    sl.lock();
                    setHandlerIdleUnlocked();
                }
                continue;
            }

            // set in progress status while in the lock
            assert(handlers[sig].status == QoreSignalHandler::SH_OK);
            handlers[sig].status = QoreSignalHandler::SH_InProgress;
            handler_running = true;

            {
                // The callback and its Program are referenced while the lock is held and stay referenced while the
                // callback runs: the callback itself or another thread can replace the handler in the meantime,
                // which releases the references the handler holds
                ReferenceHolder<QoreProgram> pgm(handlers[sig].refProgram(), &xsink);
                ReferenceHolder<ResolvedCallReferenceNode> callback(handlers[sig].refCallback(), &xsink);
                // the options of the code that set the handler, copied in the lock as the handler can be replaced
                QoreThreadRuntimeParseOptions handler_po = handlers[sig].po;

                // unlock to run handler code
                sl.unlock();

                {
                    // the handler's thread-local data in the Program's family is created when the handler first
                    // saves data
                    // the handler runs with the options of the code that set it (qore#6208), installed before the
                    // Program is entered, whose thread entry handler and initialization run then
                    QoreThreadRuntimeParseOptionsHelper po_helper(&handler_po);
                    ProgramThreadCountContextHelper tch(&xsink, *pgm, true);
                    if (!xsink) {
                        QoreSignalHandler::runHandler(**callback, sig, &xsink);
                    }
                    // a callback whose handler was replaced while it ran is destroyed here, in its Program's context
                    callback = nullptr;
                }
#ifdef DEBUG
                // test hook: the callback has left its Program, which can be deleted now, while the handler is still
                // in progress (see dbgHoldAfterCallback())
                {
                    AutoLocker al(&mutex);
                    if (dbg_hold_armed) {
                        dbg_hold_armed = false;
                        dbg_held = true;
                        cond.broadcast();
                        int64 deadline = q_get_monotonic_us() / 1000 + 30000;
                        while (!idle_waiting) {
                            int64 left = deadline - q_get_monotonic_us() / 1000;
                            if (left <= 0) {
                                break;
                            }
                            cond.wait(&mutex, static_cast<int>(left));
                        }
                        dbg_held = false;
                    }
                }
#endif

                // the exceptions of the handler are reported first: the destructors of their values can save
                // thread-local data and set thread resources, which are released below
                xsink.handleExceptions();

                // delete thread-local storage and cleanup thread resources: the next handler finds none of them
                end_signal_thread();

                // released before the lock is reacquired: when the handler was replaced by one of another Program,
                // this can be the last reference, and the Program's destruction removes its signal handlers
                pgm = nullptr;
            }

            // consume exceptions and reset exception sink
            xsink.handleExceptions();

            // reacquire lock to check handler status
            sl.lock();

            // SH_InProgress: normal, no external mutation — reset and continue
            // SH_OK: setHandler() replaced the handler (and reset status) while we ran — continue
            // SH_Delete: removeHandler() (and no replacement) — proceed to cleanup
            if (handlers[sig].status != QoreSignalHandler::SH_Delete) {
                handlers[sig].status = QoreSignalHandler::SH_OK;
                setHandlerIdleUnlocked();
                continue;
            }

            assert(handlers[sig].status == QoreSignalHandler::SH_Delete);
            int release_tid = handlers[sig].release_tid;
            handlers[sig].release_tid = -1;
            CodePgm old = handlers[sig].take();
            qore_program_private::delSignal(*old.pgm, sig);
            --num_handlers;
            assert(num_handlers >= 0);
            if (release_tid != -1) {
                // a thread that removes the handlers of the Program waits for this callback, and releases the handler
                // itself: it is deleting the Program, which this thread cannot enter any more, so the destructors that
                // the release runs would fail here with PROGRAM-ERROR (issue #5766)
                released_handlers.emplace_back(release_tid, old);
                setHandlerIdleUnlocked();
                continue;
            }
            sl.unlock();
            old.del(&xsink);
            // an exception raised by a destructor while the handler is released is reported here; left in the
            // exception sink, it would prevent the next callback from running
            xsink.handleExceptions();
            // the next handler does not find what these destructors stored
            end_signal_thread();
            sl.lock();
            setHandlerIdleUnlocked();
        }

        thread_running = false;
        cond.broadcast();
        tid = -1;
        sl.unlock();
    }

    printd(5, "QoreSignalManager::signal_handler_thread() pid: %d signal handler thread terminating\n", getpid());

    // delete internal thread data structure
    delete_signal_thread();

    // run thread cleanup handlers
    qore_thread_cleanup_list_ops(tclist).exec();

    // clean up thread-local storage before exiting (issue #5085)
    qore_thread_local_storage_cleanup();

    // a handler can have used OpenSSL; native code can call fork() while the thread ends
#ifdef DEBUG
    qore_dbg_openssl_signal_thread_ends();
#endif
    q_end_openssl_thread();

    qore_counter_ops(tcount).dec();

    //fprintf(stderr, "signal handler thread stopped (count: %d) &ptid: %p\n", tcount.getCount(), &ptid);
    //fflush(stderr);
    pthread_exit(0);
}

extern "C" void *sig_thread(void *x) {
    QSM.signal_handler_thread();
    return 0;
}

#ifdef DEBUG
std::atomic<int> qore_qsm_fail_thread_starts{0};
#endif

int QoreSignalManager::startSignalThreadForHandlerUnlocked(ExceptionSink* xsink) {
    if (thread_running) {
        return 0;
    }
    // Before the thread is started, so that a signal that comes from now on waits for it.  In a child that native code
    // created with fork(), the calling thread can have every signal unblocked (as after Python's os.fork() in module
    // python, which empties the mask): it would take a signal with a handler, whose default action ends the process.
    // Threads of the child that were started before have the mask that they inherited: they are not changed here, so
    // a handler must be set before they are started.
    sigset_t old;
    blockThreadSignals(&old);
    int rc = start_signal_thread(xsink);
    if (rc) {
        qore_sigmask(SIG_SETMASK, &old, nullptr);
    }
    return rc;
}

int QoreSignalManager::start_signal_thread(ExceptionSink *xsink) {
    printd(5, "QoreSignalManager::start_signal_thread() pid: %d, start_signal_thread() called\n", getpid());
    tid = get_signal_thread_entry();
    assert(!tid);

    thread_running = true;
    tcount.inc();
    assert(tcount.getCount() == 1);

    int rc;
#ifdef DEBUG
    if (qore_qsm_fail_thread_starts.load() > 0) {
        --qore_qsm_fail_thread_starts;
        rc = EAGAIN;
    } else
#endif
    {
        rc = pthread_create(&ptid, ta_default.get_ptr(), sig_thread, 0);
    }
    if (rc) {
        qore_counter_ops(tcount).dec();
        deregister_signal_thread();
        tid = -1;
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc, "could not create signal handler thread");
        thread_running = false;
    } else {
        thread_joinable = true;
    }

    printd(5, "QoreSignalManager::start_signal_thread() pid: %d, rc: %d\n", getpid(), rc);
    return rc;
}

int QoreSignalManager::setHandler(int sig, const ResolvedCallReferenceNode *fr, ExceptionSink *xsink) {
    assert(sig > 0 && sig < QORE_SIGNAL_MAX);
    //printd(5, "QoreSignalManager::setHandler(sig: %d fr: %p) pgm: %p\n", sig, fr, getProgram());
    // the code of a Program whose data is being destroyed (a destructor, for example) sets no handler: it could never
    // run, and the values that its closure captures would be released only after the Program's data (issue #5766)
    QoreProgram* cpgm = getProgram();
    if (cpgm && qore_program_private::get(*cpgm)->dataDestructionStarted()) {
        return 0;
    }
    CodePgm old;

    {
        AutoLocker al(&mutex);
        if (!enabled())
            return 0;

        // wait for any blocks to be lifted
        waitForBlockUnlocked();

        sig_map_t::iterator i = fmap.find(sig);
        if (i != fmap.end()) {
            xsink->raiseException("SIGNAL-HANDLER-ERROR", "cannot install a handler for signal %d because management "
                "for the signal has been reassigned to module '%s'", sig, i->second.c_str());
            return -1;
        }

        // also if the signal has a handler: a child that native code created with fork() has the handlers of the
        // parent, but not the thread that runs them
        if (startSignalThreadForHandlerUnlocked(xsink)) {
            return -1;
        }

        bool already_set = true;

        QoreProgram* pgm = getProgram();
        if (!handlers[sig].isSet()) {
            already_set = false;
            // a handler must get a signal that the process inherited as ignored, as SIGHUP with nohup: macOS discards
            // an ignored signal when it is sent, also if a thread waits for it; SIGPIPE stays ignored in any case
            struct sigaction sa_old;
            if (sig != SIGPIPE && !sigaction(sig, nullptr, &sa_old) && sa_old.sa_handler == SIG_IGN) {
                struct sigaction sa_dfl;
                sa_dfl.sa_handler = SIG_DFL;
                sigemptyset(&sa_dfl.sa_mask);
                sa_dfl.sa_flags = SA_RESTART;
                sigaction(sig, &sa_dfl, nullptr);
                sigaddset(&ignored_with_handler, sig);
            }
            //printd(5, "setting handler for signal %d, pgm: %p\n", sig, pgm);
            qore_program_private::addSignal(*pgm, sig);
            // Reset status in case a prior take() left a stale SH_Delete state
            // (signal fired while removing → SH_InProgress → take() → funcref=0 but status=SH_Delete)
            handlers[sig].status = QoreSignalHandler::SH_OK;
            handlers[sig].release_tid = -1;
            handlers[sig].set(fr, pgm);
            ++num_handlers;
        } else {
            old = handlers[sig].replace(fr, pgm);
            // handle different Programs here inside the lock
            if (old.pgm != pgm) {
                qore_program_private::delSignal(*old.pgm, sig);
                qore_program_private::addSignal(*pgm, sig);
            }
            // If the handler was being deleted (removed while active), the signal thread
            // will see SH_Delete after our replace() and try to take() the new handler.
            // Reset to SH_OK so the signal thread knows the handler is active again.
            // Also restore the signal in the mask: removeHandler() called sigdelset() even
            // though the handler was in-progress; we must add it back for the new handler.
            if (handlers[sig].status == QoreSignalHandler::SH_Delete) {
                handlers[sig].status = QoreSignalHandler::SH_OK;
                already_set = false;  // force mask update below
                // the thread that removed the replaced handler waits to release it (see removeProgramHandlers())
                if (handlers[sig].release_tid != -1) {
                    released_handlers.emplace_back(handlers[sig].release_tid, old);
                    old = CodePgm();
                    handlers[sig].release_tid = -1;
                }
            }
        }

        // add to the signal mask for signal thread if not already there
        if (!already_set) {
            //printd(5, "adding signal %d to mask\n", sig);
            sigaddset(&mask, sig);
            reload();
        }
    }

    // dereference outside the lock
    old.del(xsink);

    //printd(5, "QoreSignalManager::setHandler() success: sig %d %p pid: %d\n", sig, fr, getpid());
    return 0;
}

int QoreSignalManager::removeHandler(int sig, ExceptionSink *xsink) {
    assert(sig > 0 && sig < QORE_SIGNAL_MAX);
    //printd(5, "QoreSignalManager::removeHandler(sig: %d)\n", sig);
    CodePgm old;

    {
        AutoLocker al(&mutex);
        if (!enabled())
            return 0;

        // wait for any blocks to be lifted
        waitForBlockUnlocked();

        removeHandlerUnlocked(sig, old);
    }

    // dereference outside the lock
    old.del(xsink);

    return 0;
}

bool QoreSignalManager::removeHandlerUnlocked(int sig, CodePgm& old) {
    if (!handlers[sig].isSet()) {
        return false;
    }

    // a handler removed while its callback runs is released by the signal thread when the callback returns
    if (handlers[sig].status == QoreSignalHandler::SH_Delete) {
        return true;
    }

    // the state of the signal is as if it never had a handler: the signal thread keeps waiting for a signal that it
    // waits for without a handler, or the signal would no longer be processed as it was before, and it is removed
    // from the signal mask for sigwait otherwise
    if (sigismember(&default_wait_mask, sig) != 1) {
        sigdelset(&mask, sig);
        reload();
    }
    if (sigismember(&ignored_with_handler, sig) == 1) {
        struct sigaction sa_ign;
        sa_ign.sa_handler = SIG_IGN;
        sigemptyset(&sa_ign.sa_mask);
        sa_ign.sa_flags = SA_RESTART;
        sigaction(sig, &sa_ign, nullptr);
        sigdelset(&ignored_with_handler, sig);
    }

    //printd(5, "removing handler for signal %d\n", sig);

    // ensure handler is not in progress, if so mark for deletion
    if (handlers[sig].status == QoreSignalHandler::SH_InProgress) {
        handlers[sig].status = QoreSignalHandler::SH_Delete;
        return true;
    }
    // must be called in the signal lock
    old = handlers[sig].take();
    qore_program_private::delSignal(*old.pgm, sig);
    --num_handlers;
    return false;
}

bool QoreSignalManager::hasHandler(int sig) {
    if (sig < 0 || sig >= QORE_SIGNAL_MAX) {
        return false;
    }
    AutoLocker al(&mutex);
    return handlers[sig].isSet() && handlers[sig].status != QoreSignalHandler::SH_Delete;
}

#ifdef DEBUG
void QoreSignalManager::dbgHoldAfterCallback() {
    AutoLocker al(&mutex);
    dbg_hold_armed = true;
}

bool QoreSignalManager::dbgWaitHeldAfterCallback(int timeout_ms) {
    AutoLocker al(&mutex);
    int64 deadline = q_get_monotonic_us() / 1000 + timeout_ms;
    while (!dbg_held) {
        int64 left = deadline - q_get_monotonic_us() / 1000;
        if (left <= 0) {
            return false;
        }
        cond.wait(&mutex, static_cast<int>(left));
    }
    return true;
}
#endif

void QoreSignalManager::removeProgramHandlers(const std::vector<QoreProgram*>& pgms, ExceptionSink* xsink) {
    std::vector<CodePgm> olds;
    int my_tid = ::q_gettid();
    {
        AutoLocker al(&mutex);
        if (!enabled()) {
            return;
        }

        // wait for any blocks to be lifted
        waitForBlockUnlocked();

        bool running = false;
        for (QoreProgram* pgm : pgms) {
            // the signals of the Program's handlers are changed only under this lock
            int_set_t sigs = qore_program_private::getSignals(*pgm);
            for (int sig : sigs) {
                CodePgm old;
                if (removeHandlerUnlocked(sig, old)) {
                    running = true;
                    // the signal thread hands the handler over to this thread when its callback has returned (see
                    // below)
                    if (tid != my_tid) {
                        handlers[sig].release_tid = my_tid;
                    }
                }
                if (old.funcref) {
                    olds.push_back(old);
                }
            }
        }

        // the callback of one of the handlers runs in the signal thread: it ends, and so does the release of the
        // signal thread's local data after it, which can run the code of the Programs as well, before this returns;
        // not if the signal thread itself removes the handlers (as with exit() in a handler)
        if (running && tid != my_tid) {
            ++idle_waiting;
#ifdef DEBUG
            // a signal thread held by dbgHoldAfterCallback() continues now
            if (dbg_held) {
                cond.broadcast();
            }
#endif
            while (handler_running && thread_running) {
                cond.wait(&mutex);
            }
            --idle_waiting;
        }

        // the handlers whose callbacks were running are released here as well, in this thread (the thread that
        // deletes their Program, which can still run their destructors), not in the signal thread (issue #5766)
        for (auto i = released_handlers.begin(); i != released_handlers.end();) {
            if (i->first == my_tid) {
                olds.push_back(i->second);
                i = released_handlers.erase(i);
            } else {
                ++i;
            }
        }
    }

    // dereference outside the lock
    for (CodePgm& old : olds) {
        old.del(xsink);
    }
}

// the number of signals of the platform: its signals are 1 .. QORE_PLATFORM_NSIG - 1
#if defined(NSIG)
#define QORE_PLATFORM_NSIG NSIG
#elif defined(_NSIG)
#define QORE_PLATFORM_NSIG _NSIG
#elif defined(__DARWIN_NSIG)
#define QORE_PLATFORM_NSIG __DARWIN_NSIG
#else
#define QORE_PLATFORM_NSIG QORE_SIGNAL_MAX
#endif

bool QoreSignalManager::isValidSignal(int sig) {
    // the handlers are indexed by the signal (issue #5829), and a signal that the platform does not have (NSIG and
    // above) can never be delivered; the range is checked against NSIG itself: sigaddset() is no check of it, as
    // macOS accepts NSIG
    return sig > 0 && sig < QORE_SIGNAL_MAX && sig < QORE_PLATFORM_NSIG;
}

QoreStringNode* QoreSignalManager::reassignSignal(int sig, const char* name, bool reuse_sys) {
    if (!isValidSignal(sig)) {
        return new QoreStringNodeMaker("cannot reassign signal %d to module '%s': it is not a valid signal", sig,
            name);
    }
    AutoLocker al(&mutex);
    if (!enabled()) {
        return nullptr;
    }

    // wait for any blocks to be lifted
    waitForBlockUnlocked();

    if (handlers[sig].isSet()) {
        QoreStringNode* err = new QoreStringNodeMaker("the Qore library cannot reassign signal %d because a handler "
            "has already been installed", sig);
        //printd(5, "QoreSignalManager::reassignSignal(): %s\n", err->c_str());
        return err;
    }

    if (!reuse_sys) {
        sig_map_t::iterator i = fmap.find(sig);
        if (i != fmap.end()) {
            QoreStringNode *err = new QoreStringNodeMaker("the Qore library cannot reassign signal %d to module '%s' "
                "because it is already managed by module '%s'", sig, name, i->second.c_str());
            //printd(5, "QoreSignalManager::reassignSignal(): %s\n", err->c_str());
            return err;
        }
    }

    // unmask signal in calling thread
    sigset_t new_mask;
    sigemptyset(&new_mask);
    sigaddset(&new_mask, sig);
    qore_sigmask(SIG_UNBLOCK, &new_mask, 0);

    // unmask signal in signal-handling thread
    fmap[sig] = name;
    sigdelset(&mask, sig);
    reload();

    //printd(5, "QoreSignalManager::reassignSignal(): %s: success\n", name);

    return nullptr;
}

QoreStringNode* QoreSignalManager::reassignSignals(const sig_vec_t& sig_vec, const char* name, bool reuse_sys) {
    for (int sig : sig_vec) {
        if (!isValidSignal(sig)) {
            return new QoreStringNodeMaker("cannot reassign signal %d to module '%s': it is not a valid signal", sig,
                name);
        }
    }
    AutoLocker al(&mutex);
    if (!enabled()) {
        return nullptr;
    }

    // wait for any blocks to be lifted
    waitForBlockUnlocked();

    for (auto& sig : sig_vec) {
        assert(sig > 0);
        if (handlers[sig].isSet()) {
            QoreStringNode* err = new QoreStringNodeMaker("the Qore library cannot reassign signal %d because a "
                "handler has already been installed", sig);
            //printd(5, "QoreSignalManager::reassignSignal(): %s\n", err->c_str());
            return err;
        }

        if (!reuse_sys) {
            sig_map_t::iterator i = fmap.find(sig);
            if (i != fmap.end()) {
                QoreStringNode* err = new QoreStringNodeMaker("the Qore library cannot reassign signal %d to module '%s' "
                    "because it is already managed by module '%s'", sig, name, i->second.c_str());
                //printd(5, "QoreSignalManager::reassignSignal(): %s\n", err->c_str());
                return err;
            }
        }
    }

    sigset_t new_mask;
    sigemptyset(&new_mask);

    for (auto& sig : sig_vec) {
        fmap[sig] = name;
        // unmask signal in signal-handling thread
        sigdelset(&mask, sig);
        // unmask signal in the current thread
        sigaddset(&new_mask, sig);
    }

    // unmask signals in the current thread
    qore_sigmask(SIG_UNBLOCK, &new_mask, 0);

    // unmask signals in signal-handling thread
    reload();

    //printd(5, "QoreSignalManager::reassignSignals(): %s (%d signal(s)): success\n", name, (int)sig_vec.size());
    return nullptr;
}

int QoreSignalManager::releaseSignal(int sig, const char* name) {
    AutoLocker al(&mutex);
    if (!enabled())
        return -1;

    sig_map_t::iterator i = fmap.find(sig);
    if (i == fmap.end() || i->second != name) {
        return -1;
    }

    releaseSignalUnlocked(i);
    reload();

    return 0;
}

void QoreSignalManager::releaseSignalUnlocked(sig_map_t::iterator i) {
    int sig = i->first;
    // a signal reserved by the library before a module took it over (with reuse_sys) is reserved again
    sig_map_t::const_iterator si = sys_fmap.find(sig);
    if (si != sys_fmap.end()) {
        i->second = si->second;
    } else {
        fmap.erase(i);
    }
    // the signal thread waits for the signal again only if it did so before the module took it over
    if (sigismember(&default_wait_mask, sig)) {
        sigaddset(&mask, sig);
    }
}

int QoreSignalManager::releaseSignals(const sig_vec_t& sig_vec, const char* name) {
    AutoLocker al(&mutex);
    if (!enabled()) {
        return -1;
    }

    for (auto& sig : sig_vec) {
        sig_map_t::iterator i = fmap.find(sig);
        if (i == fmap.end() || i->second != name) {
            return -1;
        }
    }

    for (auto& sig : sig_vec) {
        releaseSignalUnlocked(fmap.find(sig));
    }
    reload();

    return 0;
}
