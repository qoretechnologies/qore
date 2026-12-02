/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    thread.cpp

    threading functionality for Qore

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
#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/JITRuntime.h"
#include "qore/intern/QoreStatementTemps.h"
#include <qore/QoreSandboxManager.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <limits>

#ifdef __linux__
#include <sys/syscall.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "qore/intern/ThreadResourceList.h"
#include "qore/intern/QoreAOTMethodDispatchReclaim.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QorePollCompat.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreOperatorNode.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/Variable.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/QoreSandboxLimits.h"
#include "qore/intern/QoreCancelScope.h"

// to register object types
#include "qore/intern/QC_Queue.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QC_Mutex.h"
#include "qore/intern/QC_Condition.h"
#include "qore/intern/QC_RWLock.h"
#include "qore/intern/QC_Gate.h"
#include "qore/intern/QC_Sequence.h"
#include "qore/intern/QC_Counter.h"
#include "qore/intern/QC_LazySharedValue.h"
#include "qore/intern/QC_Channel.h"
#include "qore/intern/QC_ChannelIterator.h"
#include "qore/intern/QC_Future.h"
#include "qore/intern/QC_FutureImpl.h"
#include "qore/intern/QC_Promise.h"
#include "qore/intern/QC_WaitGroup.h"
#include "qore/intern/QC_Semaphore.h"
#include "qore/intern/QC_AutoSemaphore.h"
#include "qore/intern/QC_CancellationScope.h"
#include "qore/intern/QC_AutoLock.h"
#include "qore/intern/QC_ThreadCapabilityScope.h"
#include "qore/intern/QC_AutoGate.h"
#include "qore/intern/QC_AutoReadLock.h"
#include "qore/intern/QC_AutoWriteLock.h"
#include "qore/intern/QC_AbstractSmartLock.h"
#include "qore/intern/QC_AbstractThreadResource.h"
#include "qore/intern/QC_AbstractConnectionPool.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreSandboxPollOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/ql_debug.h"

#include <string.h>

#ifdef HAVE_GETRLIMIT
#include <sys/resource.h>
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <type_traits>
#include <cerrno>
#include <map>
#include <random>

// syscall() and __NR_membarrier come from the Linux includes above
#if defined(__linux__) && __has_include(<linux/membarrier.h>)
#include <linux/membarrier.h>
#define QORE_HAVE_MEMBARRIER 1
#endif

#include <pthread.h>
#include <climits>
#if (defined(__GLIBC__) || defined(__linux__)) && defined(HAVE_DLFCN_H)
// dlsym() of __pthread_get_minstack(), see q_thread_stack_tls_size(), and of getauxval(), see
// q_get_primary_stack_top()
#include <dlfcn.h>
#endif
#if defined(__linux__) && defined(HAVE_DLFCN_H)
// getauxval() is looked up instead of declared by <sys/auxv.h>, as the <elf.h> macros that it defines break LLVM's ELF
// definitions in the single compilation unit of the library
#define QORE_HAVE_AT_EXECFN 1
//! AT_EXECFN of the auxiliary vector of the Linux ABI (<linux/auxvec.h>): the file name of the program
#define QORE_AT_EXECFN 31
#endif
#include <utility>
#include <vector>
#include <set>
#include <string>
#include <sys/time.h>
#include <vector>
#include <climits>
#include <cctype>
#include <cstdint>

#ifdef HAVE_POLL
#include <fcntl.h>
#include <poll.h>
#ifdef DARWIN
#include <sys/event.h>
#elif defined(__linux__)
#include <sys/eventfd.h>
#endif
#endif

#if defined(__ia64) && defined(__LP64__)
#define IA64_64
#endif

#ifdef DEBUG
std::atomic<qore_dbg_program_entry_hook_t> qore_dbg_program_entry_hook{nullptr};
std::atomic<qore_dbg_lookup_entry_hook_t> qore_dbg_lookup_entry_hook{nullptr};
std::atomic<qore_dbg_program_entry_hook_t> qore_dbg_program_entry_before_count_hook{nullptr};
std::atomic<qore_dbg_program_code_read_hook_t> qore_dbg_program_code_read_hook{nullptr};
std::atomic<qore_dbg_module_uncounted_stop_wait_hook_t> qore_dbg_module_uncounted_stop_wait_hook{nullptr};

//! The state of the debug hold of a finishing background thread (issue #6405); never freed, so that it outlives the
//! static objects that exit() destroys
struct QoreDbgFinishHold {
    std::mutex m;
    std::condition_variable cv;
    //! the time the next finishing thread is held, if positive
    int hold_ms = 0;
    //! the time the next finishing background thread is held in a thread-local destructor, if positive (#6412)
    int tls_hold_ms = 0;
    //! a thread is held
    bool held = false;
    //! the held thread is to continue
    bool released = false;
    //! true while a hold is armed (hold_ms or tls_hold_ms): a thread that finishes takes the mutex only then, so a
    //! fork() made while a thread finishes finds it unlocked (qore#6543)
    std::atomic<bool> armed{false};
};
static QoreDbgFinishHold* dbg_finish_hold = new QoreDbgFinishHold;
//! the mutex is a process-wide lock: a child of fork() gets it unlocked (qore#6543; see design/fork-handlers.md)
static QoreForkStdMutex dbg_finish_hold_fork_handler{dbg_finish_hold->m, QFLR_LEAF, "dbg_finish_hold", QFLM_ACQUIRE,
    {&dbg_finish_hold->cv}};

//! Releases a held finishing thread when the static objects of this file are destroyed (issue #6405)
/** Declared before thread_counter, so that it is destroyed after it: a thread that exit() left finishing then uses
    the destroyed counter, as it did when exit() ran the static destructors under it.  It waits a moment for the
    released thread, which aborts the process on the destroyed counter's lock in a debug build.
*/
struct QoreDbgFinishHoldReleaser {
    ~QoreDbgFinishHoldReleaser() {
        std::unique_lock<std::mutex> l(dbg_finish_hold->m);
        if (!dbg_finish_hold->held) {
            return;
        }
        dbg_finish_hold->released = true;
        dbg_finish_hold->cv.notify_all();
        dbg_finish_hold->cv.wait_for(l, std::chrono::seconds(5), [] () { return !dbg_finish_hold->held; });
    }
};
static QoreDbgFinishHoldReleaser dbg_finish_hold_releaser;

//! The state of the debug hold of a starting thread before it registers (qore#6469); never freed, as dbg_finish_hold
struct QoreDbgStartHold {
    std::mutex m;
    std::condition_variable cv;
    //! the time the next starting thread is held, if positive
    int hold_ms = 0;
    //! a thread is held
    bool held = false;
    //! the held thread is to continue
    bool released = false;
    //! true while a hold is armed: a thread that starts takes the mutex only then, so a fork() made while a thread
    //! starts finds it unlocked (qore#6543)
    std::atomic<bool> armed{false};
};
static QoreDbgStartHold* dbg_start_hold = new QoreDbgStartHold;
//! the mutex is a process-wide lock: a child of fork() gets it unlocked (qore#6543; see design/fork-handlers.md)
static QoreForkStdMutex dbg_start_hold_fork_handler{dbg_start_hold->m, QFLR_LEAF, "dbg_start_hold", QFLM_ACQUIRE,
    {&dbg_start_hold->cv}};

//! Holds a thread that has been started, before it registers, if a hold is armed (qore#6469)
static void qore_dbg_hold_thread_start() {
    // every thread that starts gets here: no lock is taken unless a hold is armed (qore#6543)
    if (!dbg_start_hold->armed.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> l(dbg_start_hold->m);
    int ms = dbg_start_hold->hold_ms;
    if (ms <= 0) {
        return;
    }
    dbg_start_hold->hold_ms = 0;
    dbg_start_hold->armed.store(false, std::memory_order_release);
    dbg_start_hold->held = true;
    dbg_start_hold->cv.notify_all();
    dbg_start_hold->cv.wait_for(l, std::chrono::milliseconds(ms), [] () { return dbg_start_hold->released; });
    if (!dbg_start_hold->released) {
        // reported, as a test releases the thread it holds before the timeout
        fputs("qore-dbg: a starting thread hold ended by its timeout\n", stderr);
    }
    dbg_start_hold->held = false;
    dbg_start_hold->cv.notify_all();
}
#endif

// global background thread counter
QoreCounter thread_counter;

// global counter for threads with external lifecycle management (ThreadPool)
QoreCounter tp_thread_counter;

// the counts that the current thread adds to thread_counter and tp_thread_counter: a child process created with fork()
// by this thread keeps only these, since the other threads do not exist in the child
thread_local int qore_thread_counter_share = 0;
thread_local int qore_tp_thread_counter_share = 0;

ThreadCleanupList tclist;

const TypedHashDecl* hashdeclQueueTryResult = nullptr;
const TypedHashDecl* hashdeclChannelTryResult = nullptr;

DLLLOCAL bool threads_initialized = false;

// recursive mutex attribute; see qore_recursive_mutex_attr()
DLLLOCAL pthread_mutexattr_t ma_recursive;

//! initializes ma_recursive once; see qore_recursive_mutex_attr()
static pthread_once_t ma_recursive_once = PTHREAD_ONCE_INIT;

static void qore_init_recursive_mutex_attr() {
    pthread_mutexattr_init(&ma_recursive);
    pthread_mutexattr_settype(&ma_recursive, PTHREAD_MUTEX_RECURSIVE);
}

const pthread_mutexattr_t* qore_recursive_mutex_attr() {
    // both objects are constant-initialized, so this is valid while static objects are initialized, before
    // qore_init() and after qore_cleanup()
    pthread_once(&ma_recursive_once, qore_init_recursive_mutex_attr);
    return &ma_recursive;
}

QoreThreadLock stack_lck;
// 8MB default thread stack size
#define STACK_SIZE (8 * 1024 * 1024)
// issue #4392: the additional stack guard of the primary thread
#define QORE_PRIMARY_THREAD_EXTRA_STACK_GUARD (64 * 1024)

// default size and limit for qore threads; to be set in init_qore_threads()
size_t qore_thread_stack_size = 0;
size_t qore_thread_stack_limit = 0;

constinit thread_local std::atomic<size_t> q_thread_stack_limit_tls{0};

constinit thread_local std::atomic<size_t> q_thread_parse_stack_reserve_tls{QORE_PARSE_STACK_RESERVE};

// default thread creation attribute
QorePThreadAttr ta_default;

DLLLOCAL QoreThreadList thread_list;

DLLLOCAL QoreClass* initThreadPoolClass(QoreNamespace& ns);

class ArgvRefStack {
protected:
    typedef std::vector<int> rvec_t;
    rvec_t stack;
    // ignore numeric count
    int in;

public:
    DLLLOCAL ArgvRefStack() : in(0) {
        stack.push_back(0);
    }
    DLLLOCAL ~ArgvRefStack() {
    }
    DLLLOCAL void push() {
        stack.push_back(0);
    }
    DLLLOCAL int pop() {
        int rc = stack[stack.size() - 1];
        if (stack.size() > 1)
            stack.pop_back();
        else
            stack[0] = 0;
        return rc;
    }
    DLLLOCAL int get() {
        assert(stack.size() == 1);
        int rc = stack[0];
        stack[0] = 0;
        return rc;
    }
    DLLLOCAL void push_numeric() {
        ++in;
    }
    DLLLOCAL void pop_numeric() {
        --in;
        assert(in >= 0);
    }
    DLLLOCAL void inc_numeric() {
        if (in)
            return;
        inc();
    }
    DLLLOCAL void inc() {
        ++stack[stack.size() - 1];
    }
    DLLLOCAL void clear() {
        stack.clear();
        stack.push_back(0);
    }
};

struct ParseCountHelper {
    unsigned count;

    DLLLOCAL ParseCountHelper() : count(0) {
    }

    DLLLOCAL void inc() {
        ++count;
    }

    DLLLOCAL bool dec(const QoreProgramLocation* loc) {
        if (!count) {
            parse_error(*loc, "unmatched %%endtry");
            return false;
        }
        return !--count;
    }

    DLLLOCAL void purge(bool report) {
        if (count) {
            if (report) {
                parse_error(QoreProgramLocation(), "%d %%try-module block%s left open at end of file", count,
                    count == 1 ? "" : "s");
            }
            count = 0;
        }
    }
};

struct ParseConditionalStack {
    unsigned count;
    typedef std::vector<unsigned> ui_vec_t;
    ui_vec_t markvec;
    // Tracks which mark levels have seen %else (to prevent multiple %else or %elif after %else)
    std::set<unsigned> else_seen;

    DLLLOCAL ParseConditionalStack() : count(0) {
    }

    DLLLOCAL void push(bool do_mark = false) {
        //printd(5, "ParseConditionalStack::push(%s) count %u -> %u\n", do_mark ? "true" : "false", count, count + 1);
        if (do_mark) {
            //printd(5, "ParseConditionalStack::push() set mark %u\n", count);
            markvec.push_back(count);
        }
        ++count;
    }

    DLLLOCAL bool checkElse() {
        return count;
    }

    // Check if we can process %else at the current level (returns false if %else already seen)
    DLLLOCAL bool canProcessElse(const QoreProgramLocation* loc) {
        if (!count || markvec.empty()) {
            return false;
        }
        unsigned mark = markvec.back();
        if (count - 1 != mark) {
            return false;  // Not at top level of current conditional
        }
        if (else_seen.find(mark) != else_seen.end()) {
            parse_error(*loc, "%%else already encountered in this conditional block");
            return false;
        }
        return true;
    }

    // Mark that %else has been seen at the current level
    DLLLOCAL void markElseSeen() {
        if (!markvec.empty()) {
            else_seen.insert(markvec.back());
        }
    }

    // Check if %else has been seen at the current level (for %elif checking)
    DLLLOCAL bool hasElseSeen() const {
        if (markvec.empty()) {
            return false;
        }
        return else_seen.find(markvec.back()) != else_seen.end();
    }

    DLLLOCAL bool test(const QoreProgramLocation* loc) const {
        if (!count) {
            parse_error(*loc, "%%else without %%ifdef");
            return false;
        }
        if (markvec.empty()) {
            //printd(5, "ParseConditionalStack::test() ignoring; no mark (count %u)\n", count);
            return false;
        }
        //printd(5, "ParseConditionalStack::test() count %u mark %u -> %s\n", count, markvec.back(),
        //    (count - 1) == markvec.back() ? "true" : "false");
        return markvec.back() == (count - 1);
    }

    DLLLOCAL bool pop(const QoreProgramLocation* loc) {
        if (!count) {
            parse_error(*loc, "unmatched %%endif");
            return false;
        }
        //printd(5, "ParseConditionalStack::pop() count %u -> %u\n", count, count - 1);
        --count;
        assert(!markvec.empty());
        if (count == markvec.back()) {
            //printd(5, "ParseConditionalStack::pop() popping %%endif mark %u\n", count);
            // Clean up else_seen for this level
            else_seen.erase(markvec.back());
            markvec.pop_back();
            return true;
        }
        //printd(5, "ParseConditionalStack::pop() ignoring; count %u != mark %u\n", count, markvec.back());
        return false;
    }

    DLLLOCAL void purge(bool report) {
        if (count) {
            if (report) {
                parse_error(QoreProgramLocation(), "%d conditional block%s left open at end of file", count,
                    count == 1 ? "" : "s");
            }
            count = 0;
            markvec.clear();
        }
    }
};

class ProgramParseContext {
public:
    const char* file;
    const char* source;
    int offset;
    void* parseState;
    ParseConditionalStack* pcs;
    ProgramParseContext* next;
    //! the scoped options of the file that this context was saved for, if it has %push-parse-options (issue #6207)
    /** Linked by %push-parse-options and unlinked when the file ends (endParsing()), or by
        qore_program_private::ParseOverlayScope if the parse ends before
    */
    ParseOptionsOverlayFrame push_frame{ParseOptionsOverlayFrame::PUSHED_FILE};

    DLLLOCAL ProgramParseContext(const char* fname, const char* source, int offset, void* ps,
            ParseConditionalStack* ppcs, ProgramParseContext* n) : file(fname), source(source), offset(offset),
            parseState(ps), pcs(ppcs), next(n) {
    }
};

namespace {
//! the innermost scoped parse option frame of the thread (see ParseOptionsOverlayFrame)
constinit thread_local ParseOptionsOverlayFrame* q_parse_overlay_head = nullptr;
//! the serial of the next frame that the thread links
constinit thread_local uint64_t q_parse_overlay_serial = 0;
//! the number of PUSHED_FILE frames that the thread has unlinked
constinit thread_local uint64_t q_parse_overlay_pushed_end_count = 0;
}

#ifdef DEBUG
constinit thread_local int q_shared_parse_options_write = 0;
#endif

void ParseOptionsOverlayFrame::link(const SyncParseOptions& options) noexcept {
    assert(!key);
    key = &options;
    prev = q_parse_overlay_head;
    serial = q_parse_overlay_serial++;
    q_parse_overlay_head = this;
    options.overlays.fetch_add(1, std::memory_order_relaxed);
}

void ParseOptionsOverlayFrame::unlink() noexcept {
    if (!key) {
        return;
    }
    // frames are unlinked by the thread that linked them, not always in the reverse order (a module header's frame)
    [[maybe_unused]] bool found = false;
    for (ParseOptionsOverlayFrame** p = &q_parse_overlay_head; *p; p = &(*p)->prev) {
        if (*p == this) {
            *p = prev;
            found = true;
            break;
        }
    }
    assert(found);
    if (kind == PUSHED_FILE) {
        ++q_parse_overlay_pushed_end_count;
    }
    key->overlays.fetch_sub(1, std::memory_order_relaxed);
    key = nullptr;
    prev = nullptr;
}

ParseOptionsOverlayFrame* q_parse_overlay_find(const SyncParseOptions* key) {
    for (ParseOptionsOverlayFrame* f = q_parse_overlay_head; f; f = f->prev) {
        if (f->key == key) {
            return f;
        }
    }
    return nullptr;
}

ParseOptionsOverlayFrame* q_parse_overlay_find_delta(const SyncParseOptions* key) {
    for (ParseOptionsOverlayFrame* f = q_parse_overlay_head; f; f = f->prev) {
        if (f->key == key && f->kind != ParseOptionsOverlayFrame::STATEMENT) {
            return f;
        }
    }
    return nullptr;
}

uint64_t q_parse_overlay_next_serial() {
    return q_parse_overlay_serial;
}

void q_parse_overlay_unlink_since(const SyncParseOptions* key, uint64_t serial) {
    ParseOptionsOverlayFrame* f = q_parse_overlay_head;
    while (f) {
        ParseOptionsOverlayFrame* prev = f->prev;
        if (f->key == key && f->serial >= serial) {
            f->unlink();
        }
        f = prev;
    }
}

uint64_t q_parse_overlay_pushed_ends() {
    return q_parse_overlay_pushed_end_count;
}

unsigned q_parse_overlay_count(const SyncParseOptions* key) {
    unsigned rv = 0;
    for (ParseOptionsOverlayFrame* f = q_parse_overlay_head; f; f = f->prev) {
        if (f->key == key) {
            ++rv;
        }
    }
    return rv;
}

//! The references that a thread is resolving, for the detection of circular references (qore#7268)
/** RuntimeReferenceHelperBase adds a reference when its resolution starts, and raises CIRCULAR-REFERENCE-ERROR if the
    reference is already there; the fast read of a reference (qore_reference_fast_resolution_enter()) does the same.
    The resolutions of a thread nest (the lvalue of a reference can be a variable that holds another reference, which
    is resolved in the resolution of the first), and they end in the reverse order of their start, as the objects that
    add and remove the references are on the stack; so the references form a stack.

    The first \c InlineDepth references of the stack are kept in an array, without an allocation, which holds every
    reference of a read through a reference, or through a few references to references; the deeper ones, of a chain of
    references as long as a recursion that passes a reference on to itself, are kept in a set, allocated when it is
    first needed, so that the test stays logarithmic for them: a chain is limited only by the stack size (the stack
    check of RuntimeReferenceHelperBase).  Before qore#7268 every reference was kept in a std::set, which made every
    resolution allocate and free a node of it.

    The object has the size of the std::set that it replaces (with libstdc++), so that the members of ThreadData after
    it keep their offsets: a change of their alignment changed the code that the compiler generated for code that
    copies them (an extra instruction for each pair of members that it had copied with one SSE load and store).
*/
class ThreadReferenceResolutionStack {
public:
    //! the number of references that are kept in the array
    static constexpr unsigned InlineDepth = 4;

    //! Returns true if the reference is being resolved
    DLLLOCAL bool contains(const lvalue_ref* r) const {
        unsigned n = depth < InlineDepth ? depth : InlineDepth;
        for (unsigned i = 0; i < n; ++i) {
            if (inline_refs[i] == r) {
                return true;
            }
        }
        return depth > InlineDepth && deep_refs->find(r) != deep_refs->end();
    }

    //! Adds a reference that is not being resolved
    /** Throws std::bad_alloc if the set of the deeper references cannot take it, which leaves the stack unchanged
    */
    DLLLOCAL void push(const lvalue_ref* r) {
        assert(!contains(r));
        if (depth < InlineDepth) {
            inline_refs[depth] = r;
        } else {
            if (!deep_refs) {
                deep_refs.reset(new std::set<const lvalue_ref*>);
            }
            deep_refs->insert(r);
        }
        ++depth;
    }

    //! Removes the reference added last, which is \a r
    DLLLOCAL void pop(const lvalue_ref* r) {
        assert(depth);
        --depth;
        if (depth < InlineDepth) {
            assert(inline_refs[depth] == r);
        } else {
            assert(deep_refs && deep_refs->find(r) != deep_refs->end());
            deep_refs->erase(r);
        }
    }

private:
    //! the first references of the stack, in their order; only the first \c depth entries are set
    const lvalue_ref* inline_refs[InlineDepth];
    //! the number of references of the stack
    unsigned depth = 0;
    //! the references of the stack after the first \c InlineDepth, if there have been any
    std::unique_ptr<std::set<const lvalue_ref*>> deep_refs;
};

// the size of a std::set of libstdc++ (see above)
static_assert(sizeof(ThreadReferenceResolutionStack) == 6 * sizeof(void*), "ThreadReferenceResolutionStack must keep "
    "the layout of ThreadData");

// for user TLD
typedef std::map<int, q_user_tld> u_tld_map_t;
static Sequence u_tld_seq;

//! A thread's value of a thread_local variable, in its map (ThreadData::tlvmap)
struct ThreadLocalVarValue {
    QoreLValue<qore_gvar_ref_u> lv;
    //! the Program that owns the variable (see Var::tl_pgm), for identification only, with its ID
    /** The thread enters it to release the value when it ends or when its values are cleared between tasks (see
        ThreadData::releaseThreadLocalVarsOfProgram())
    */
    const QoreProgram* pgm;
    qore_program_id_t pgm_id;

    DLLLOCAL ThreadLocalVarValue(const QoreProgram* pgm, qore_program_id_t pgm_id) : pgm(pgm), pgm_id(pgm_id) {
    }
};

// the values of the thread_local variables of a thread, by the serial of the variable (Var::tl_serial), which is
// never reused; see ThreadLocalVarRegistry
typedef std::map<uint64_t, ThreadLocalVarValue> tlvmap_t;

//! An entry of a thread with a value, which the thread releases (see ThreadData::releaseThreadLocalVars())
struct ThreadLocalVarRelease {
    uint64_t serial;
    const QoreProgram* pgm;
    qore_program_id_t pgm_id;
};

//! A class frame entered while an update scope of a shared object is open (qore#7795)
/** Recorded by the class context helpers when they switch the thread to the class, and removed by the helper that
    recorded it when it restores its caller's class context
*/
struct QoreScopeClassFrame {
    //! the helper that recorded the frame
    const void* helper;
    //! the class that the helper entered
    const qore_class_private* cls;
};

class ThreadData;

namespace {
//! The values of the thread_local variables of every thread, by variable
/** A thread_local variable has a value of its own in each thread that uses it, in the thread's map (ThreadData::tlvmap)
    under the variable's serial.  The value of each thread is released when the variable is deleted, which is when
    its Program is deleted (or the last Program that imports it), by the thread deleting it: the registry records
    the value of every thread for this (release_thread_local_var()).  A thread does not use a deleted variable, so
    the deleting thread can release its value in another thread's map; it does not change the map, which only its
    thread changes: the thread erases the empty entry the next time it looks up a variable.  A variable's values are
    released when its Program clears its variables (Var::clearLocal()), or, if another Program imports it, when the
    last Program holding it releases it (Var::del()).

    A thread that ends, or whose values are cleared between tasks (clear_all_program_thread_local_data()), releases
    its values itself (ThreadData::releaseThreadLocalVars()).  It enters the Program owning each variable first, so
    that the Program, which can be deleted in another thread at the same time, can still run the destructors of the
    value: its teardown waits for the thread, as for every thread in the Program.  The thread takes the value out of
    the registry once it has entered the Program; a Program whose teardown has passed the point after which no other
    thread enters it releases the variable itself, or has released it, so a thread that cannot enter it hands the
    value over to the registry (Entry::orphans), where the release of the variable releases it, while the Program
    can still run its destructors, or when the last Program importing the variable releases it.

    The map was keyed by the address of the variable, and its entries were left in every thread but the deleting one:
    a variable of a Program created after the deleted one could have the address of a deleted variable, and its code
    read the value that the deleted Program's code had stored in the thread, with its type: values crossed Programs
    and sandboxes in the threads of a shared pool (see design/program-teardown-lifetime.md).

    The lock is a leaf lock: no user code runs and no other lock is taken under it; a value is moved out of an entry
    as it is under the lock (QoreLValue::moveValueTo()) and released after it has been released, as the release of a
    value can take other locks (an object's lock, to remove its real reference mark) and wait.
*/
struct ThreadLocalVarRegistry {
    //! a thread's value of a variable
    struct Holder {
        ThreadData* td;
        QoreLValue<qore_gvar_ref_u>* lvar;
    };

    //! a value that a thread handed over to the registry, as it could not enter the Program of its variable
    struct Orphan {
        QoreLValue<qore_gvar_ref_u> lv;

        //! the registry releases the value with its variable (release_thread_local_var())
        /** A value left when the registry itself is destroyed, at the end of the process, is not released: its
            variable's Program was never deleted
        */
        ~Orphan() {
            if (lv.assigned) {
                lv.reset_to_empty();
            }
        }
    };

    //! the values of the threads of a variable
    struct Entry {
        //! the values in the maps of the threads
        std::vector<Holder> holders;
        //! the values handed over by threads that ended or cleared their values
        std::vector<std::unique_ptr<Orphan>> orphans;
    };

    QoreThreadLock lck;
    //! the values of the threads by the serial of the variable
    std::unordered_map<uint64_t, Entry> vars;

    //! Removes the holder of the given thread from an entry; called with the lock held
    /** @return true if the thread's value was registered
    */
    static bool removeHolder(Entry& e, const ThreadData* td) {
        std::vector<Holder>& v = e.holders;
        for (size_t j = 0; j < v.size(); ++j) {
            if (v[j].td == td) {
                v[j] = v.back();
                v.pop_back();
                return true;
            }
        }
        return false;
    }
};

ThreadLocalVarRegistry tlv_registry;
QoreForkThreadLock tlv_registry_fork_handler(tlv_registry.lck, QFLR_LEAF, "thread_local_vars");

std::atomic<uint64_t> tlv_serial_counter{0};
}

uint64_t qore_get_next_thread_local_var_serial() {
    return tlv_serial_counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

static size_t get_stack_size() {
#ifdef QORE_HAVE_GET_STACK_SIZE
    size_t stack_size = QorePThreadAttr::getCurrentThreadStackSize();
    if (!stack_size) {
        stack_size = qore_thread_stack_size;
    }
    return stack_size;
#else
    return qore_thread_stack_size;
#endif
}

#if defined(QORE_MANAGE_STACK) && defined(STACK_DIRECTION_DOWN) && !defined(_Q_WINDOWS)
#define QORE_PRIMARY_STACK_FROM_TOP 1

//! Sets the bounds of an exhausted stack: the thread can use none of it, so every stack check fails
/** The limit is then at the current position: the library initializes, and the code that the thread runs fails with
    a stack error at its first stack check (see q_get_primary_stack_top())

    @param pos the current stack position
    @param size set to 0

    @return the current position, as the top of the stack
*/
static size_t q_primary_stack_exhausted(size_t pos, size_t& size) {
    size = 0;
    return pos;
}

#ifdef __linux__
//! Returns the page size of the process
static size_t q_primary_stack_page_size() {
    long page_size = sysconf(_SC_PAGESIZE);
    return static_cast<size_t>(page_size > 0 ? page_size : 4096);
}

//! The default stack guard gap of the Linux kernel, in pages: the space that it keeps free below a stack that grows
#define QORE_LINUX_DEFAULT_STACK_GUARD_GAP_PAGES 256

//! Returns the stack guard gap of the Linux kernel from its command line (the \c stack_guard_gap parameter)
/** The kernel keeps the gap free between a stack that grows on demand and the mapping below it: \c stack_guard_gap=
    gives it in pages, as decimal digits only (the kernel ignores any other value); 256 pages by default.  The last
    value given counts; the arguments after \c "--" are those of init, not of the kernel.

    @param cmdline the kernel command line (\c /proc/cmdline)
    @param page_size the page size

    @return the gap in bytes
*/
static size_t q_linux_stack_guard_gap_from_cmdline(const char* cmdline, size_t page_size) {
    static const char param[] = "stack_guard_gap=";
    size_t pages = QORE_LINUX_DEFAULT_STACK_GUARD_GAP_PAGES;
    const char* p = cmdline;
    while (*p) {
        while (*p && isspace(static_cast<unsigned char>(*p))) {
            ++p;
        }
        if (!*p) {
            break;
        }
        // one argument: up to a space outside double quotes, the quotes removed, as the kernel parses it
        std::string arg;
        bool in_quote = false;
        while (*p && (in_quote || !isspace(static_cast<unsigned char>(*p)))) {
            if (*p == '"') {
                in_quote = !in_quote;
            } else {
                arg += *p;
            }
            ++p;
        }
        if (arg == "--") {
            break;
        }
        if (arg.compare(0, sizeof(param) - 1, param)) {
            continue;
        }
        const char* val = arg.c_str() + sizeof(param) - 1;
        // simple_strtoul() of the kernel: an empty value is 0; a value with a character that is not a digit is ignored
        size_t n = 0;
        bool valid = true;
        for (const char* v = val; *v; ++v) {
            if (*v < '0' || *v > '9') {
                valid = false;
                break;
            }
            size_t digit = static_cast<size_t>(*v - '0');
            n = n > (SIZE_MAX - digit) / 10 ? SIZE_MAX : n * 10 + digit;
        }
        if (valid) {
            pages = n;
        }
    }
    return pages > SIZE_MAX / page_size ? SIZE_MAX : pages * page_size;
}

//! Returns the stack guard gap of the running Linux kernel
/** The gap is that of the kernel's command line (\c /proc/cmdline), or the kernel's default gap if the command line
    does not set it.  If the command line cannot be read (no \c /proc), or has no parameter (a container can hide it),
    the gap is not known: a gap set at boot can be larger than the default one

    @param page_size the page size
    @param known set to true if the gap is known, false if not

    @return the gap in bytes; the default gap if it is not known
*/
static size_t q_linux_stack_guard_gap(size_t page_size, bool& known) {
    std::string cmdline;
    FILE* f = fopen("/proc/cmdline", "re");
    if (f) {
        ON_BLOCK_EXIT(fclose, f);
        char buf[1024];
        size_t len;
        while ((len = fread(buf, 1, sizeof buf, f)) > 0) {
            cmdline.append(buf, len);
        }
        if (ferror(f)) {
            cmdline.clear();
        }
    }
    // a kernel's command line has at least one parameter; one that has none was replaced (bound to an empty file)
    known = false;
    for (char c : cmdline) {
        // the whitespace of the command line's parser (q_linux_stack_guard_gap_from_cmdline())
        if (!isspace(static_cast<unsigned char>(c))) {
            known = true;
            break;
        }
    }
    return q_linux_stack_guard_gap_from_cmdline(cmdline.c_str(), page_size);
}

//! The mapping of the process that holds a stack position
struct QoreStackMapping {
    //! the start of the mapping (its lowest address)
    size_t from = 0;
    //! the end of the mapping (its highest address + 1)
    size_t to = 0;
    //! the end of the mapping below it, or 0 if there is none
    size_t prev_end = 0;
    //! true if the mapping is the stack of the process (\c [stack]), which grows on demand down to the mapping below
    //! it, less the stack guard gap
    bool growable = false;
};

//! Returns the lowest address that a stack that grows down from \a from can reach above a mapping that ends at
//! \a prev_end, where the kernel's stack guard gap is not known: a BOUNDED ESTIMATE
/** The gap assumed is the kernel's default gap (256 pages) or an eighth of the distance between the stack and the
    mapping, whichever is larger, so that a gap set at boot that is larger than the default one is allowed for in
    proportion to the room; the kernel enforces its own gap, which this does not verify

    @param prev_end the end of the mapping below the stack
    @param from the lowest address of the stack mapped so far; above \a prev_end
    @param page_size the page size
*/
static size_t q_linux_estimated_stack_lower(size_t prev_end, size_t from, size_t page_size) {
    size_t gap = QORE_LINUX_DEFAULT_STACK_GUARD_GAP_PAGES * page_size;
    size_t eighth = (from - prev_end) / 8;
    if (eighth > gap) {
        gap = eighth;
    }
    return prev_end > SIZE_MAX - gap ? SIZE_MAX : prev_end + gap;
}

//! Returns the lowest address that the main thread's stack, mapped down to \a from, can use above a mapping that
//! ends at \a prev_end
/** With a known stack guard gap: the end of the mapping plus the gap; with a gap that is not known: the bounded
    estimate of q_linux_estimated_stack_lower().  The mapped part of the stack is always usable, so the result is at
    most \a from

    @param prev_end the end of the mapping below the stack
    @param from the lowest address of the stack mapped so far
    @param gap the stack guard gap, if known
    @param gap_known true if the gap is known (see q_linux_stack_guard_gap())
    @param page_size the page size
*/
static size_t q_linux_stack_lower(size_t prev_end, size_t from, size_t gap, bool gap_known, size_t page_size) {
    size_t lower;
    if (gap_known) {
        lower = prev_end > SIZE_MAX - gap ? SIZE_MAX : prev_end + gap;
    } else {
        lower = prev_end < from ? q_linux_estimated_stack_lower(prev_end, from, page_size) : from;
    }
    return lower > from ? from : lower;
}

//! Finds the mapping that holds the given stack position in the mappings of the process (\c /proc/self/maps)
/** @param f the mappings, one per line, in ascending order
    @param pos the stack position
    @param m set to the mapping

    @return 0 if the mapping was found, -1 if not
*/
static int q_find_stack_mapping(FILE* f, size_t pos, QoreStackMapping& m) {
    // each line starts with "<start>-<end> "; the rest of a longer line is skipped
    char line[256];
    bool line_start = true;
    size_t prev_end = 0;
    while (fgets(line, sizeof line, f)) {
        bool at_start = line_start;
        line_start = strchr(line, '\n') != nullptr;
        if (!at_start) {
            continue;
        }
        unsigned long long from, to;
        // the pathname field follows the address range, the permissions, the offset, the device and the inode
        int path_offset = -1;
        if (sscanf(line, "%llx-%llx %*s %*s %*s %*s %n", &from, &to, &path_offset) < 2 || from >= to) {
            continue;
        }
        if (static_cast<size_t>(from) <= pos && pos < static_cast<size_t>(to)) {
            m.from = static_cast<size_t>(from);
            m.to = static_cast<size_t>(to);
            m.prev_end = prev_end;
            // the process's stack has exactly the pathname "[stack]" (a file's pathname can contain the string)
            m.growable = false;
            if (path_offset > 0) {
                const char* path = line + path_offset;
                size_t len = strcspn(path, "\n");
                m.growable = len == 7 && !strncmp(path, "[stack]", 7);
            }
            return 0;
        }
        prev_end = static_cast<size_t>(to);
    }
    return -1;
}

//! Determines the bounds of the initial thread's stack from its mapping and its thread attributes
/** - the stack of the process (the main thread's, which grows on demand): its top is the end of its mapping, and the
      size limit counts from there (the arguments and the environment of the process, at the top, count against it);
      the stack cannot grow into the mapping below it, less the stack guard gap; if the gap is not known, a BOUNDED
      ESTIMATE of it (see q_linux_estimated_stack_lower()); the mapped part of the stack is always usable.  A
      position as far below the top as the size limit or more leaves an exhausted stack: the stack cannot grow
      any more
    - a stack that does not grow (another thread's stack, which the C library or the program allocated, or a stack
      that the main thread switched to): the bounds of the thread's stack (its attributes, \c attr_base and
      \c attr_top), within the mapping where it is known; without the attributes (a stack that the main thread
      switched to), the mapping bounds the size limit below the position, which is not verified for a stack in a
      larger mapping (as it was before qore#8031)

    @param pos the current stack position
    @param size the stack size limit of the thread; set to the size of the stack that the thread can use below the
    returned top (0 for an exhausted stack)
    @param main_thread true if the thread is the process's main thread
    @param m the mapping that holds \a pos, or nullptr if it is not known
    @param gap the stack guard gap
    @param gap_known true if the gap is known (see q_linux_stack_guard_gap())
    @param page_size the page size
    @param attr_base the lowest address of the thread's stack from its attributes, or 0 if not known
    @param attr_top the highest address + 1 of the thread's stack from its attributes, or 0 if not known
    @param top set to the top of the stack (its highest address + 1)

    @return 0 if the bounds were determined, -1 if they cannot be from this information
*/
static int q_primary_stack_bounds(size_t pos, size_t& size, bool main_thread, const QoreStackMapping* m,
        size_t gap, bool gap_known, size_t page_size, size_t attr_base, size_t attr_top, size_t& top) {
    if (m && !(m->from <= pos && pos < m->to)) {
        m = nullptr;
    }
    if (main_thread && m && m->growable) {
        top = m->to;
        if (top - pos >= size) {
            // the stack has reached its size limit: it cannot grow
            top = q_primary_stack_exhausted(pos, size);
            return 0;
        }
        if (m->prev_end) {
            // with a gap that is not known, the stack's growth is a bounded estimate; its mapped part is usable
            // without growth
            size_t lower = q_linux_stack_lower(m->prev_end, m->from, gap, gap_known, page_size);
            size_t room = top > lower ? top - lower : 0;
            if (room < size) {
                size = room;
            }
            if (top - pos >= size) {
                top = q_primary_stack_exhausted(pos, size);
            }
        }
        return 0;
    }
    // a stack that does not grow
    size_t bottom;
    if (attr_base && attr_base <= pos && pos < attr_top) {
        bottom = attr_base;
        top = attr_top;
        if (m) {
            if (m->from > bottom) {
                bottom = m->from;
            }
            if (m->to < top) {
                top = m->to;
            }
        }
    } else if (m) {
        // the stack may be part of a larger mapping: its size is not known to be more than the size limit below the
        // position
        bottom = pos > size ? pos - size : 0;
        if (m->from > bottom) {
            bottom = m->from;
        }
        top = pos;
    } else {
        return -1;
    }
    if (bottom >= pos) {
        top = q_primary_stack_exhausted(pos, size);
        return 0;
    }
    size = top - bottom;
    return 0;
}

#ifdef QORE_HAVE_AT_EXECFN
//! Returns the file name of the program (\c AT_EXECFN), the last string at the top of the main thread's stack
/** @param page the page size
    @param top set to the end of the page that holds the end of the string and the null pointer after it: the top of
    the main thread's stack

    @return the string, or nullptr if it is not available or does not end in the page where it starts
*/
static const char* q_linux_execfn(size_t page, size_t& top) {
    top = 0;
    typedef unsigned long (*getauxval_t)(unsigned long);
    getauxval_t getauxval_func = reinterpret_cast<getauxval_t>(dlsym(RTLD_DEFAULT, "getauxval"));
    const char* execfn = getauxval_func ? reinterpret_cast<const char*>(getauxval_func(QORE_AT_EXECFN)) : nullptr;
    if (!execfn) {
        return nullptr;
    }
    // the string is read only up to the end of the page where it starts, which is mapped, so that a string that the
    // program has rewritten without its terminating null byte is not read past the end of the stack
    size_t execfn_room = page - (reinterpret_cast<size_t>(execfn) & (page - 1));
    size_t execfn_len = strnlen(execfn, execfn_room);
    if (execfn_len == execfn_room) {
        return nullptr;
    }
    size_t end = reinterpret_cast<size_t>(execfn) + execfn_len + 1 + sizeof(void*);
    top = (end + page - 1) & ~(page - 1);
    return execfn;
}

//! The most of the main thread's stack size limit, and of the stack guard gap, for which
//! q_linux_estimate_primary_stack() checks pages below the stack; a larger limit is not reduced, but the check does
//! not cover the space below the stack that it would need
#define QORE_PRIMARY_STACK_SCAN_MAX (64 * 1024 * 1024)

//! Limits the estimated room below the main thread's stack by a mapping found below it, when the mappings of the
//! process cannot be read (no \c /proc)
/** @param top the top of the stack
    @param stack_bottom the lowest address of the stack mapped so far
    @param below_end the end of the mapping found below the stack, or 0 if none was found
    @param gap the stack guard gap, if known
    @param gap_known true if the gap is known (see q_linux_stack_guard_gap())
    @param page_size the page size
    @param size the stack size limit; set to the room that the thread can use below \a top
*/
static void q_linux_no_maps_room(size_t top, size_t stack_bottom, size_t below_end, size_t gap, bool gap_known,
        size_t page_size, size_t& size) {
    if (!below_end) {
        return;
    }
    size_t lower = q_linux_stack_lower(below_end, stack_bottom, gap, gap_known, page_size);
    if (top - lower < size) {
        size = top - lower;
    }
}

//! Estimates the room below the main thread's stack when its mappings cannot be read (no \c /proc): an ESTIMATE
/** Without the mappings, \c mincore() shows where pages are mapped, not whether the kernel lets the stack grow: the
    size limit below the top of the stack is an estimate (as on a platform with no interface for the bounds of a
    stack; see qore#8103), bounded by the first mapping found below the stack (pages that \c mincore() finds mapped
    below a page that is not), less the stack guard gap where it is known (the kernel's command line can be readable
    without the mappings), or else the bounded estimate of q_linux_estimated_stack_lower(); see
    q_linux_no_maps_room().

    The pages are checked down to twice the size limit plus the gap (the default gap, or the known gap if larger)
    below the top, which covers any mapping that can limit the stack; QORE_PRIMARY_STACK_SCAN_MAX caps the size limit
    and the gap that the check covers, so a mapping further below is not found (a larger limit is not reduced).  A
    mapping placed right below the stack (with \c MAP_FIXED), which leaves no unmapped page between them, cannot be
    told from the stack so.

    @param pos the current stack position
    @param top the top of the stack
    @param size the stack size limit; set to the estimated size that the thread can use below \a top
    @param gap the stack guard gap, if known
    @param gap_known true if the gap is known
*/
static void q_linux_estimate_primary_stack(size_t pos, size_t top, size_t& size, size_t gap, bool gap_known) {
    size_t page = q_primary_stack_page_size();
    size_t scan_size = size > QORE_PRIMARY_STACK_SCAN_MAX ? QORE_PRIMARY_STACK_SCAN_MAX : size;
    size_t scan_gap = QORE_LINUX_DEFAULT_STACK_GUARD_GAP_PAGES * page;
    if (gap_known && gap > scan_gap) {
        scan_gap = gap > QORE_PRIMARY_STACK_SCAN_MAX ? QORE_PRIMARY_STACK_SCAN_MAX : gap;
    }
    size_t reach = 2 * scan_size + scan_gap;
    size_t target = top > reach ? top - reach : 0;
    // the lowest page of the stack mapped so far
    size_t stack_bottom = pos & ~(page - 1);
    size_t below_end = 0;
    bool in_stack = true;
    unsigned char vec;
    for (size_t p = stack_bottom; p >= page && p - page >= target; ) {
        p -= page;
        if (!mincore(reinterpret_cast<void*>(p), page, &vec)) {
            if (in_stack) {
                stack_bottom = p;
                continue;
            }
            // another mapping, ending at p + page
            below_end = p + page;
            break;
        }
        if (errno != ENOMEM) {
            // the pages cannot be checked: the size limit
            return;
        }
        in_stack = false;
    }
    q_linux_no_maps_room(top, stack_bottom, below_end, gap, gap_known, page, size);
}
#endif // #ifdef QORE_HAVE_AT_EXECFN
#endif // #ifdef __linux__

//! Returns the top of the initial thread's stack, and sets the size of the stack that the thread can use below it
/** The kernel places the arguments, the environment and the auxiliary vector of the process at the top of the stack
    of the process's main thread, above its first frame, and they count against the stack's resource limit, from the
    top of the stack: so the end of the stack lies the size limit below the top of the stack, and not below the
    stack position when the library initializes, which is lower by the size of the arguments and the environment
    (they can take a quarter of the limit), plus the frames of the program that initializes the library (qore#8031).

    The bounds of the stack are those that are verified, so that the stack limit is never past the real end of the
    stack, except for the estimates documented below, which keep a program usable where nothing can be verified;
    where the bounds are known to leave no stack, or a verifying interface fails, the stack is exhausted (the size is
    0): the library initializes, and the code that the thread runs fails with a stack error.  They are:
    - on Linux (glibc and musl): from the mapping that holds the position (\c /proc/self/maps) and, for a stack that
      does not grow, the thread's stack attributes; see q_primary_stack_bounds().  The mapping that holds the
      program's file name (see below) is the process's stack, which grows, also where it is not labeled so (under
      valgrind).  The stack guard gap is taken from the kernel's command line (\c /proc/cmdline); where it is not
      known, the main thread's room is a BOUNDED ESTIMATE (see q_linux_estimated_stack_lower()).  Without \c /proc,
      for the main thread: the top of the stack is the end of the page of the program's file name (\c AT_EXECFN), the
      last string at the top of the stack, and the room below it is an ESTIMATE: the size limit, bounded by a mapping
      found below the stack (see q_linux_estimate_primary_stack()); for another thread: its stack attributes.
      musl's \c pthread_getattr_np() reports only the part of the main thread's stack that is mapped so far, and its
      top below the strings of the arguments and environment, so it is not used for the main thread
    - on Darwin: \c pthread_get_stackaddr_np(), whose size (\c pthread_get_stacksize_np()) bounds the size as well
    - otherwise: the thread's stack attributes, whose size bounds the size as well; where the platform has no
      interface for them, an estimate: the size limit below the position, which is not verified (as before
      qore#8031; see qore#8103)

    @param pos the current stack position
    @param size the stack size limit of the thread: its stack resource limit or the size assumed for it; set to the
    size of the stack that the thread can use below the returned top, 0 if none

    @return the highest address of the stack (its end + 1); the current position for an exhausted stack
*/
static size_t q_get_primary_stack_top(size_t pos, size_t& size) {
#ifdef __linux__
    size_t page = q_primary_stack_page_size();
    bool main_thread = static_cast<pid_t>(syscall(SYS_gettid)) == getpid();
    bool gap_known = false;
    size_t gap = q_linux_stack_guard_gap(page, gap_known);
    QoreStackMapping m;
    bool have_mapping = false;
    {
        FILE* f = fopen("/proc/self/maps", "re");
        if (f) {
            ON_BLOCK_EXIT(fclose, f);
            have_mapping = !q_find_stack_mapping(f, pos, m);
        }
    }
#ifdef QORE_HAVE_AT_EXECFN
    size_t execfn_top = 0;
    const char* execfn = main_thread ? q_linux_execfn(page, execfn_top) : nullptr;
    // the mapping that holds the program's file name is the process's stack also where it is not labeled so, as
    // under valgrind, which maps the stack of the program that it runs itself (and reserves at most its
    // --main-stacksize for it, 16 MB by default, which a larger stack size limit does not account for)
    if (have_mapping && execfn && !m.growable && m.from <= reinterpret_cast<size_t>(execfn)
            && reinterpret_cast<size_t>(execfn) < m.to) {
        m.growable = true;
    }
#endif
    size_t attr_base = 0;
    size_t attr_top = 0;
#ifdef QORE_HAVE_GET_STACK_SIZE
    // the attributes of the main thread are not used (see above)
    size_t attr_size = 0;
    if (!main_thread && !QorePThreadAttr::getCurrentThreadStackBounds(attr_base, attr_size) && attr_base
            && attr_size <= SIZE_MAX - attr_base) {
        attr_top = attr_base + attr_size;
    } else {
        attr_base = 0;
    }
#endif
    size_t top = 0;
    if (!q_primary_stack_bounds(pos, size, main_thread, have_mapping ? &m : nullptr, gap, gap_known,
            page, attr_base, attr_top, top)) {
        printd(5, "q_get_primary_stack_top() pos: %llx top: %llx mapping: %d main: %d gap: %lld (%s) size: %lld\n",
            (unsigned long long)pos, (unsigned long long)top, (int)have_mapping, (int)main_thread, (int64)gap,
            gap_known ? "known" : "not known", (int64)size);
        return top;
    }
#ifdef QORE_HAVE_AT_EXECFN
    // without the mappings, for the main thread: the top of the stack from the program's file name, and an ESTIMATE
    // of the room below it, bounded by a mapping found below the stack less the known or estimated stack guard gap
    // (see q_linux_estimate_primary_stack())
    if (main_thread && !have_mapping && execfn && execfn_top > pos) {
        top = execfn_top;
        if (top - pos >= size) {
            // the stack has reached its size limit
            printd(5, "q_get_primary_stack_top() pos: %llx top: %llx (AT_EXECFN): exhausted\n",
                (unsigned long long)pos, (unsigned long long)top);
            return q_primary_stack_exhausted(pos, size);
        }
        q_linux_estimate_primary_stack(pos, top, size, gap, gap_known);
        if (top - pos >= size) {
            return q_primary_stack_exhausted(pos, size);
        }
        printd(5, "q_get_primary_stack_top() pos: %llx top: %llx (AT_EXECFN, estimate) size: %lld\n",
            (unsigned long long)pos, (unsigned long long)top, (int64)size);
        return top;
    }
#endif
#elif defined(HAVE_PTHREAD_GET_STACKSIZE_NP)
    pthread_t self = pthread_self();
    size_t top = reinterpret_cast<size_t>(pthread_get_stackaddr_np(self));
    size_t real_size = pthread_get_stacksize_np(self);
    if (top > pos && real_size && top - pos < real_size) {
        if (real_size < size) {
            size = real_size;
        }
        if (top - pos >= size) {
            return q_primary_stack_exhausted(pos, size);
        }
        printd(5, "q_get_primary_stack_top() pos: %llx top: %llx size: %lld\n", (unsigned long long)pos,
            (unsigned long long)top, (int64)size);
        return top;
    }
#elif defined(QORE_HAVE_GET_STACK_SIZE) && defined(HAVE_PTHREAD_ATTR_GETSTACK) && defined(QORE_HAVE_PTHREAD_GETATTR_NP)
    size_t real_base = 0;
    size_t real_size = 0;
    if (!QorePThreadAttr::getCurrentThreadStackBounds(real_base, real_size) && real_base
            && real_size <= SIZE_MAX - real_base && real_base <= pos && pos < real_base + real_size) {
        size_t top = real_base + real_size;
        if (real_size < size) {
            size = real_size;
        }
        if (top - pos >= size) {
            return q_primary_stack_exhausted(pos, size);
        }
        return top;
    }
#else
    // no interface gives the bounds of the stack on this platform: an ESTIMATE, not verified bounds: the size limit
    // below the position, as before qore#8031, as an exhausted stack would leave every program without a stack (see
    // qore#8103 for the porting gap)
    printd(5, "q_get_primary_stack_top() pos: %llx: no stack bounds on this platform\n", (unsigned long long)pos);
    return pos;
#endif
    printd(5, "q_get_primary_stack_top() pos: %llx: the bounds of the stack cannot be verified\n",
        (unsigned long long)pos);
    return q_primary_stack_exhausted(pos, size);
}
#endif

//! Test hook of dbg_stack_guard_gap(): the stack guard gap that the given kernel command line sets
/** @return 0 if \a gap was set, -1 where the gap is not determined (not Linux)
*/
DLLLOCAL int q_dbg_stack_guard_gap(const char* cmdline, size_t page_size, size_t& gap) {
#if defined(QORE_PRIMARY_STACK_FROM_TOP) && defined(__linux__)
    gap = q_linux_stack_guard_gap_from_cmdline(cmdline, page_size);
    return 0;
#else
    (void)cmdline;
    (void)page_size;
    (void)gap;
    return -1;
#endif
}

//! Test hook of dbg_primary_stack_bounds(): the bounds of the initial thread's stack from the given mappings
/** @param maps the mappings, in the format of \c /proc/self/maps; empty if they cannot be read
    @param maps_len the length of \a maps

    The other parameters are those of q_primary_stack_bounds()

    @return 0 if the bounds were determined, -1 if not, or where they are not determined so (not Linux)
*/
DLLLOCAL int q_dbg_primary_stack_bounds(const char* maps, size_t maps_len, size_t pos, size_t& size,
        bool main_thread, size_t gap, bool gap_known, size_t page_size, size_t attr_base, size_t attr_top,
        size_t& top) {
#if defined(QORE_PRIMARY_STACK_FROM_TOP) && defined(__linux__)
    QoreStackMapping m;
    bool have_mapping = false;
    if (maps_len) {
        FILE* f = fmemopen(const_cast<char*>(maps), maps_len, "r");
        if (!f) {
            return -1;
        }
        ON_BLOCK_EXIT(fclose, f);
        have_mapping = !q_find_stack_mapping(f, pos, m);
    }
    return q_primary_stack_bounds(pos, size, main_thread, have_mapping ? &m : nullptr, gap, gap_known,
        page_size ? page_size : q_primary_stack_page_size(), attr_base, attr_top, top);
#else
    (void)maps;
    (void)maps_len;
    (void)pos;
    (void)size;
    (void)main_thread;
    (void)gap;
    (void)gap_known;
    (void)page_size;
    (void)attr_base;
    (void)attr_top;
    (void)top;
    return -1;
#endif
}

//! The stack size assumed for the initial thread where its stack has no size limit, or the limit cannot be read
#define QORE_PRIMARY_STACK_DEFAULT_SIZE (8 * 1024 * 1024)

//! Returns the stack size limit of the initial thread from its stack resource limit (\c RLIMIT_STACK)
/** A limit of 0 is a limit: the main thread's stack cannot grow, so it is exhausted (see q_get_primary_stack_top());
    a thread whose stack does not grow uses the size of its own stack instead.  Without a limit (\c RLIM_INFINITY),
    or if it cannot be read, the size is QORE_PRIMARY_STACK_DEFAULT_SIZE (the main thread's stack is extended
    automatically; on Alpine Linux get_stack_size() reports 128 KB for it)

    @param have true if the limit was read
    @param cur the soft limit
    @param infinite true if the soft limit is \c RLIM_INFINITY
*/
static size_t q_primary_stack_size_limit(bool have, uint64_t cur, bool infinite) {
    if (!have || infinite) {
        return QORE_PRIMARY_STACK_DEFAULT_SIZE;
    }
    return cur > SIZE_MAX ? SIZE_MAX : static_cast<size_t>(cur);
}

//! Test hook of dbg_primary_stack_no_maps(): the room below the main thread's stack without its mappings, from a
//! mapping found below it; see q_linux_no_maps_room()
/** @return 0 if \a size was set, -1 where it is not determined so (not Linux)
*/
DLLLOCAL int q_dbg_primary_stack_no_maps(size_t top, size_t stack_bottom, size_t below_end, size_t gap,
        bool gap_known, size_t page_size, size_t& size) {
#if defined(QORE_PRIMARY_STACK_FROM_TOP) && defined(__linux__) && defined(QORE_HAVE_AT_EXECFN)
    q_linux_no_maps_room(top, stack_bottom, below_end, gap, gap_known, page_size, size);
    return 0;
#else
    (void)top;
    (void)stack_bottom;
    (void)below_end;
    (void)gap;
    (void)gap_known;
    (void)page_size;
    (void)size;
    return -1;
#endif
}

//! Test hook of dbg_primary_stack_size_limit(); see q_primary_stack_size_limit()
DLLLOCAL size_t q_dbg_primary_stack_size_limit(bool have, uint64_t cur, bool infinite) {
    return q_primary_stack_size_limit(have, cur, infinite);
}

static int initial_thread = -1;

// this structure holds all thread-specific data
class DLLLOCAL ThreadData {
public:
    //! the run-time parse options of the thread and the override that they were computed with; a struct declared in
    //! qore_thread_intern.h, so that RuntimeParseOptionsOverrideHelper restores it inline (qore#6446)
    QoreRuntimePoState runtime_po_state = QoreRuntimePoState();
    //! the thread's record of the AOT method dispatch cache's reclamation domain, or nullptr before the first
    //! cacheable dispatch (see qore_acquire_aot_dispatch_thread_reader()); released when the data is deleted
    //! (qore#7459)
    QoreAOTMethodDispatchReclaimer::Record* aot_dispatch_reader = nullptr;
    //! true once the record has been released (the data is being deleted) or could not be allocated: no record is
    //! acquired again, and the thread's lookups miss
    bool aot_dispatch_reader_done = false;
    //! the functional-domain restrictions of the code that started the thread, when module code started it
    /** The calling code of module code that runs on the thread when no Program that is not a module's is on the
        thread's stack (see qore_get_caller_domain_restrictions()); set while the thread runs the code that it was
        started for by QoreThreadRuntimeParseOptionsHelper (qore#6337).  Kept outside runtime_po_state, which every
        user call saves and restores
    */
    QoreParseOptions thread_caller_restrictions;
    //! the innermost QoreCallerSandboxHelper of the thread that recorded caller restrictions, or nullptr (qore#7860)
    const QoreCallerSandboxHelper* restricted_caller = nullptr;
    //! the innermost QoreCallerSandboxHelper of the thread that switches to a target Program, or nullptr (qore#7860)
    const QoreCallerSandboxHelper* switch_helper = nullptr;
    //! the Program that the next user call is made on behalf of, or nullptr; see QoreCallbackCallerHelper
    const QoreProgram* callback_caller_pgm = nullptr;
    //! the Program running on the thread when callback_caller_pgm was set
    const QoreProgram* callback_from_pgm = nullptr;
    //! the Program of the caller of a call that entered the callee's Program before the callee pushes its frame
    /** Set by a native cross-module call after it enters the callee's Program (qore_rt_enter_cross_module_call()),
        before the AOT code that makes the call pushes the frame of the call; taken (and cleared) by that frame
        (push_aot_native_call_stack_location()), which records it as the Program of the caller instead of the current
        one, as call_site_loc gives a frame its location (qore#7101); only the frames of AOT code read it, as only AOT
        code makes such a call, so the other frames pay nothing for it; see set_runtime_call_site_program()
    */
    QoreProgram* call_site_pgm = nullptr;
    //! the data of the thread's RuntimeConfig (rc_get_tls_impl()), once it has been looked up; see
    //! sync_runtime_config_program()
    mutable RuntimeConfig::Impl* rc = nullptr;
    //! the number of entries of the thread into Programs with module lifetime that took no thread count; see
    //! qore_module_uncounted_entry(); written by the thread, read by qore_stop_module_uncounted_entries()
    std::atomic<unsigned> module_uncounted{0};
    //! non-zero while the thread runs work that the module cleanup handed over (a ThreadPool task that the cleanup
    //! thread submitted, a background thread that it started, or such work of such work): the Programs of the modules,
    //! which the cleanup closes to other threads, stay open to it; see qore_close_module_programs().  Only the thread
    //! itself reads or writes it
    unsigned module_cleanup_delegate = 0;
    //! the number of times that the thread was refused entry into the Program of a module because the module cleanup
    //! had closed the Programs of the modules to it (see qore_module_entry_refusals()); only the thread itself reads or
    //! writes it
    uint64_t module_entry_refusals = 0;
    int tid;
    //! the number of Programs whose data the thread deletes; see qore_reference_program_needs_entry()
    unsigned pgm_teardown_depth = 0;

    VLock vlock;     // for deadlock detection

    Context* context_stack = nullptr;
    ProgramParseContext* plStack = nullptr;
    //! The innermost location of this thread's call stack
    /** Written only by this thread, when a location is pushed or popped.  Other threads read it only in
        getAllCallStacks(), which walks the stack it points to; see publish_popped_stack_location() for the
        handshake that keeps a popped location alive while such a walk may still be reading it.

        Atomic, not guarded by a lock, because every function and method call pushes and pops a location: a lock
        taken there -- even a per-thread one -- costs atomic read-modify-writes on every call, and the
        process-wide lock this replaced made every call on every thread contend for one cache line.
    */
    std::atomic<const QoreStackLocation*> current_stack_location{nullptr};
    //! Set while another thread walks this thread's call stack, with stack_walk_lck held
    std::atomic_bool stack_walked{false};
    //! Held by a thread walking this thread's call stack for the whole walk
    /** Serializes walks of this thread's stack, and is what this thread waits on when it pops a location while
        a walk is in progress; see publish_popped_stack_location().
    */
    QoreThreadLock stack_walk_lck;
    // current dynamic runtime location
    const QoreProgramLocation* runtime_loc = &loc_builtin;
    //! the location of the call expression being made, for the call stack frame of the called code
    /** Set by a call site for the duration of the call and taken (and cleared) by the frame of the called code when
        it is created; see QoreRcCallSiteHelper and take_runtime_call_location().  It follows runtime_loc
        immediately: IR and native code address it as the runtime location slot + 1 (qore_call_site_slot()).
    */
    const QoreProgramLocation* call_site_loc = nullptr;
    // current dynamic runtime statement
    const AbstractStatement* runtime_statement = nullptr;
    const char* parse_code = nullptr; // the current function, method, or closure being parsed
    // the variant whose code is being parsed when it is a method variant, otherwise nullptr (qore#6843)
    const AbstractQoreFunctionVariant* parse_code_variant = nullptr;
    const char* parse_file = nullptr; // the current file or label being parsed
    const char* parse_source = nullptr; // the current source being parsed
    int parse_offset = 0; // the current offset in the source being parsed
    void* parseState = nullptr;
    VNode* vstack = nullptr;  // used during parsing (local variable stack)
    CVNode* cvarstack = nullptr;
    QoreException* catchException = nullptr;

    std::list<block_list_t::iterator> on_block_exit_list;

    ThreadResourceList* trlist = new ThreadResourceList;

    // for detecting circular references at runtime
    ThreadReferenceResolutionStack ref_stack;

    // current function/method name
    const char* current_code = nullptr;

    // current object context
    QoreObject* current_obj = nullptr;

    // current class context
    const qore_class_private* current_class = nullptr;

    // the class context of the code that made the call running now (CodeContextHelperBase)
    const qore_class_private* caller_class = nullptr;

    // the number of update scopes of shared objects open on the thread: while there is one, the class context
    // helpers record the classes that they enter in scope_class_frames (qore#7795)
    unsigned shared_update_scopes = 0;
    // true if a class frame entered in an open update scope could not be recorded: every scope's check fails closed
    // until the thread's outermost scope ends (qore#7795)
    bool scope_class_frames_lost = false;
    // the class frames entered while an update scope is open, innermost last (qore#7795)
    std::vector<QoreScopeClassFrame> scope_class_frames;

    // current generic receiver type for static generic method bodies
    const QoreTypeInfo* current_receiver_type_info = nullptr;

    // current program context; set with set_thread_current_pgm()
    QoreProgram* current_pgm = nullptr;
    //! the type retirement epoch at which the thread entered Qore code, or 0 while it has no Program context
    /** Written by the thread when its Program context is set from none or cleared (set_thread_current_pgm()), read by
        qore_type_retirement_scan() (see qore_type_retire_epoch; issue #6419)
    */
    std::atomic<uint64_t> type_epoch{0};
    //! the number of frames that hold a type read through a derived type across the code that they run (issue #6419)
    /** A generic call with type arguments inferred or substituted at run time, for example; while it is not 0, the
        waits of the thread are not quiescent (QoreTypeQuiescentWaitHelper)
    */
    unsigned type_unsafe_frames = 0;
    //! the number of builtin waits that the thread has entered (QoreTypeQuiescentWaitHelper), for the debug hook
    //! dbg_type_wait_entered(); guarded by qore_type_wait_entry_lock, counted in debug builds only
    int64 type_wait_entries = 0;

    // issue #3024: program context for calls prior to a call
    QoreProgram* call_program_context = nullptr;
    //! the initialization of a module's Program that the thread runs (qore#7289; see QoreModuleInitFrames)
    QoreModuleInitFrames module_init_frames;

    // current program context helper
    ProgramThreadCountContextHelper* current_pgm_ctx = nullptr;

    //! active dynamic method lookup Program entry awaiting adoption by ProgramThreadCountContextHelper (qore#8207)
    QoreProgramLookupEntry* pending_program_entry = nullptr;

    //! the caller of work that runs on the thread for other code: a thread or a task that code submitted (qore#6852)
    /** Set by QoreCallerProgramScope where the work starts, with the program context helper current then; the walk of
        qore_find_caller_program() ends there with the caller that was captured when the work was submitted
    */
    const QoreCallerProgramScope* caller_scope = nullptr;

    //! the Program the thread has entered: the Program of its innermost ThreadEntryHandlerFrame, or nullptr
    /** Unlike current_pgm, which is also set without entering a Program (to parse it or to look up its metadata), this
        is set only where the thread starts running a Program's code; see ThreadEntryHandlerFrame.
    */
    QoreProgram* entry_pgm = nullptr;

    //! the number of thread entry or exit handlers running on the thread; while non-zero, entries run no handlers
    unsigned entry_handler_depth = 0;

    //! the process-unique ID of the thread if it is a background thread started in a Program, or 0
    /** Recorded as the parent of the background threads it starts; see design/program-thread-lifecycle-events.md
    */
    int64 bg_thread_id = 0;
    //! the ID of the Program of the background thread in bg_thread_id; it is the parent only of that Program's threads
    qore_program_id_t bg_pgm_id = 0;
    //! the call stack frame of the expression of the background operator while it runs in this thread, or nullptr
    /** A call that has only builtin frames (call_function(), for example) between its own frame and this one is made
        by the expression itself: code that may not control threads, which the expression calls so, is refused
        (qore_check_background_direct_entry(), qore#7087)
    */
    const QoreStackLocation* bg_expr_frame = nullptr;
    //! a call of a call reference or closure with sandbox provenance that runs in this thread (qore#7028)
    struct CallSiteRecord {
        //! the helper that applied the provenance for the call; it pops the record
        const QoreSandboxProvenanceHelper* helper;
        //! the frame of the code that made the call: the frame current when the call started, or nullptr
        const QoreStackLocation* caller_frame;
        //! the provenance of the reference or closure, which the helper holds a reference to
        const QoreSandboxContext* ctx;
        //! the Program that the call enters: the reference's or closure's for a call of user code, the Program of
        //! the code that made the call (\c caller_pgm) for a call of a builtin, which runs there
        const QoreProgram* entered;
        //! the Program that the code that made the call runs in (the thread's current Program), which the builtin
        //! calls that it makes record
        const QoreProgram* caller_pgm;
    };
    //! the calls of call references and closures with sandbox provenance that run in this thread, innermost last
    /** Recorded by QoreCallerSandboxHelper::applyCallProvenance() for qore_get_builtin_call_site_program(): the frame
        of a builtin or of Qore code that the call runs has the caller's frame below it, and the API does not report a
        Program that the provenance does not govern
    */
    std::vector<CallSiteRecord> call_site_records;
    //! the helper of the outermost call that could not be recorded for lack of memory, or nullptr: while it runs,
    //! qore_get_builtin_call_site_program() fails closed in this thread (the helper's destructor clears it)
    const QoreSandboxProvenanceHelper* call_site_lost = nullptr;

    // issue #4285: sandbox policy barrier depth; when non-zero, POLICY resolution
    // (filesystem/network) does not walk out to enclosing caller Programs, so trusted
    // infrastructure code does not inherit a sandboxed caller's policy for the call it
    // makes on that caller's behalf.  Interrupt resolution is deliberately unaffected:
    // the same manager provides interruptible I/O and force-terminate, and a barriered
    // call must remain cancellable.  The barrier never overrides the CURRENT Program's
    // own manager, so re-entering sandboxed code (a callback) stays sandboxed.
    unsigned sandbox_policy_barrier = 0;

    //! a file-system confinement of a call on this thread (qore#7821)
    struct FsConfinement {
        //! the manager whose file-system policy allows only the directory of the call (referenced)
        QoreSandboxManager* sm;
        //! the policy barriers, trusted policy boundaries and module initialization barriers when it was pushed
        unsigned policy_barriers;
        unsigned trusted_policy_depth;
        size_t module_init_barriers;
    };
    //! the file-system confinements of the calls on this thread, innermost last (qore#7821)
    /** Pushed by SandboxManager::callWithFilesystemRoot().  Policy resolution
        (qore_find_thread_sandbox_policy_manager_ref()) combines each one with the managers that govern the code, but
        not under a policy barrier, a system-policy capability or a module initialization barrier established inside
        its call: the code that pushed it does not decide the policy of the trusted code that it calls through them.
        They are not captured for the work of other threads
    */
    std::vector<FsConfinement> fs_confinements;

    // the program context helper that was current when each active policy barrier was pushed, innermost last;
    // POLICY resolution under a barrier still walks the caller Programs entered after the innermost barrier was
    // pushed and stops at this helper.  So a callback that re-enters a sandboxed Program inside the barrier
    // governs the module code that callback calls, while the caller beyond the barrier is not inherited
    std::vector<const ProgramThreadCountContextHelper*> sandbox_policy_barrier_ctx;
    //! the state of the sources of the calling code's restrictions that are not on the call stack when a policy
    //! barrier was pushed (see qore_get_calling_code_restrictions())
    /** Under a host grant, a source counts only if it was set inside the grant (its generation, or for the Program of
        a builtin call, its value, changed): what was in effect before belongs to the code that established it
        (qore#6844)
    */
    struct GrantSnapshot {
        //! the generation of the restrictions of a sandboxed caller (QoreRuntimePoState::caller_restrictions_gen)
        uint64_t caller_restrictions_gen;
        //! the generation of the restrictions of the code that started the thread (thread_caller_restrictions_gen)
        uint64_t thread_caller_restrictions_gen;
        //! the Program of a builtin call made for another Program (call_program_context)
        /** It is set for each call of a method (CodeContextHelperBase), where a generation would cost every call: a
            builtin call inside the grant for the same Program is a call for the code that established it
        */
        const QoreProgram* call_program_context;
        //! the order in which the grants (policy barriers and capability frames) were established
        uint64_t seq;
        //! the number of the thread's entries of code compiled in another Program than the one it runs in
        //! (foreign_code_entries) when the grant was established: those made since run inside it (qore#7202)
        size_t foreign_entries;
    };
    //! the snapshot of each active policy barrier, innermost last (with sandbox_policy_barrier_ctx)
    std::vector<GrantSnapshot> sandbox_policy_barrier_snapshots;
    //! the last order number given to a grant (GrantSnapshot::seq)
    uint64_t grant_seq = 0;
    //! the order number (from grant_seq) of the innermost module load or initialization in progress on the thread,
    //! of library code or not, or 0 (see QoreModuleStateInitMarker)
    /** What is created while it is the innermost, apart from what a method of a lent object that is called later
        creates, belongs to the module and not to the code that loads it, so it is not lent (see
        qore_creation_by_lending_code(); qore#7870)
    */
    uint64_t module_init_seq = 0;
    //! a method of an object that the host lent runs as a capability (qore#7052)
    /** Set when a call of a method of a lent object enters the Program of the method's code (see
        ProgramThreadCountContextHelper::set()), and removed when the context is left: while it is the innermost grant,
        the domains that a host grant lends (QORE_GRANT_LENT_DOMAINS) of the code that called the method do not count,
        as under the host's policy barrier: the object can do what its methods do for whoever was lent it; code entered
        above it (the restricted code's callbacks, objects and references) is restricted as its own.  Calls within a
        Program enter no context, so they cost nothing
    */
    struct CapabilityFrame {
        //! the program context entered for the method: the walk stops there, so the caller's Program is not counted
        const ProgramThreadCountContextHelper* ctx;
        //! the innermost provenance frame when it was set: the frames below it do not count
        const QoreSandboxProvenanceHelper* provenance;
        //! the state of the sources of the calling code's restrictions that are not on the stack
        GrantSnapshot snapshot;
        //! the Program of the lent method's code: only objects of its classes that the method creates are lent
        const QoreProgram* code_pgm;
    };
    //! the active capability frames, innermost last
    std::vector<CapabilityFrame> capability_frames;
    //! a call into a host Program that a Program object lent to code restricted from external information names
    //! (qore#7678): the Program's code answers the requests of information of the host as the borrower would
    struct LentProgramInfo {
        //! the host Program called
        const QoreProgram* target;
        //! the Program of the restricted code that called it (see qore_get_information_calling_program())
        const QoreProgram* borrower;
    };
    //! the active lent Program calls, innermost last (QoreLentProgramInfoHelper)
    std::vector<LentProgramInfo> lent_program_info;
    //! the number of records of lent Program calls that work running on the thread could not push (out of memory):
    //! while not 0, the code answers as for a borrower that is not known (fails closed; qore#7693)
    unsigned lent_program_info_failed = 0;
    //! the last generation given to a source of the calling code's restrictions (see GrantSnapshot)
    uint64_t restriction_gen = 0;
    //! the ID of the Program whose application the work of a SandboxManager::callGoverned() call belongs to, or 0
    qore_program_id_t governed_app_pgm_id = 0;
    //! the Program of the host code that made the SandboxManager::callGoverned() call: the application applies to its
    //! code and to module code, not to the code of another Program that the factory calls
    const QoreProgram* governed_host_pgm = nullptr;
    //! true if the sandbox of the governed Program of the SandboxManager::callGoverned() call owns the objects that
    //! the host code creates in it (see qore_governed_call_owns_creation()): not for a composition with a sandbox that
    //! governs the calling code, whose host code serves sandboxed code (qore#8054)
    bool governed_call_owns = false;
    //! the generation of thread_caller_restrictions: changed each time it is set, restored with it
    uint64_t thread_caller_restrictions_gen = 0;
    // the restrictions of the code that started the thread (thread_caller_restrictions) and their generation that
    // each active QoreSandboxCaptureHelper replaced with those of the code that submitted its work, innermost last
    // (qore#6844)
    struct CaptureSavedRestrictions {
        QoreParseOptions restrictions;
        uint64_t gen;
        //! the nesting depth of the helper that saved them (capture_depth)
        size_t depth;
        //! the lent-to restrictions in effect before (thread_lent_to_restrictions)
        QoreParseOptions lent_to;
        //! the restrictions for the creation of Programs in effect before (thread_program_creation)
        QoreProgramCreationRecord program_creation;
        //! true if the helper pushed the record of the lent Program call of the capturing code (qore#7693)
        bool lent_pushed = false;
        //! true if the helper could not push it, and counted it in lent_program_info_failed instead
        bool lent_failed = false;
    };
    //! the lent-to restrictions of the code that submitted the work that an active QoreSandboxCaptureHelper runs, with
    //! the generation of thread_caller_restrictions (see QoreSandboxContext::lent_to_restrictions; qore#6844)
    QoreParseOptions thread_lent_to_restrictions;
    //! the restrictions that a Program that the code that started the thread or submitted the work that it runs would
    //! create takes, recorded with thread_caller_restrictions and set and restored with them: the creation of a
    //! Program counts these instead of those two if they are recorded (qore#7039)
    QoreProgramCreationRecord thread_program_creation;
    std::vector<CaptureSavedRestrictions> capture_saved_caller_restrictions;
    //! the number of active QoreSandboxCaptureHelper objects on the thread; a helper whose entry could not be saved
    //! (std::bad_alloc) has none at its depth: it added the capture's restrictions to those in effect instead of
    //! replacing them (fail closed), which the helper that saved them before restores
    size_t capture_depth = 0;

    // the program context helpers current when each active module lifecycle barrier was set, innermost last (see
    // QoreModuleLifecycleBarrierHelper); module_lifecycle_unrecorded counts the barriers that could not be recorded,
    // while which no application frame is used
    std::vector<const ProgramThreadCountContextHelper*> module_lifecycle_barrier_ctx;
    unsigned module_lifecycle_unrecorded = 0;

    // the module initialization barriers that are active, innermost last (see QoreModuleInitSandboxBarrierHelper):
    // sandbox resolution does not look beyond the innermost one
    struct ModuleInitBarrier {
        //! the program context helper current when it was set
        const ProgramThreadCountContextHelper* ctx;
        //! the Program current when it was set
        const QoreProgram* pgm;
        //! the innermost provenance frame when it was set; the walk stops there
        const QoreSandboxProvenanceHelper* provenance;
        //! the continued-operation and inherited sandbox contexts when it was set; ignored while it is active
        const QoreSandboxContext* sandbox_context;
        const QoreSandboxContext* inherited_sandbox_context;
        //! true for a lift: the initialization of a module that is not library code, loaded while library code that
        //! code that is not trusted loaded is initialized; resolution then ignores the barriers below it, so the
        //! module is governed by the sandbox of that code
        bool lift;
        //! true if the code that loaded the library module is not trusted (see qore_caller_is_untrusted())
        bool loader_untrusted;
        //! the sandbox of that code, if any; a reference
        QoreSandboxManager* loader_manager;
        //! the ID of the Program of that code, or QORE_NO_PROGRAM_ID (see qore_caller_owner_program_id())
        qore_program_id_t loader_pgm_id;
        //! true for the barrier of a trusted build (SandboxManager::createTrustedBuildCall()): the Program current
        //! after it is the Program that created the capability, whose sandbox governs the build, also when it was
        //! already current when the barrier was set (its code called the capability), so it is never hidden
        bool build = false;
        //! the Program of the library module initialized under the barrier, once it exists, or nullptr: the first
        //! library Program created under it (a module loaded from source or the load of a qcc-compiled module), the
        //! module's own Program on the barrier under which a qcc-compiled module is initialized when it is first
        //! applied to a Program (qore#7335), or the Program of the closure that a deferred initialization runs
        //! (call_module_init_closure()); never set for a lift or for the barrier of a trusted build (see
        //! qore_module_init_set_program())
        const QoreProgram* module_pgm = nullptr;
        //! for the barrier of a trusted build: the Program that created the capability, whose restrictions apply to
        //! the code of the build as those of its calling code, also when its own code called the capability (no
        //! context is entered for it then) (qore#6844)
        const QoreProgram* build_creator = nullptr;
        //! Whether the caller that initiated this load may select a native file outside the host module path
        bool caller_may_select_native_file = true;
        //! Governing managers at entry; their permission to use uncontrolled APIs can be revoked during the load.
        QoreSandboxManager* native_file_policy = nullptr;
        //! the order in which it was set among the grants (GrantSnapshot::seq): a capability frame set after it lends
        //! what is created above it, one set before it does not (qore#7052)
        uint64_t seq = 0;
        //! true if the code that loaded the library module is also restricted (see
        //! qore_caller_is_restricted_or_untrusted()); never true unless \a loader_untrusted is (qore#7737)
        bool loader_restricted = false;
        //! the number of active QoreProgramContextHelper switches when it was set: those made before it while \a ctx
        //! was current are below it (see qore_get_immediate_caller(); qore#7302)
        size_t pch_count = 0;
        //! the number of the thread's entries of code compiled in another Program than the one it runs in
        //! (foreign_code_entries) when it was set: only those made since run under it (qore#7202)
        size_t foreign_entries = 0;
    };
    std::vector<ModuleInitBarrier> module_init_barriers;
    // the module initialization barriers of library code (and of trusted builds) that could not be recorded for lack
    // of memory: while one is active, no application Program is found for module code (see
    // qore_reflection_get_module_application_program())
    unsigned module_init_barrier_unrecorded = 0;
#ifdef DEBUG
    // the number of the next barriers of library code that fail to be recorded as if no memory could be allocated
    // (see qore_dbg_fail_next_module_init_barrier_records())
    int dbg_module_init_barrier_record_failures = 0;
#endif

    // cancellation-deferral depth; while non-zero, qore_check_cancel() reports "not cancelled"
    // without touching the pending request, so that a bounded cleanup critical section (acquire a
    // lock, release ownership, signal waiters, unlock) can run to completion on a thread that has
    // already been cancelled or whose Program has been interrupted.  The request itself - the
    // flag, its reason, and its scope - is left exactly as delivered, so the first cancellation
    // point after the depth returns to zero raises it again with the original diagnostics.  Only
    // the owning thread reads or writes this counter, so no atomics are required.
    // See design/cooperative-cancellation.md
    unsigned cancel_defer_count = 0;

    // destructor-deferral depth: non-zero while the destructor of a trusted class runs (QoreDestructorCancelHelper);
    // qore_check_cancel() then defers a thread cancellation and a program interrupt like cancel_defer_count, but never
    // a sandbox limit (an expired call budget or a memory limit), so a destructor cannot run unbounded.  Set to zero
    // while code of a Program with a sandbox manager runs (ProgramThreadCountContextHelper) and while the destructor
    // of a sandboxed class runs, so sandboxed code never gets it.  Only the owning thread reads or writes it.
    // See "Destructors" in design/cooperative-cancellation.md
    unsigned dtor_cancel_defer_count = 0;

    // the cancellation scopes linked to the thread, outermost first (see qore_cancel_scope and "Cancellation scopes"
    // in design/cooperative-cancellation.md); each linked scope is referenced by the list.  Only the owning thread
    // reads or writes the list
    qore_cancel_scope* cancel_scope_head = nullptr;
    qore_cancel_scope* cancel_scope_tail = nullptr;
    //! the number of linked scopes (at most QORE_CANCEL_SCOPE_MAX_PER_THREAD)
    unsigned cancel_scope_count = 0;
    //! the link sequence number of the next scope linked
    int64 cancel_scope_seq = 0;
    //! the link sequence number of the first scope linked since the current task began (see end_thread_cancellation())
    int64 cancel_scope_task_mark = 0;
    //! the depth of the calls into sandboxed Programs that the thread runs (see
    //! ProgramThreadCountContextHelper::enterSwitched()); a scope linked in such a call is released when it returns
    unsigned cancel_scope_call_depth = 0;

    // the sandbox context of the thread that started the operation that this thread is continuing; when set, it
    // governs the code that the operation runs, together with the sandboxes of the Programs entered after it was
    // applied (see QoreSandboxContextHelper and find_thread_sandbox_stack_ref_intern())
    const QoreSandboxContext* sandbox_context = nullptr;
    // the program context that was current when @ref sandbox_context was applied: the Programs entered after it
    // are on the program-context stack above this one
    const ProgramThreadCountContextHelper* sandbox_context_pgm_ctx = nullptr;

    // the sandbox inherited from the code that started this thread (background, q_start_thread()), or applied for a
    // task with QoreSandboxCaptureHelper; it governs the thread as the outermost caller of everything the thread
    // runs, so it is only used when no Program on the thread's program-context stack has a sandbox manager (see
    // QoreInheritedSandboxHelper and design/thread-sandbox-inheritance.md)
    const QoreSandboxContext* inherited_sandbox_context = nullptr;
    // the context that QoreInheritedSandboxHelper applied when the thread started (the sandbox of the code that
    // started it), or nullptr: inherited_sandbox_context is that context unless a task's capture replaced it
    // (QoreSandboxCaptureHelper); only this one is not counted for the creator of a capability scope
    // (qore_scope_creator_is_sandboxed())
    const QoreSandboxContext* thread_start_sandbox_context = nullptr;
    const QoreSandboxProvenanceHelper* sandbox_provenance = nullptr;
    //! the innermost detached call of the thread (qore_sandbox_call_detached()), or nullptr: what the thread creates
    //! does not record the trusting managers that it leaves out (qore#7745)
    const QoreSandboxDetachHelper* sandbox_detach = nullptr;
    //! the provenance frames applied for the receivers of method calls, innermost last, with their receivers
    //! (qore_receiver_caller_is_restricted()); a frame that could not be recorded is not in it
    struct ReceiverProvenance {
        const QoreSandboxProvenanceHelper* frame;
        const QoreObject* receiver;
        //! true if the frame was applied by the call of a builtin method of Serializable that serializes its receiver
        bool serializing = false;
        //! true if the frame was applied by the call of a builtin method (see qore_caller_no_host_dirs(); qore#7039)
        bool builtin_method = false;
        DLLLOCAL ReceiverProvenance(const QoreSandboxProvenanceHelper* frame, const QoreObject* receiver)
                : frame(frame), receiver(receiver) {
        }
    };
    std::vector<ReceiverProvenance> receiver_provenance;

    //! a capability set of the thread, set by a ThreadCapabilityScope (qorus#867)
    struct CapabilityScope {
        //! the set (a reference), which is never changed once it is on the stack
        QoreHashNode* caps;
        //! the identity of the scope that set it
        uint64_t gen;
    };
    //! the thread's capability sets, innermost last (see design/thread-capability-scope.md); a new thread has none
    std::vector<CapabilityScope> capability_scopes;

    //! releases the thread's capability sets
    DLLLOCAL void releaseCapabilityScopes(size_t level, ExceptionSink* xsink) {
        while (capability_scopes.size() > level) {
            QoreHashNode* caps = capability_scopes.back().caps;
            capability_scopes.pop_back();
            caps->deref(xsink);
        }
    }
    //! the innermost QoreCallerSandboxHelper that a sandboxed caller created on this thread, if any
    const QoreCallerSandboxHelper* sandboxed_caller = nullptr;
    //! the Programs that compiled the code that runs on the thread in another Program, innermost last (qore#7202)
    /** One entry per hold of such a Program (ProgramThreadCountContextHelper::holdForeignCodeProgram(),
        QoreForeignCodeProgramHold) while the hold lasts: such code enters no Program context, and the code that it
        calls clears QoreRuntimePoState::code_pgm, so only these entries tell that it is on the stack (see
        qore_thread_sandboxed_entered_since()); not for a direct call of a closure, which enters the Program that
        compiled it (its Program context records it); only used by the thread itself
    */
    std::vector<const QoreProgram*> foreign_code_entries;
    //! where each of foreign_code_entries was made: the program context helper current then and the number of active
    //! QoreProgramContextHelper switches, which tell the frame of the code that made it (qore_get_immediate_caller(),
    //! qore#7302); pushed and removed with them
    struct ForeignCodeEntrySwitch {
        const ProgramThreadCountContextHelper* ctx;
        size_t pch_count;
        //! true if the code's Program is sandboxed: the cancellation scopes that the code links are released when the
        //! entry is removed (see cancel_scope_call_depth)
        bool scope_barrier = false;
    };
    std::vector<ForeignCodeEntrySwitch> foreign_code_entry_switches;
    // A Program switch which would otherwise hide a restriction on loading native code.
    const QoreCallerSandboxHelper* native_load_restriction = nullptr;
    // the budgets of the sandbox calls with a time limit that the thread is running (see
    // design/sandbox-resource-limits.md); only used by the thread itself
    QoreSandboxBudgetStack sandbox_budgets;
    const QoreSandboxProvenanceHelper* trusted_policy_boundary = nullptr;
    unsigned trusted_policy_depth = 0;
    //! the sandbox context of the thread when the innermost trusted policy region started (qore#7962)
    /** The policy that the region masks is that of the code that entered it: a context that the code of the region
        sets itself (SandboxManager::callGoverned() and SandboxManager::callGovernedComposed() in a system-policy
        capability) still governs its policy checks
    */
    const QoreSandboxContext* trusted_policy_context = nullptr;

    // current namespace context for parsing
    qore_ns_private* current_ns = nullptr;

    // current implicit argument
    QoreListNode* current_implicit_arg = nullptr;

    //! empty implicit argument lists kept for reuse (see thread_push_single_implicit_arg())
    QoreListNode* spare_implicit_argv[QORE_THREAD_SPARE_IMPLICIT_ARGV];
    //! the number of lists in spare_implicit_argv
    unsigned spare_implicit_argv_count = 0;
    //! an empty argument list with storage for more than LIST_PAD arguments kept for reuse (see
    //! thread_take_call_args())
    QoreListNode* spare_call_args_large = nullptr;

    //! returns true if a spare implicit argument list can be kept
    DLLLOCAL bool canKeepSpareImplicitArgv() const {
        return spare_implicit_argv_count < QORE_THREAD_SPARE_IMPLICIT_ARGV;
    }

    //! keeps an empty implicit argument list for reuse; canKeepSpareImplicitArgv() must be true
    DLLLOCAL void keepSpareImplicitArgv(QoreListNode* argv) {
        assert(canKeepSpareImplicitArgv());
        spare_implicit_argv[spare_implicit_argv_count++] = argv;
#ifdef DEBUG
        qore_dbg_spare_lists.fetch_add(1, std::memory_order_relaxed);
#endif
    }

    //! takes a spare implicit argument list, or returns nullptr if the thread has none
    DLLLOCAL QoreListNode* takeSpareImplicitArgv() {
        if (!spare_implicit_argv_count) {
            return nullptr;
        }
#ifdef DEBUG
        qore_dbg_spare_lists.fetch_sub(1, std::memory_order_relaxed);
#endif
        return spare_implicit_argv[--spare_implicit_argv_count];
    }

    //! takes the larger spare argument list, or returns nullptr if the thread has none
    DLLLOCAL QoreListNode* takeSpareCallArgsLarge() {
        QoreListNode* args = spare_call_args_large;
        if (args) {
            spare_call_args_large = nullptr;
#ifdef DEBUG
            qore_dbg_spare_lists.fetch_sub(1, std::memory_order_relaxed);
#endif
        }
        return args;
    }

    //! keeps an empty argument list with storage for more than LIST_PAD arguments as the larger spare list
    /** @return the list that it replaces, or nullptr if the thread had none
    */
    DLLLOCAL QoreListNode* keepSpareCallArgsLarge(QoreListNode* args) {
        assert(args);
        QoreListNode* old = spare_call_args_large;
        spare_call_args_large = args;
#ifdef DEBUG
        // a list that replaces another leaves the number of spare lists as it is
        if (!old) {
            qore_dbg_spare_lists.fetch_add(1, std::memory_order_relaxed);
        }
#endif
        return old;
    }

    // this data structure is stored in the current Program object on a per-thread basis
    ThreadLocalProgramData* tlpd = nullptr;

    // this data structure contains the set of Program objects that this thread has data in
    ThreadProgramData* tpd;

    // current parsing closure environment
    ClosureParseEnvironment* closure_parse_env = nullptr;

    // current runtime closure environment
    const QoreClosureBase* closure_rt_env = nullptr;

    ArgvRefStack argv_refs;

#ifdef QORE_MANAGE_STACK
    size_t stack_start;
    //! the stack limit; set with setStackLimit(), which publishes it to the thread's TLS
    size_t stack_limit;
    //! the thread's q_thread_stack_limit_tls, once bound (see bindStackLimitTls())
    std::atomic<size_t>* stack_limit_tls = nullptr;
    //! the thread's q_thread_parse_stack_reserve_tls, once bound (see bindStackLimitTls())
    std::atomic<size_t>* parse_stack_reserve_tls = nullptr;
    //! the limit that the floor of a destructor at the stack limit replaced, and the floor (qore#6861)
    size_t destructor_floor_old_limit = 0;
    size_t destructor_floor_limit = 0;
    // this thread's stack size for error reporting
    size_t stack_size;
    // the primary thread only: where its stack starts (the highest address of a stack that grows down) and its full
    // size, as determined when its ThreadData was created; see enforcePrimaryStackSize()
    size_t primary_stack_top = 0;
    size_t primary_stack_size = 0;

#ifdef QORE_CHECKPOINT_STACK
    size_t last_stack_pos = 0;
#endif
#ifdef IA64_64
    size_t rse_limit;
#endif
#endif

    // used to detect output of recursive data structures at runtime
    const_node_set_t node_set;

    // the format bounds context active in this thread, if any
    QoreFormatBoundsContext* format_bounds = nullptr;

    // currently-executing/parsing block's return type
    const QoreTypeInfo* returnTypeInfo = nullptr;

    // parse-time block return type
    const QoreTypeInfo* parse_return_type_info = nullptr;

    // parse-time implicit argument type ($1)
    const QoreTypeInfo* implicit_arg_type_info = nullptr;
    // parse-time type of the second implicit argument ($2): only foldl and foldr give their code a second element
    const QoreTypeInfo* implicit_arg2_type_info = nullptr;
    //! the number of operators that set the implicit arguments (map, select, foldl, ...) around the code that is parsed
    unsigned implicit_arg_ctx_depth = 0;
    //! set when the function or closure body that is parsed reads the implicit arguments of its own call (qore#5805)
    bool* fn_reads_implicit_args = nullptr;

    // current implicit element offset
    int element = 0;

    // start of global thread-local variables for the current thread and program being parsed
    VNode* global_vnode = nullptr;

    // Maintains the conditional parse block count for each file parsed
    ParseConditionalStack* pcs = nullptr;

    // Maintains the %try-module block count for each file
    ParseCountHelper tm;

    // for capturing class names while parsing
    typedef std::vector<std::string> npvec_t;
    npvec_t npvec;
    // for capturing namespace names while parsing
    npvec_t nspvec;

    // used for error handling when merging module code into a Program object
    QoreModuleContext* qmc = nullptr;

    // used to capture the module definition in user modules
    QoreModuleDefContext* qmd = nullptr;

    // used to track the current module context
    const char* module_context_name = nullptr;

    // used to track the current module context path
    const char* module_context_path = nullptr;

    // AbstractQoreModule* with boolean ptr in bit 0
    uintptr_t qmi = 0;

    // user thread-local data
    u_tld_map_t u_tld_map;

    //! the objects of QoreThreadLocalObject that this thread created, released when the thread's data is deleted
    std::vector<std::pair<void (*)(void*), void*>> exit_cleanups;

    // thread-local values
    tlvmap_t tlvmap;

    //! the serials of the deleted variables whose empty entries this thread erases; guarded by tlv_registry.lck
    std::vector<uint64_t> tlv_deleted;

    //! set when tlv_deleted has serials
    std::atomic<bool> tlv_deleted_pending{false};

    // active exception counter
    unsigned active_exceptions = 0;

    //! the number of cancellations and interrupts raised in the thread by qore_check_cancel(); written and read by the
    //! thread only (see qore_get_cancel_raise_count())
    unsigned cancel_raise_count = 0;

    //! true if the thread is a foreign thread
    /** Read by other threads (over the list of threads, for the module programs' uncounted entries), so it is not a
        bit-field: the thread writes its bit-fields (finalizing, for example), which writes the memory location of each
        bit-field of the group; the debugger reads the copy in ThreadProgramData, which outlives this object (qore#7103)
    */
    const bool foreign;

    bool
        try_reexport : 1,
        finalizing : 1,
        //! true while a pool worker releases the thread_local values of its task between tasks
        /** see clear_all_program_thread_local_data(): the destructors run by the release cannot give the thread's
            thread_local variables values, as at the end of a thread (finalizing); set for each release only, so that
            the code that clears the other data of the task (thread resources, the thread-local data of the Programs)
            can assign them, and the next release takes those values
        */
        tlv_clearing : 1,
        //! true during the last pass of the release of the thread-local data of the Programs between the tasks of a
        //! pool worker: save_thread_data() saves nothing then (qore#7398)
        /** see ThreadProgramData::clearAllProgramThreadData(): a destructor run by the release of one family's data
            can save data in the data of a family that was cleared before; the release repeats until no data is
            left, and refuses new data in its last pass, so that it always ends, as that of thread_local variables
            does (tlv_clearing)
        */
        tld_save_refused : 1;

    //! the generation of the work that the thread runs: its own, unique in the process (unlike its TID, which is
    //! reused), or that of the work item of other code that it runs (see runtime_get_thread_generation(), qore#7010)
    uint64_t work_gen = qore_new_work_generation();

    DLLLOCAL ThreadData(int ptid, QoreProgram* p, bool n_foreign = false,
            int n_flags = QTF_NONE) :
            tid(ptid),
            vlock(ptid),
            current_pgm(p),
            tpd(new ThreadProgramData(this, ptid, n_foreign)),
            foreign(n_foreign),
            try_reexport(false),
            finalizing(false),
            tlv_clearing(false),
            tld_save_refused(false) {
        if (p) {
            // the thread runs the Program's code from its start
            qore_publish_type_epoch(type_epoch);
        }
#ifdef QORE_MANAGE_STACK
        if (n_flags & QTF_NO_STACK_GUARD) {
            // No stack guard for lightweight threads (e.g. dedicated async I/O threads)
            // that run pure C++ code with no Qore interpreter overhead
            stack_start = get_stack_pos();
            stack_size = 0;
            stack_limit = 0;
        } else {
            // save this thread's stack size as the default stack size can change
            size_t stack_guard = QORE_STACK_GUARD;
            // on Linux the initial thread's stack is extended automatically, so we put a large number here
            if (tid == initial_thread) {
#ifdef _Q_WINDOWS
                // windows uses a 1MB stack size for the main thread
                stack_size = 1024 * 1024;
#else
#ifdef HAVE_GETRLIMIT
                // the stack resource limit; RLIM_INFINITY means "no limit" (common in containers with
                // `ulimit -s unlimited`), and a limit of 0 is a limit (qore#8031)
                rlimit rl;
                bool have_rlimit = !getrlimit(RLIMIT_STACK, &rl);
                stack_size = q_primary_stack_size_limit(have_rlimit, have_rlimit ? static_cast<uint64_t>(rl.rlim_cur)
                    : 0, have_rlimit && rl.rlim_cur == RLIM_INFINITY);
#else
                stack_size = q_primary_stack_size_limit(false, 0, false);
#endif
                printd(5, "stack size: %lld (%lld)\n", (int64)stack_size, (int64)(get_stack_size()));
#endif
                // issue #4392: add 64K of additional stack in the primary thread
                stack_guard += QORE_PRIMARY_THREAD_EXTRA_STACK_GUARD;
            } else {
                stack_size = get_stack_size();
            }
            stack_start = get_stack_pos();
#ifdef QORE_PRIMARY_STACK_FROM_TOP
            // qore#8031: the size limit of the primary thread's stack counts from the top of the stack, above the
            // arguments and the environment of the process
            size_t primary_top = 0;
            if (tid == initial_thread) {
                primary_top = q_get_primary_stack_top(stack_start, stack_size);
            }
#endif
            // a stack no larger than the guard leaves no usable stack: every stack check then fails, instead of the
            // limit wrapping around and never being reached
            size_t stack_adjusted_size = stack_size > stack_guard ? stack_size - stack_guard : 0;
            printd(5, "ThreadData::ThreadData() stack_adjusted_size: %lld qore_thread_stack_limit: %lld\n",
                (int64)stack_adjusted_size, (int64)qore_thread_stack_limit);
#ifdef QORE_PRIMARY_STACK_FROM_TOP
            if (tid == initial_thread) {
                // a limit of 0 means no limit, so a size larger than the address of the top gives the lowest limit
                stack_limit = primary_top > stack_adjusted_size ? primary_top - stack_adjusted_size : 1;
            } else {
                stack_limit = stack_start - stack_adjusted_size;
            }
#elif defined(STACK_DIRECTION_DOWN)
            stack_limit = stack_start - stack_adjusted_size;
#else
            stack_limit = stack_start + stack_adjusted_size;
#endif // #ifdef QORE_PRIMARY_STACK_FROM_TOP

#ifdef QORE_HAVE_GET_STACK_SIZE
            // For non-initial threads, anchor the limit to the true stack
            // bottom.  stack_start above is captured when this ThreadData is
            // constructed, which can be far below the thread's true stack top
            // when significant native code runs first (e.g. cross-Program /
            // sandboxed execution): deriving the limit from stack_start then
            // shifts it down by that offset and silently consumes the
            // QORE_STACK_GUARD margin, letting deep recursion overflow the real
            // stack before the guard fires.  The initial thread's stack grows
            // on demand and is handled by the size logic above, so it is left
            // untouched.
            if (tid != initial_thread) {
                size_t real_base = 0;
                size_t real_size = 0;
                int stack_bounds_rc = QorePThreadAttr::getCurrentThreadStackBounds(real_base, real_size);
                // the guard is only as large as QORE_STACK_GUARD if the limit is anchored to the true
                // stack bottom; when the bounds cannot be determined the guard silently shrinks by
                // however much native stack was consumed before this ThreadData was constructed, which
                // can exceed QORE_STACK_GUARD entirely (large static TLS, cross-Program execution) and
                // leave the guard inert.  Assert here so a missing platform check cannot turn the
                // re-anchoring below into dead code unnoticed.
                assert(!stack_bounds_rc);
                if (!stack_bounds_rc && real_base && real_size && real_size > stack_guard) {
                    stack_size = real_size;
#ifdef STACK_DIRECTION_DOWN
                    stack_limit = real_base + stack_guard;
#else
                    stack_limit = real_base + real_size - stack_guard;
#endif
                }
            }
#endif // #ifdef QORE_HAVE_GET_STACK_SIZE

            if (tid == initial_thread) {
                // the top and the size of the stack, from which enforcePrimaryStackSize() derives the limit when a
                // runtime enforces the stack size later
#ifdef QORE_PRIMARY_STACK_FROM_TOP
                primary_stack_top = primary_top;
                primary_stack_size = stack_size;
#else
                primary_stack_top = stack_start;
                primary_stack_size = stack_size;
#ifdef QORE_HAVE_GET_STACK_SIZE
                size_t real_base = 0;
                size_t real_size = 0;
                if (!QorePThreadAttr::getCurrentThreadStackBounds(real_base, real_size) && real_base && real_size) {
#ifdef STACK_DIRECTION_DOWN
                    primary_stack_top = real_base + real_size;
#else
                    primary_stack_top = real_base;
#endif
                    // the size reported for a stack that grows on demand can be only the part mapped so far (musl
                    // reports the mapped size of the initial thread's stack), so the size from the resource limit
                    // above is used when it is larger
                    if (real_size > primary_stack_size) {
                        primary_stack_size = real_size;
                    }
                }
#endif // #ifdef QORE_HAVE_GET_STACK_SIZE
#endif // #ifdef QORE_PRIMARY_STACK_FROM_TOP
            }

#ifdef IA64_64
            // RSE stack grows up
            rse_limit = get_rse_bsp() + stack_adjusted_size;
#endif // #ifdef IA64_64
        }
#endif // #ifdef QORE_MANAGE_STACK
    }

#ifdef QORE_MANAGE_STACK
    //! Returns the stack size of the thread less the stack guard, or 0 if the stack is no larger than the guard
    DLLLOCAL size_t getUsableStackSize() const {
        return stack_size > QORE_STACK_GUARD ? stack_size - QORE_STACK_GUARD : 0;
    }
#endif

    //! Links a scope created by this thread as the innermost one (the list takes the reference given)
    DLLLOCAL void linkCancelScope(qore_cancel_scope* scope) {
        assert(!scope->linked);
        scope->prev = cancel_scope_tail;
        scope->next = nullptr;
        if (cancel_scope_tail) {
            cancel_scope_tail->next = scope;
        } else {
            cancel_scope_head = scope;
        }
        cancel_scope_tail = scope;
        scope->link_seq = cancel_scope_seq++;
        scope->call_depth = cancel_scope_call_depth;
        scope->linked = true;
        ++cancel_scope_count;
    }

    //! Unlinks a scope; returns the list's reference to the caller
    DLLLOCAL void unlinkCancelScope(qore_cancel_scope* scope) {
        assert(scope->linked);
        if (scope->prev) {
            scope->prev->next = scope->next;
        } else {
            cancel_scope_head = scope->next;
        }
        if (scope->next) {
            scope->next->prev = scope->prev;
        } else {
            cancel_scope_tail = scope->prev;
        }
        scope->prev = scope->next = nullptr;
        scope->linked = false;
        assert(cancel_scope_count);
        --cancel_scope_count;
    }

    //! Unlinks and dereferences the scopes that have been released on other threads
    DLLLOCAL void sweepCancelScopes() {
        for (qore_cancel_scope* s = cancel_scope_head; s;) {
            qore_cancel_scope* next = s->next;
            if (s->getState() == qore_cancel_scope::RELEASED) {
                unlinkCancelScope(s);
                s->deref();
            }
            s = next;
        }
    }

    //! Releases, unlinks and dereferences the scopes linked with a sequence number of at least \a mark
    /** Used at the end of the thread (\a mark 0) and of each task (see end_thread_cancellation()), so that a scope
        that outlives its task or its thread never delivers a request to the code that the thread runs later
    */
    DLLLOCAL void releaseCancelScopes(int64 mark) {
        for (qore_cancel_scope* s = cancel_scope_tail; s;) {
            qore_cancel_scope* prev = s->prev;
            if (s->link_seq >= mark || s->getState() == qore_cancel_scope::RELEASED) {
                // unlinked first, so that release() does not unlink it again
                unlinkCancelScope(s);
                s->release();
                s->deref();
            }
            s = prev;
        }
    }

    //! Releases, unlinks and dereferences the scopes linked inside calls into sandboxed Programs deeper than
    //! \a depth (see ProgramThreadCountContextHelper::enterSwitched())
    /** The scopes linked during a call are linked after those linked before it, so they are at the end of the list
    */
    DLLLOCAL void releaseCancelScopesAbove(unsigned depth) {
        while (cancel_scope_tail && cancel_scope_tail->call_depth > depth) {
            qore_cancel_scope* s = cancel_scope_tail;
            // unlinked first, so that release() does not unlink it again
            unlinkCancelScope(s);
            s->release();
            s->deref();
        }
    }

    DLLLOCAL ~ThreadData() {
        // a backstop: every site that ends a thread releases its scopes first (end_thread_cancellation())
        releaseCancelScopes(0);
#ifdef QORE_MANAGE_STACK
        // the thread has no limit without its data; deleted by the thread itself
        if (stack_limit_tls) {
            stack_limit_tls->store(0, std::memory_order_relaxed);
        }
#endif
        // the registry keeps no pointer into the map of a thread whose data is deleted
        unregisterThreadLocalVars();

        // the thread's QoreThreadLocalObject objects are released here, when the thread ends (or the main thread's
        // data is deleted by qore_cleanup()), and not by a thread-local destructor
        runExitCleanups();

        // delete all user TLD
        for (auto& i : u_tld_map) {
            if (i.second.destructor) {
                i.second.destructor(i.second.data);
            }
        }

        // an object that a user TLD destructor above used first registered its release after the cleanups ran
        runExitCleanups();

        assert(on_block_exit_list.empty());
        assert(!tpd);
        assert(!trlist->prev);
        delete pcs;
        delete trlist;
        // the spare implicit argument lists are empty: their release runs no code
        while (QoreListNode* argv = takeSpareImplicitArgv()) {
            ExceptionSink xsink;
            argv->deref(&xsink);
            assert(!xsink);
        }
        if (QoreListNode* args = takeSpareCallArgsLarge()) {
            ExceptionSink xsink;
            args->deref(&xsink);
            assert(!xsink);
        }
        // the program call stack and the thread resource list hold no Qore code to run, and the members destroyed
        // after this body run none either, so no QoreThreadLocalObject is first used after the cleanups above; one
        // that were would register a release that never runs
        assert(exit_cleanups.empty());
        // last: the cleanups above can run code that AOT code dispatches by name
        if (aot_dispatch_reader) {
            QoreAOTMethodDispatchReclaimer::release(aot_dispatch_reader);
            // another thread can claim it now: code that still runs with this data must not use it
            aot_dispatch_reader = nullptr;
        }
        aot_dispatch_reader_done = true;
    }

    //! runs the exit cleanups of the thread's QoreThreadLocalObject objects, last registered first
    /** Runs until none is left: an object that is first used while another is released registers one more.
    */
    DLLLOCAL void runExitCleanups() {
        while (!exit_cleanups.empty()) {
            std::pair<void (*)(void*), void*> cleanup = exit_cleanups.back();
            exit_cleanups.pop_back();
            cleanup.first(cleanup.second);
        }
    }

    DLLLOCAL void endFileParsing(bool report_open_blocks) {
        if (pcs) {
            pcs->purge(report_open_blocks);
            delete pcs;
            pcs = 0;
        }
        tm.purge(report_open_blocks);
    }

    DLLLOCAL int getElement() {
        return element;
    }

    DLLLOCAL int saveElement(int n_element) {
        int rc = element;
        element = n_element;
        return rc;
    }

    //! Erases the empty entries of the deleted variables whose values the thread had
    /** The deleting thread released the values; the entries are erased by this thread, which alone changes the map
    */
    DLLLOCAL void eraseDeletedThreadLocalVars() {
        std::vector<uint64_t> deleted;
        {
            AutoLocker al(tlv_registry.lck);
            deleted.swap(tlv_deleted);
            tlv_deleted_pending.store(false, std::memory_order_relaxed);
        }
        for (uint64_t serial : deleted) {
            tlvmap_t::iterator i = tlvmap.find(serial);
            if (i != tlvmap.end()) {
                assert(!i->second.lv.hasValue());
                tlvmap.erase(i);
            }
        }
    }

    //! Releases the thread's values of thread_local variables
    /** Called while the thread's variables cannot be assigned (finalizing or tlv_clearing, see
        thread_local_vars_finalizing()): the destructors run by the release cannot give them values again, so the
        second pass finds none; the destructors can still look variables up, which gives the thread entries without
        values, which the second pass takes out of the registry and erases.  Each value is released in the Program
        owning its variable, which it enters once for all of its values (releaseThreadLocalVarsOfProgram()).

        @param xsink for the exceptions of the destructors, or nullptr to handle the exceptions of each value here
    */
    DLLLOCAL void releaseThreadLocalVars(ExceptionSink* xsink) {
        assert(finalizing || tlv_clearing);
        // ends after the entries without a value were taken out of the registry and erased, when no entry had a
        // value: no code runs after that
        while (true) {
            std::vector<ThreadLocalVarRelease> vals;
            takeEmptyThreadLocalVars(vals);
            if (vals.empty()) {
                break;
            }
            // the values are released by Program, which the thread enters once for all of its values
            std::stable_sort(vals.begin(), vals.end(),
                [](const ThreadLocalVarRelease& a, const ThreadLocalVarRelease& b) -> bool {
                    return a.pgm_id < b.pgm_id || (a.pgm_id == b.pgm_id && a.pgm < b.pgm);
                });
            for (size_t i = 0, e = vals.size(); i < e;) {
                size_t j = i + 1;
                while (j < e && vals[j].pgm == vals[i].pgm && vals[j].pgm_id == vals[i].pgm_id) {
                    ++j;
                }
                if (xsink) {
                    releaseThreadLocalVarsOfProgram(&vals[i], j - i, xsink);
                } else {
                    ExceptionSink local_xsink;
                    releaseThreadLocalVarsOfProgram(&vals[i], j - i, &local_xsink);
                    local_xsink.handleExceptions();
                }
                i = j;
            }
        }
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        finalizing = true;
        // the code of the open capability scopes belongs to the thread's Programs
        releaseCapabilityScopes(0, xsink);
        releaseThreadLocalVars(xsink);

        tpd->del(xsink);
        tpd->deref();
        tpd = nullptr;
        // the destructors run by releasing the thread's Program data can look variables up
        releaseThreadLocalVars(xsink);
    }

    //! Takes the thread's entries out of the thread_local variable registry without releasing their values
    /** For a thread whose data is deleted without del(): the registry must not keep pointers into its map
    */
    DLLLOCAL void unregisterThreadLocalVars() {
        AutoLocker al(tlv_registry.lck);
        for (auto& i : tlvmap) {
            unregisterThreadLocalVarIntern(i.first);
        }
        tlv_deleted.clear();
        tlv_deleted_pending.store(false, std::memory_order_relaxed);
    }

private:
    //! Takes the thread's entry of the given variable out of the registry; called with the registry's lock held
    /** @return true if the entry was registered, false if the variable was released (or it was never registered)
    */
    DLLLOCAL bool unregisterThreadLocalVarIntern(uint64_t serial) {
        auto hi = tlv_registry.vars.find(serial);
        if (hi == tlv_registry.vars.end()) {
            return false;
        }
        bool rc = ThreadLocalVarRegistry::removeHolder(hi->second, this);
        if (hi->second.holders.empty() && hi->second.orphans.empty()) {
            tlv_registry.vars.erase(hi);
        }
        return rc;
    }

    //! Erases the entries without a value, which it takes out of the registry, and returns those with a value
    /** @param vals the entries with a value
    */
    DLLLOCAL void takeEmptyThreadLocalVars(std::vector<ThreadLocalVarRelease>& vals) {
        AutoLocker al(tlv_registry.lck);
        // the entries of the variables released in other threads are not registered anymore, and have no value
        tlv_deleted.clear();
        tlv_deleted_pending.store(false, std::memory_order_relaxed);
        for (tlvmap_t::iterator i = tlvmap.begin(), e = tlvmap.end(); i != e;) {
            // the value cannot change in another thread while the lock is held
            if (i->second.lv.assigned) {
                vals.push_back(ThreadLocalVarRelease{i->first, i->second.pgm, i->second.pgm_id});
                ++i;
                continue;
            }
            unregisterThreadLocalVarIntern(i->first);
            i = tlvmap.erase(i);
        }
    }

    //! Releases the thread's values of the variables of a Program
    /** The thread enters the Program before it takes the values out of the registry, so that the Program's
        teardown, which can run in another thread at the same time, cannot release them as well, and waits while the
        thread releases the values whose release runs code of the Program (tlvReleaseRunsCodeOf()): an object of a
        class of the Program, whose destructor would raise PROGRAM-ERROR once the teardown has marked the Program.
        The thread leaves the Program before it releases the other values, so that the teardown does not wait for
        code of other Programs, which can wait for the thread deleting the Program (a lock that it holds).  If the
        Program's teardown has passed the point after which no other thread can enter it, or the Program has been
        deleted, the values are handed over to the registry: the release of the variable, which follows in the
        Program's teardown or has followed while the variable's values were in the registry, releases them, or, for
        a variable that another Program imports, the release by the last Program holding it.

        The values were released here in whichever state the Program was, often after it had been deleted in
        another thread, and their destructors raised PROGRAM-ERROR.

        @param v the entries of the variables of the Program, which v->pgm and v->pgm_id give
        @param n the number of entries
        @param xsink for the exceptions of the destructors
    */
    DLLLOCAL void releaseThreadLocalVarsOfProgram(const ThreadLocalVarRelease* v, size_t n, ExceptionSink* xsink) {
        // the Program is referenced while it is used; no lock is held when it is looked up and entered, as its
        // teardown releases the variable with the registry's lock
        // the values taken, which are released below; allocated before the Program is entered and any value is taken
        std::unique_ptr<QoreLValue<qore_gvar_ref_u>[]> values(new QoreLValue<qore_gvar_ref_u>[n]);
        ReferenceHolder<QoreProgram> pgm(v->pgm ? qore_program_private::getReferencedProgram(v->pgm, v->pgm_id)
            : nullptr, xsink);
        bool entered = *pgm && qore_program_private::get(**pgm)->enterWithoutContext();
        // values that the thread cannot release in the Program are handed over to the registry
        const bool hand_over = v->pgm && !entered;
        for (size_t i = 0; i < n; ++i) {
            takeThreadLocalVar(v[i].serial, hand_over, values[i]);
        }
        if (entered) {
            // the values whose release runs code of the Program are released while the thread is in it
            for (size_t i = 0; i < n; ++i) {
                if (values[i].assigned && values[i].type == QV_Node && tlvReleaseRunsCodeOf(values[i].v.n, **pgm)) {
                    values[i].removeValue(true).discard(xsink);
                }
            }
            qore_program_private::decThreadCount(**pgm, tid, xsink);
        }
        for (size_t i = 0; i < n; ++i) {
            values[i].removeValue(true).discard(xsink);
        }
    }

    //! Returns true if releasing the given value can run code of the given Program
    /** An object of a class of the Program, or created in it, and a closure of the Program; the elements of lists
        and hashes are checked as well, to a bounded depth (deeper elements count as code of the Program).  The
        members of an object of another class are not checked: their release follows the destructor of the object,
        which runs code of another Program, and the destructors of members of the Program's classes enter it
        themselves.

        @param n the value
        @param pgm the Program
        @param depth the depth of the value in the containers checked
    */
    DLLLOCAL static bool tlvReleaseRunsCodeOf(const AbstractQoreNode* n, const QoreProgram& pgm, unsigned depth = 0) {
        if (!n) {
            return false;
        }
        switch (n->getType()) {
            case NT_OBJECT: {
                const QoreObject* o = static_cast<const QoreObject*>(n);
                if (o->getProgram() == &pgm) {
                    return true;
                }
                const QoreClass* qc = o->getClass();
                return qc && qore_class_private::get(*qc)->spgm.load() == &pgm;
            }
            case NT_RUNTIME_CLOSURE:
                return static_cast<const QoreClosureBase*>(n)->getProgram() == &pgm;
            case NT_LIST: {
                const QoreListNode* l = static_cast<const QoreListNode*>(n);
                if (!qore_list_private::getScanCount(*l)) {
                    return false;
                }
                if (depth >= 8) {
                    return true;
                }
                for (size_t i = 0, e = l->size(); i < e; ++i) {
                    QoreValue ev = l->retrieveEntry(i);
                    if (ev.hasNode() && tlvReleaseRunsCodeOf(ev.getInternalNode(), pgm, depth + 1)) {
                        return true;
                    }
                }
                return false;
            }
            case NT_HASH: {
                const QoreHashNode* h = static_cast<const QoreHashNode*>(n);
                if (!qore_hash_private::getScanCount(*h)) {
                    return false;
                }
                if (depth >= 8) {
                    return true;
                }
                ConstHashIterator hi(h);
                while (hi.next()) {
                    QoreValue ev = hi.get();
                    if (ev.hasNode() && tlvReleaseRunsCodeOf(ev.getInternalNode(), pgm, depth + 1)) {
                        return true;
                    }
                }
                return false;
            }
            default:
                break;
        }
        return false;
    }

    //! Takes the thread's value of the given variable out of its entry, or hands it over to the registry
    /** The entry is left without a value, and erased by the next pass of releaseThreadLocalVars().

        @param serial the serial of the variable
        @param hand_over true if the value is handed over to the registry, false if the thread releases it: it has
        entered the variable's Program, or the variable has no Program
        @param value an lvalue without a value, which takes the value that the thread releases
    */
    DLLLOCAL void takeThreadLocalVar(uint64_t serial, bool hand_over, QoreLValue<qore_gvar_ref_u>& value) {
        tlvmap_t::iterator i = tlvmap.find(serial);
        if (i == tlvmap.end()) {
            return;
        }
        ThreadLocalVarValue& tv = i->second;
        std::unique_ptr<ThreadLocalVarRegistry::Orphan> orphan;
        if (hand_over) {
            orphan.reset(new ThreadLocalVarRegistry::Orphan);
        }
        AutoLocker al(tlv_registry.lck);
        auto hi = tlv_registry.vars.find(serial);
        bool registered = false;
        if (hi != tlv_registry.vars.end()) {
            if (orphan) {
                // reserved before anything changes
                hi->second.orphans.reserve(hi->second.orphans.size() + 1);
            }
            registered = ThreadLocalVarRegistry::removeHolder(hi->second, this);
            if (registered && orphan) {
                if (tv.lv.assigned) {
                    tv.lv.moveValueTo(orphan->lv);
                    hi->second.orphans.push_back(std::move(orphan));
                }
            }
            if (hi->second.holders.empty() && hi->second.orphans.empty()) {
                tlv_registry.vars.erase(hi);
            }
        }
        // the value of an entry that is not registered was taken by the release of its variable, which leaves the
        // entry without a value; the entry has no value afterwards in any case, so the next pass erases it
        if (!registered || !orphan) {
            tv.lv.moveValueTo(value);
        }
    }

public:
    DLLLOCAL void pushName(const char* name) {
        npvec.push_back(name);
    }

    DLLLOCAL std::string popName(std::string& path) {
        assert(!npvec.empty());
        for (auto& i : nspvec) {
            path.append("::");
            path.append(i);
        }
        path.append("::");
        std::string rv = npvec.back();
        npvec.pop_back();
        path.append(rv);
        return rv;
    }

    DLLLOCAL void pushNsName(const char* name) {
        nspvec.push_back(name);
    }

    DLLLOCAL std::string popNsName(std::string& path) {
        assert(!nspvec.empty());
        for (auto& i : nspvec) {
            path.append("::");
            path.append(i);
        }
        std::string rv = nspvec.back();
        nspvec.pop_back();
        return rv;
    }

    DLLLOCAL std::string getNsPath(const char* name) {
        std::string path;
        for (auto& i : nspvec) {
            path.append("::");
            path.append(i);
        }
        path.append("::");
        path.append(name);
        return path;
    }

    DLLLOCAL void parseRollback() {
        npvec.clear();
    }

    DLLLOCAL qore_ns_private* set_ns(qore_ns_private* ns) {
        if (ns == current_ns)
            return ns;

        qore_ns_private* rv = current_ns;
        current_ns = ns;
        return rv;
    }

#ifdef QORE_MANAGE_STACK
    //! Sets the stack limit, and the thread's copy of it in its TLS once bound (see q_thread_stack_reserve_exceeded())
    DLLLOCAL void setStackLimit(size_t limit) {
        stack_limit = limit;
        if (stack_limit_tls) {
            stack_limit_tls->store(limit, std::memory_order_relaxed);
        }
    }

    //! Binds the thread's TLS copies of the stack limit and of the parse stack reserve; called by the thread itself
    //! when its data is set
    DLLLOCAL void bindStackLimitTls() {
        stack_limit_tls = &q_thread_stack_limit_tls;
        stack_limit_tls->store(stack_limit, std::memory_order_relaxed);
        parse_stack_reserve_tls = &q_thread_parse_stack_reserve_tls;
        setParseStackReserve();
    }

    //! Sets the thread's parse stack reserve in its TLS from the stack that it can use (see qore_parse_stack_reserve())
    /** The stack that the thread can use is the stack between the position where its data was created and its stack
        limit, not its stack size less its stack guard: the C library can take the static TLS of the process from the
        top of a thread's stack (glibc does: a thread created with a 128KB stack gets a stack of about 148KB, whose top
        20KB hold the TLS, so that its code has the 128KB less the guard).  Called when the TLS is bound and when the
        stack size of the primary thread is enforced
    */
    DLLLOCAL void setParseStackReserve() {
        if (!parse_stack_reserve_tls) {
            return;
        }
#ifdef STACK_DIRECTION_DOWN
        size_t usable = stack_start > stack_limit ? stack_start - stack_limit : 0;
#else
        size_t usable = stack_limit > stack_start ? stack_limit - stack_start : 0;
#endif
        parse_stack_reserve_tls->store(qore_parse_stack_reserve(usable), std::memory_order_relaxed);
    }

    //! Sets the stack limit of the primary thread when another runtime enforces a maximum stack size on it
    /** The limit is derived from the real start of the stack where it could be determined, and keeps the stack guard
        of the primary thread above the end of the stack that the thread can use.

        @param max_size the maximum stack size enforced on the thread; 0 for no maximum
        @param protected_size the number of bytes at the end of the stack that the thread cannot use
    */
    DLLLOCAL void enforcePrimaryStackSize(size_t max_size, size_t protected_size) {
        assert(tid == initial_thread);
        if (!primary_stack_size) {
            // the thread has no stack limit, or none of its stack is usable (an exhausted stack, see
            // q_get_primary_stack_top()), and keeps its limit
            return;
        }
        size_t size = (max_size && max_size < primary_stack_size) ? max_size : primary_stack_size;
        stack_size = size > protected_size ? size - protected_size : 0;
        size_t stack_guard = QORE_STACK_GUARD + QORE_PRIMARY_THREAD_EXTRA_STACK_GUARD;
        // a stack no larger than the guard leaves no usable stack; see the constructor
        size_t usable = stack_size > stack_guard ? stack_size - stack_guard : 0;
#ifdef STACK_DIRECTION_DOWN
        setStackLimit(primary_stack_top - usable);
#else
        setStackLimit(primary_stack_top + usable);
#endif
        setParseStackReserve();
        printd(5, "ThreadData::enforcePrimaryStackSize() max: %lld protected: %lld size: %lld usable: %lld\n",
            (int64)max_size, (int64)protected_size, (int64)size, (int64)usable);
    }
#endif

    //! the number of saved thread-local data pointers of QoreProgramContextHelper kept in the thread data itself
    static constexpr unsigned PCH_SAVED_INLINE = 32;
    //! the thread-local data that the active QoreProgramContextHelper objects replaced, innermost last
    /** The helper's public layout has room for the Program that it replaces only (modules compiled against it
        allocate it), so the data that it replaces is kept here; the helpers are stack objects, which nest.  The first
        PCH_SAVED_INLINE levels need no allocation; deeper levels are kept in pch_saved_more, which grows as needed
    */
    //! what a QoreProgramContextHelper replaced
    struct ProgramContextSave {
        //! the thread-local data that it replaced
        ThreadLocalProgramData* tlpd;
        //! the program context helper current when it switched, which does not chain it (qore#6852)
        const ProgramThreadCountContextHelper* ctx;
        //! the Program that it replaced (qore#6852)
        QoreProgram* pgm;
        //! the innermost sandbox provenance frame when it switched (qore#7302)
        const QoreSandboxProvenanceHelper* provenance;
    };
    ProgramContextSave pch_saved[PCH_SAVED_INLINE];
    //! the number of entries of pch_saved in use
    unsigned pch_saved_count = 0;
    //! what the helpers nested deeper than PCH_SAVED_INLINE replaced, innermost last
    std::vector<ProgramContextSave> pch_saved_more;

    //! switches the thread's local data for QoreProgramContextHelper, saving the data and the Program that it replaces
    /** If it throws (std::bad_alloc for a helper nested deeper than PCH_SAVED_INLINE), the thread is as it was
    */
    DLLLOCAL void pushProgramContextData(ThreadLocalProgramData* new_tlpd, QoreProgram* old_pgm) {
        if (pch_saved_count == PCH_SAVED_INLINE) {
            pch_saved_more.push_back({tlpd, current_pgm_ctx, old_pgm, sandbox_provenance});
        } else {
            pch_saved[pch_saved_count++] = {tlpd, current_pgm_ctx, old_pgm, sandbox_provenance};
        }
        tlpd = new_tlpd;
    }

    //! restores the thread's local data that the innermost QoreProgramContextHelper replaced
    DLLLOCAL void popProgramContextData() {
        if (!pch_saved_more.empty()) {
            tlpd = pch_saved_more.back().tlpd;
            pch_saved_more.pop_back();
            return;
        }
        assert(pch_saved_count);
        tlpd = pch_saved[--pch_saved_count].tlpd;
    }

    //! returns the innermost sandbox provenance frame when the thread last switched between the code of different
    //! Programs (a program context helper or a QoreProgramContextHelper), or nullptr if there was no switch (qore#7302)
    /** A provenance frame that is the innermost one and is not this one was applied after the switch, by the code that
        runs now
    */
    DLLLOCAL const QoreSandboxProvenanceHelper* latestSwitchProvenance() const {
        size_t n = programContextSaveCount();
        if (n) {
            const ProgramContextSave& s = programContextSave(n - 1);
            if (s.ctx == current_pgm_ctx) {
                return s.provenance;
            }
        }
        return current_pgm_ctx ? current_pgm_ctx->getOldProvenance() : nullptr;
    }

    //! returns the number of active QoreProgramContextHelper switches
    DLLLOCAL size_t programContextSaveCount() const {
        return pch_saved_count + pch_saved_more.size();
    }

    //! returns what the active QoreProgramContextHelper switch with the given index replaced (0 = outermost)
    DLLLOCAL const ProgramContextSave& programContextSave(size_t i) const {
        return i < pch_saved_count ? pch_saved[i] : pch_saved_more[i - pch_saved_count];
    }
};

//! The ThreadData of the current thread
/** A thread-local pointer read directly: the runtime reads it about 20 times per call of Qore code, and
    QoreThreadLocalStorage::get() costs an exported function call and a lookup for each read (qore#7936).  It is set
    when the thread's data is created and cleared when it is deleted, as the storage key was.
*/
static constinit thread_local ThreadData* thread_data_tls = nullptr;

namespace {
//! get() and set() of the thread's data; local to this file, so the pointer is not exported from the library
class ThreadDataTls {
public:
    ThreadData* get() const {
        return thread_data_tls;
    }

    void set(ThreadData* p) {
        thread_data_tls = p;
    }
};
}

static ThreadDataTls thread_data;

//! Sets the Program context of the thread, publishing its type retirement epoch when it enters or leaves Qore code
/** The epoch is published when the context is set from none and cleared when it is cleared (see
    qore_type_retire_epoch; issue #6419).  The exchange is sequentially consistent: the types that the thread reads
    in its code are read after the epoch is published, and the epoch is cleared after the last of them was read.
*/
static inline void set_thread_current_pgm(ThreadData* td, QoreProgram* pgm) {
    if (!td->current_pgm != !pgm) {
        if (pgm) {
            qore_publish_type_epoch(td->type_epoch);
        } else {
            td->type_epoch.store(0, std::memory_order_seq_cst);
        }
    }
    td->current_pgm = pgm;
}

//! Frees the retired declarations that are pending after the thread left Qore code (issue #6419)
/** Called where the thread's outermost exit from Qore code is complete, with no lock of the Program held
*/
static inline void qore_type_retirement_exit_scan(ThreadData* td) {
    if (!td->current_pgm && qore_type_retirement_pending.load(std::memory_order_relaxed)) {
        qore_type_retirement_free();
    }
}

QoreTypeEpochEntryHelper::QoreTypeEpochEntryHelper() {
    ThreadData* td = thread_data.get();
    if (td && !td->type_epoch.load(std::memory_order_relaxed)) {
        qore_publish_type_epoch(td->type_epoch);
        slot = &td->type_epoch;
    }
}

QoreTypeEpochEntryHelper::~QoreTypeEpochEntryHelper() {
    if (slot) {
        slot->store(0, std::memory_order_seq_cst);
    }
}

#ifdef DEBUG
bool qore_thread_has_no_type_epoch() {
    ThreadData* td = thread_data.get();
    return td && !td->type_epoch.load(std::memory_order_relaxed);
}

//! signals the entries of threads into the builtin waits (see dbg_type_wait_entered())
static std::mutex qore_type_wait_entry_lock;
static std::condition_variable qore_type_wait_entry_cond;
//! a process-wide lock: a thread that enters a quiescent wait at the moment of fork() holds it, and the child's first
//! quiescent wait waited forever for it (qore#7549; see design/fork-handlers.md)
static QoreForkStdMutex qore_type_wait_entry_fork_handler{qore_type_wait_entry_lock, QFLR_TYPE_WAIT_ENTRY,
    "type_wait_entry", QFLM_ACQUIRE, {&qore_type_wait_entry_cond}};

//! returns the waits that a thread entered, or -1 if there is no such thread; qore_type_wait_entry_lock is held
static int64 qore_type_dbg_wait_entries_locked(int tid) {
    int64 rv = -1;
    thread_list.anyThreadData([tid, &rv](ThreadData* td) -> bool {
        if (td->tid == tid) {
            rv = td->type_wait_entries;
            return true;
        }
        return false;
    });
    return rv;
}

bool qore_type_dbg_wait_entered(int tid, int64 count, int64 timeout_ms) {
    std::unique_lock<std::mutex> lock(qore_type_wait_entry_lock);
    return qore_type_wait_entry_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms),
        [&]() { return qore_type_dbg_wait_entries_locked(tid) >= count; });
}

int64 qore_type_dbg_wait_entries(int tid) {
    std::lock_guard<std::mutex> lock(qore_type_wait_entry_lock);
    return qore_type_dbg_wait_entries_locked(tid);
}
#endif

QoreTypeQuiescentWaitHelper::QoreTypeQuiescentWaitHelper() {
    ThreadData* td = thread_data.get();
    // a thread outside Qore code is quiescent already; one in a frame that holds a type read through a derived type
    // is not quiescent while it waits
    if (td && !td->type_unsafe_frames && td->type_epoch.load(std::memory_order_relaxed)) {
        // every type the thread read before the wait is read before this store
        td->type_epoch.store(0, std::memory_order_seq_cst);
        slot = &td->type_epoch;
    }
#ifdef DEBUG
    // counted once the thread is quiescent, so that a test that waits for the entry finds it so
    if (td) {
        std::lock_guard<std::mutex> lock(qore_type_wait_entry_lock);
        ++td->type_wait_entries;
        qore_type_wait_entry_cond.notify_all();
    }
#endif
}

QoreTypeQuiescentWaitHelper::~QoreTypeQuiescentWaitHelper() {
    if (slot) {
        qore_publish_type_epoch(*slot);
        if (qore_type_retirement_pending.load(std::memory_order_relaxed)) {
            qore_type_retirement_free();
        }
    }
}

QoreTypeUnsafeFrameHelper::QoreTypeUnsafeFrameHelper() : td(thread_data.get()) {
    if (td) {
        ++static_cast<ThreadData*>(td)->type_unsafe_frames;
    }
}

QoreTypeUnsafeFrameHelper::~QoreTypeUnsafeFrameHelper() {
    if (td) {
        assert(static_cast<ThreadData*>(td)->type_unsafe_frames);
        --static_cast<ThreadData*>(td)->type_unsafe_frames;
    }
}

void qore_type_unsafe_frame_add(int delta) {
    ThreadData* td = thread_data.get();
    if (td) {
        assert(delta > 0 || td->type_unsafe_frames);
        td->type_unsafe_frames += delta;
    }
}

unsigned qore_type_unsafe_frames() {
    ThreadData* td = thread_data.get();
    return td ? td->type_unsafe_frames : 0;
}

namespace {
//! The armed holds of QoreTypeEpochHold: id -> epoch; never destroyed (holds are released at static destruction)
struct QoreTypeEpochHoldRegistry {
    std::mutex m;
    std::map<uint64_t, uint64_t> holds;
    uint64_t next_id = 0;
    //! a leaf lock, taken with the JIT's background queue lock held; a child of fork() gets it free (qore#7549)
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_EPOCH_HOLDS, "type_epoch_holds"};
};

QoreTypeEpochHoldRegistry& type_epoch_hold_registry() {
    static QoreTypeEpochHoldRegistry* r = new QoreTypeEpochHoldRegistry;
    return *r;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreTypeEpochHoldRegistry& type_epoch_hold_registry_init = type_epoch_hold_registry();
}

void QoreTypeEpochHold::arm() {
    release();
    ThreadData* td = thread_data.get();
    uint64_t e = td ? td->type_epoch.load(std::memory_order_seq_cst) : 0;
    QoreTypeEpochHoldRegistry& r = type_epoch_hold_registry();
    if (!e) {
        // the work was read outside Qore code: published as a thread entering it would publish (see
        // qore_publish_type_epoch())
        e = qore_type_retire_epoch.load(std::memory_order_seq_cst);
        {
            std::lock_guard<std::mutex> lock(r.m);
            id = ++r.next_id;
            r.holds[id] = e;
        }
        uint64_t e2 = qore_type_retire_epoch.load(std::memory_order_seq_cst);
        if (e2 != e) {
            std::lock_guard<std::mutex> lock(r.m);
            r.holds[id] = e2;
        }
        return;
    }
    std::lock_guard<std::mutex> lock(r.m);
    id = ++r.next_id;
    r.holds[id] = e;
}

void QoreTypeEpochHold::release() {
    if (!id) {
        return;
    }
    QoreTypeEpochHoldRegistry& r = type_epoch_hold_registry();
    std::lock_guard<std::mutex> lock(r.m);
    r.holds.erase(id);
    id = 0;
}

void QoreTypeEpochHold::abandonAfterFork() noexcept {
    if (!id) {
        return;
    }
    // only the forking thread exists in the child, and the fork handler of the registry, which has a higher rank, has
    // released its lock already: the lock is not taken (see QoreForkHandler); erasing an element cannot throw
    type_epoch_hold_registry().holds.erase(id);
    id = 0;
}

uint64_t qore_type_epoch_hold_min() {
    QoreTypeEpochHoldRegistry& r = type_epoch_hold_registry();
    std::lock_guard<std::mutex> lock(r.m);
    uint64_t rv = 0;
    for (auto& i : r.holds) {
        if (!rv || i.second < rv) {
            rv = i.second;
        }
    }
    return rv;
}

#ifdef DEBUG
std::mutex* qore_thread_type_dbg_fork_lock(const char* name) {
    if (!strcmp(name, "type_wait_entry")) {
        return &qore_type_wait_entry_lock;
    }
    if (!strcmp(name, "type_epoch_holds")) {
        return &type_epoch_hold_registry().m;
    }
    return nullptr;
}

size_t qore_type_epoch_hold_count() {
    QoreTypeEpochHoldRegistry& r = type_epoch_hold_registry();
    std::lock_guard<std::mutex> lock(r.m);
    return r.holds.size();
}
#endif

uint64_t qore_type_retirement_scan(uint64_t below, std::vector<QoreTypeRetirementThread>* threads) {
    // the holds of work handed to threads without an epoch count as threads (see QoreTypeEpochHold)
    uint64_t min_epoch = qore_type_epoch_hold_min();
    if (threads && below && min_epoch && min_epoch < below) {
        threads->push_back(QoreTypeRetirementThread{-1, min_epoch});
    }
    thread_list.anyThreadData([&](ThreadData* td) -> bool {
        uint64_t e = td->type_epoch.load(std::memory_order_seq_cst);
        if (e) {
            if (!min_epoch || e < min_epoch) {
                min_epoch = e;
            }
            if (threads && below && e < below) {
                threads->push_back(QoreTypeRetirementThread{td->tid, e});
            }
        }
        return false;
    });
    return min_epoch;
}

void ThreadEntry::allocate(tid_node* tn, int stat) {
    assert(status == QTS_AVAIL);
    status = stat;
    tidnode = tn;
    joined = false;
    assert(!thread_data);
}

void ThreadEntry::activate(int tid, pthread_t n_ptid, QoreProgram* p, bool foreign, int flags) {
    assert(status == QTS_NA || status == QTS_RESERVED);
    // a QTS_RESERVED entry is reactivated without passing through cleanup(), so a cancellation
    // request delivered during the previous activation would otherwise leak into the new thread and
    // cancel it at its first check point with a stale reason; a QTS_NA entry was allocated with no
    // request (cleanup() clears it), so a request it has now was made for this thread after it was
    // started and before it began running (see QoreThreadList::cancelThread()), and is kept
    if (status == QTS_RESERVED) {
        clearCancelState();
    } else {
        // a new thread has no call budget yet; a limit bit set for a previous thread with this TID is stale (an
        // inherited expired budget sets it again when it is attached); nor has it any cancellation scope
        clearCancelState(QCR_SANDBOX_LIMIT | QCR_SCOPE_CANCEL);
    }
    ptid = n_ptid;
    // The native reaper owns external-lifecycle threads until pthread_join() completes.
    // Set this on activation, before the thread can release/reuse its Qore TID.
    if (flags & QTF_EXTERNAL_LIFECYCLE) {
        joined = true;
    }
    assert(!thread_data);
    assert(!::thread_data.get());
    thread_data = new ThreadData(tid, p, foreign, flags);
    ::thread_data.set(thread_data);
#ifdef QORE_MANAGE_STACK
    // the inline stack checks of the thread read its limit from its TLS (see q_thread_stack_reserve_exceeded())
    thread_data->bindStackLimitTls();
#endif
    // the thread's RuntimeConfig writes the call sites of AST calls directly (QoreRcCallSiteHelper)
    rc_tls_set_call_site_ptr(&thread_data->call_site_loc);
    // the thread's lock-free releases publish in its hazard slot; called on the thread itself, as the thread data is
    // set (see qore_robject_hazard_register())
    qore_robject_hazard_register(tid);
    status = QTS_ACTIVE;
}

void QoreThreadList::activate(int tid, pthread_t ptid, QoreProgram* p, bool foreign, int flags) {
    ThreadData* td;
    {
        AutoLocker al(lck);
        entry[tid].activate(tid, ptid, p, foreign, flags);
        td = entry[tid].thread_data;
    }
    // set lvstack if QoreProgram set; the Program's thread initialization code runs when the thread enters the
    // Program in op_background_thread(), after the Program's thread entry handler, and without the thread list lock:
    // it is user code that can start threads, list them, or check for cancellation, all of which take that lock
    if (p) {
        td->tpd->saveProgram(true);
    }
}

void ThreadEntry::abandonAfterFork() {
    assert(status != QTS_AVAIL);
    delete tidnode;
    tidnode = nullptr;
    // the thread does not exist in the child; its data is not freed, since Programs can still refer to it
    thread_data = nullptr;
    joined = false;
    clearCancelState();
    // the thread's reference to the hub is dropped by the hub's own fork fixup (ProgramThreadHub::forkChild())
    lifecycle_hub = nullptr;
    lifecycle_thread_id = 0;
    lifecycle_pgm_id = 0;
    lifecycle_cancel_gen = 0;
    lifecycle_cancels.clear();
    waiting_on = nullptr;
    waiting_broadcast = nullptr;
    waiting_mutex = nullptr;
    wake_cond = nullptr;
    wake_broadcast = nullptr;
    wake_mutex = nullptr;
    wake_next = -1;
    wake_queued = false;
    wake_busy = false;
    waiting_fd.store(-1, std::memory_order_relaxed);
    wake_reg_depth = 0;
#ifdef DEBUG
    // the thread's wait does not go on in the child, where its TID can be given to another thread
    dbg_in_wait.store(false);
#endif
    // the descriptors are the child's own copies
    closeCancelWakeup();
    // the TID is released as by releaseIntern(): a thread that gets it in the child is not the abandoned thread (a
    // waiter in joinThread() and a cancellation scope of the abandoned thread tell them apart by the count)
    ++release_count;
    status = QTS_AVAIL;
}

void ThreadEntry::cleanup() {
    //printf("ThreadEntry::cleanup() TID %d\n", tidnode ? tidnode->tid : 0);
    assert(status != QTS_AVAIL);
    // delete tidnode from tid_list
    delete tidnode;

    assert(!thread_data);

    if (status != QTS_NA && status != QTS_RESERVED && !joined && ptid) {
        pthread_detach(ptid);
    }

    // clear per-thread cancellation state
    clearCancelState();
    // a background thread clears its hub and takes its claims before its TID is released
    assert(!lifecycle_hub);
    assert(lifecycle_cancels.empty());
    lifecycle_cancel_gen = 0;
    // a thread in a cancellable condition wait unregisters before it returns
    assert(!waiting_on && !waiting_mutex && !wake_queued && !wake_busy);
    // release the thread's cancellation wakeup channel with its TID
    closeCancelWakeup();

    status = QTS_AVAIL;
}

#ifdef HAVE_POLL
// the cancellation wakeup channel: an EVFILT_USER kqueue on macOS, an eventfd on Linux, and a pipe elsewhere; on
// macOS and Linux one descriptor is both the end that is polled and the end that is signalled
#ifdef DARWIN
//! the EVFILT_USER identifier used in each thread's own kqueue
static constexpr uintptr_t QORE_CANCEL_WAKEUP_IDENT = 1;
#elif !defined(__linux__)
//! the write end of each pipe in use as a wakeup channel, indexed by its read end; changed under thread_list.lck
static std::map<int, int> qore_cancel_wakeup_pipe_map;
#endif

#ifndef __linux__
static int qore_set_cloexec_nonblock(int fd, bool nonblock) {
    int fdflags = fcntl(fd, F_GETFD);
    if (fdflags < 0 || fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC) < 0) {
        return -1;
    }
    if (nonblock) {
        int flflags = fcntl(fd, F_GETFL);
        if (flflags < 0 || fcntl(fd, F_SETFL, flflags | O_NONBLOCK) < 0) {
            return -1;
        }
    }
    return 0;
}
#endif

//! creates a wakeup channel and returns the descriptor to poll, or -1 with errno set; thread_list.lck is held
static int qore_cancel_wakeup_create() {
#ifdef DARWIN
    // a kqueue is never inherited over fork(); close-on-exec covers exec()
    int kq = kqueue();
    if (kq < 0) {
        return -1;
    }
    struct kevent ev;
    EV_SET(&ev, QORE_CANCEL_WAKEUP_IDENT, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    if (qore_set_cloexec_nonblock(kq, false) || kevent(kq, &ev, 1, nullptr, 0, nullptr) < 0) {
        int err = errno;
        close(kq);
        errno = err;
        return -1;
    }
    return kq;
#elif defined(__linux__)
    return eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
#else
    int fds[2];
    if (pipe(fds)) {
        return -1;
    }
    if (qore_set_cloexec_nonblock(fds[0], true) || qore_set_cloexec_nonblock(fds[1], true)) {
        int err = errno;
        close(fds[0]);
        close(fds[1]);
        errno = err;
        return -1;
    }
    try {
        qore_cancel_wakeup_pipe_map[fds[0]] = fds[1];
    } catch (...) {
        close(fds[0]);
        close(fds[1]);
        errno = ENOMEM;
        return -1;
    }
    return fds[0];
#endif
}

//! signals a wakeup channel; thread_list.lck is held, so the channel cannot be closed concurrently
static void qore_cancel_wakeup_signal(int fd) {
#ifdef DARWIN
    struct kevent ev;
    EV_SET(&ev, QORE_CANCEL_WAKEUP_IDENT, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
    while (kevent(fd, &ev, 1, nullptr, 0, nullptr) < 0 && errno == EINTR) {
    }
#else
#ifdef __linux__
    uint64_t one = 1;
    int wfd = fd;
#else
    char one = 1;
    std::map<int, int>::const_iterator i = qore_cancel_wakeup_pipe_map.find(fd);
    assert(i != qore_cancel_wakeup_pipe_map.end());
    int wfd = i->second;
#endif
    // EAGAIN means that the channel is already readable, so the waiter wakes up in any case
    while (write(wfd, &one, sizeof one) < 0 && errno == EINTR) {
    }
#endif
}

//! empties a wakeup channel after its thread has cleared waiting_fd, so that the next wait starts unsignalled
static void qore_cancel_wakeup_drain(int fd) {
#ifdef DARWIN
    // EV_CLEAR resets the event when it is retrieved
    struct kevent ev;
    struct timespec ts = {0, 0};
    while (kevent(fd, nullptr, 0, &ev, 1, &ts) < 0 && errno == EINTR) {
    }
#else
    // the descriptor is non-blocking: read until EAGAIN
    char buf[64];
    while (true) {
        ssize_t rc = read(fd, buf, sizeof buf);
        if (rc > 0 || (rc < 0 && errno == EINTR)) {
            continue;
        }
        break;
    }
#endif
}
#endif

void ThreadEntry::closeCancelWakeup() {
#ifdef HAVE_POLL
    // a thread clears waiting_fd before it returns from a wait, and only the thread itself waits on its channel
    assert(waiting_fd.load(std::memory_order_relaxed) == -1);
    if (wake_fd == -1) {
        return;
    }
#ifdef DARWIN
    // a kqueue is not inherited over fork(): in a child the descriptor number is not ours to close
    if (wake_pid == getpid()) {
        close(wake_fd);
    }
#else
    // an inherited eventfd or pipe is this process's own copy: closing it leaves the parent's channel intact
    close(wake_fd);
#ifndef __linux__
    std::map<int, int>::iterator i = qore_cancel_wakeup_pipe_map.find(wake_fd);
    assert(i != qore_cancel_wakeup_pipe_map.end());
    close(i->second);
    qore_cancel_wakeup_pipe_map.erase(i);
#endif
#endif
    wake_fd = -1;
    wake_pid = 0;
#endif
}

void ThreadProgramData::delProgram(QoreProgram* pgm) {
    //printd(5, "ThreadProgramData::delProgram() this: %p pgm: %p\n", this, pgm);
    bool listed;
    {
        AutoLocker al(pslock);
        pgm_set_t::iterator i = pgm_set.find(pgm);
        listed = i != pgm_set.end();
        if (listed) {
            // the structure of the thread's records is changed under the stripe lock (see
            // qore_program_private_base::recordLock()), as the thread's Programs can be torn down by other threads
            std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
            pgm_set.erase(i);
        }
    }
    //printd(5, "ThreadProgramData::delProgram() this: %p deref pgm: %p\n", this, pgm);
    // the dependency reference on the Program is released by whoever unlists the Program: here, or the thread's end
    // (del()); this can never cause the program to go out of scope because it's always called when the reference
    // count > 1, therefore *xsink = 0 is OK
    if (listed) {
        pgm->depDeref();
    }
    // the reference to this object that saveProgram() took belongs to the Program's entry for the thread
    // (pgm_data_map), which the Program releases here (qore_program_private::clearProgramThreadData()): an ending
    // thread that has unlisted the Program already leaves the entry to the Program while the Program's data is
    // cleared (endThread() fails then), so the reference is released here in any case
    deref();
}

#ifdef DEBUG
//! the steps of entries into other Programs that fail with std::bad_alloc, one bit per site
static std::atomic<unsigned> dbg_program_entry_fail_sites{0};

void qore_dbg_fail_next_program_entry(int site) {
    if (site < 0) {
        dbg_program_entry_fail_sites.store(0, std::memory_order_seq_cst);
        return;
    }
    assert(site < 32);
    dbg_program_entry_fail_sites.fetch_or(1u << site, std::memory_order_seq_cst);
}

bool qore_dbg_program_entry_fails(int site) {
    const unsigned bit = 1u << site;
    return dbg_program_entry_fail_sites.fetch_and(~bit, std::memory_order_seq_cst) & bit;
}
#endif

bool ThreadProgramData::saveProgram(bool runtime, bool* first_entry) {
    QoreProgram* pgm = td->current_pgm;
    ThreadLocalProgramData* old_tlpd = td->tlpd;
    if (first_entry) {
        *first_entry = false;
    }
    // the thread's data in the Program is created on its first entry, and only then is the Program recorded in the
    // thread; a failure of either step leaves neither (issue #6198): the Program cannot be torn down meanwhile, as
    // the entry holds its thread count (or the module cleanup, which tears down module Programs, has not stopped the
    // uncounted entries)
    bool first = qore_program_private::setThreadVarData(pgm, this, td->tlpd, false);
    if (first) {
        try {
            AutoLocker al(pslock);
            assert(pgm_set.find(pgm) == pgm_set.end());
#ifdef DEBUG
            if (qore_dbg_program_entry_fails(QDPES_PROGRAM_SET)) {
                throw std::bad_alloc();
            }
#endif
            // fork() waits for the change (see qore_program_private_base::recordLock()); the record and the references
            // that go with it are one change, so that a child process created with fork() releases what it finds
            std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
            QORE_DBG_RECORD_CHANGE(QPRS_THREAD_PROGRAMS, qore_program_private::get(*pgm));
            pgm_set.insert(pgm);
            // the reference belongs to the Program's entry for the thread (see delProgram())
            ref();
            pgm->depRef();
        } catch (...) {
            qore_program_private::removeThreadVarData(pgm, this);
            td->tlpd = old_tlpd;
            throw;
        }
        QORE_DBG_RECORD_CHANGE(QPRS_THREAD_PROGRAMS_DONE, qore_program_private::get(*pgm));
        printd(5, "ThreadProgramData::saveProgram() this: %p pgm: %p\n", this, pgm);
        if (first_entry) {
            *first_entry = true;
        }
    }
    // once the thread's data is recorded: a failure leaves an entry that the thread or the Program releases as any
    // other, and a partial instantiation is resumed on the next entry (doTopLevelInstantiation())
    if (runtime) {
#ifdef DEBUG
        if (qore_dbg_program_entry_fails(QDPES_INSTANTIATION)) {
            throw std::bad_alloc();
        }
#endif
        qore_program_private::instantiateThreadVarData(*pgm, *td->tlpd);
    }
    return first;
}

bool ThreadProgramData::canRunDebugCallbacks() const {
    // not td->foreign: the debugger reads it from a Program's records of its threads, also of a thread that has ended,
    // whose data has been freed (qore#7103)
    return !foreign;
}

QoreHashNode* ThreadProgramData::getThreadDataRef(qore_program_private* root, bool create, bool& final, bool ref) {
    AutoLocker al(pslock);
    tld_map_t::iterator i = tld_map.lower_bound(root);
    if (i != tld_map.end() && i->first == root) {
        if (ref) {
            i->second->ref();
        }
        return i->second;
    }
    if (!create) {
        return nullptr;
    }
    // the root is valid: the calling thread runs code of a Program of the family, which keeps the root valid
    if (root->registerThreadData(this)) {
        final = true;
        return nullptr;
    }
    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
    {
        // fork() waits for the change (see qore_program_private_base::recordLock()); the root's stripe lock is not
        // held here
        std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
        QORE_DBG_RECORD_CHANGE(QPRS_THREAD_DATA, root);
        tld_map.insert(i, tld_map_t::value_type(root, h));
    }
    if (ref) {
        h->ref();
    }
    return h;
}

QoreHashNode* ThreadProgramData::getOrphanThreadDataRef(bool ref) {
    AutoLocker al(pslock);
    tld_map_t::iterator i = tld_map.find(nullptr);
    if (i == tld_map.end()) {
        QoreHashNode* h = new QoreHashNode(autoTypeInfo);
        std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
        i = tld_map.insert(tld_map_t::value_type(nullptr, h)).first;
    }
    if (ref) {
        i->second->ref();
    }
    return i->second;
}

QoreHashNode* ThreadProgramData::detachThreadData(qore_program_private* root) {
    AutoLocker al(pslock);
    tld_map_t::iterator i = tld_map.find(root);
    if (i == tld_map.end()) {
        return nullptr;
    }
    QoreHashNode* h = i->second;
    {
        std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
        tld_map.erase(i);
    }
    return h;
}

void ThreadProgramData::freeAllThreadData(ExceptionSink* xsink) {
    while (true) {
        tld_map_t m;
        {
            AutoLocker al(pslock);
            if (tld_map.empty()) {
                break;
            }
            {
                // the roots' stripe locks are taken below, after this one is released
                std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
                m.swap(tld_map);
            }
            // while this thread holds its pslock and has data in a family, the family's root cannot be freed: the
            // root's teardown needs this lock to free this thread's data
            for (auto& i : m) {
                if (i.first) {
                    i.first->unregisterThreadData(this);
                }
            }
        }
        // no lock is held here: dereferencing a hash can run destructors, which can save thread-local data again;
        // the loop frees that too
        for (auto& i : m) {
            i.second->deref(xsink);
        }
    }
}

void ThreadProgramData::del(ExceptionSink* xsink) {
    // the thread's local data in the Programs is deleted now: the cache of the data of module Programs must not return
    // it to the destructors that run below
    module_pgm_cache_disabled = true;
    for (ModuleProgramDataCacheEntry& e : module_pgm_cache) {
        e = ModuleProgramDataCacheEntry();
    }

    // the destructors run below can enter Programs again, which records them and the thread's data in them again,
    // and save thread-local data again: the data is purged until none is left, so that no record of a Program and no
    // reference to it is left behind
    while (true) {
        // free the thread's thread-local data in all Program families first, as the old per-Program finalization did
        freeAllThreadData(xsink);

        // first purge all data
        {
            SafeDerefHelper sdh(xsink);

            // remove and finalize all thread-local data in all referenced programs
            {
                AutoLocker al(pslock);
                for (auto& i : pgm_set) {
                    qore_program_private::get(*i)->finalizeThreadData(this, sdh);
                }
            }
        }

        // purge thread data in contained programs
        while (true) {
            QoreProgram* pgm;
            {
                AutoLocker al(pslock);
                pgm_set_t::iterator i = pgm_set.begin();
                if (i == pgm_set.end())
                    break;

                pgm = (*i);
                std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
                pgm_set.erase(i);
            }
            //printd(5, "ThreadProgramData::del() this: %p pgm: %p\n", this, pgm);
#ifdef DEBUG
            {
                dbg_after_unlist_t hook = dbg_after_unlist.load();
                if (hook) {
                    hook(td->tid, pgm);
                }
            }
#endif
            // the dependency reference keeps the Program alive for endThread(); once the Program is no longer in
            // pgm_set, its own teardown cannot release this reference, so it can be the last one
            bool ended = !qore_program_private::get(*pgm)->endThread(this, xsink);
            pgm->depDeref();
            // the reference to this object belongs to the Program's entry for the thread: it is released here only if
            // the thread removed the entry (endThread() succeeded); otherwise the Program releases it with the entry
            // when its data is cleared (see delProgram())
            if (ended) {
                deref();
            }
        }

        // the destructors run above can have saved thread-local data or entered a Program again
        AutoLocker al(pslock);
        if (pgm_set.empty() && tld_map.empty()) {
            break;
        }
    }
}

#ifdef DEBUG
std::atomic<ThreadProgramData::dbg_after_unlist_t> ThreadProgramData::dbg_after_unlist{nullptr};

namespace {
//! the IDs of the ThreadProgramData objects that exist; see ThreadProgramData::dbgWaitReleased()
struct ThreadProgramDataLiveCount {
    std::mutex m;
    std::condition_variable cond;
    //! the ID of the last object created
    int64 last_id = 0;
    std::set<int64> live;
    //! a leaf lock, taken whenever thread data is created or destroyed, also in the child of fork()
    QoreForkStdMutex fork_handler{m, QFLR_LEAF, "tpd_live_count", QFLM_ACQUIRE, {&cond}};
};

ThreadProgramDataLiveCount& tpd_live_count() {
    // not destroyed, as threads can exit while static objects are destroyed
    static ThreadProgramDataLiveCount* c = new ThreadProgramDataLiveCount;
    return *c;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] ThreadProgramDataLiveCount& tpd_live_count_init = tpd_live_count();
}

int64 ThreadProgramData::dbgRegister() {
    ThreadProgramDataLiveCount& c = tpd_live_count();
    std::lock_guard<std::mutex> l(c.m);
    int64 id = ++c.last_id;
    c.live.insert(id);
    return id;
}

void ThreadProgramData::dbgUnregister(int64 id) {
    ThreadProgramDataLiveCount& c = tpd_live_count();
    std::lock_guard<std::mutex> l(c.m);
    size_t n = c.live.erase(id);
    assert(n == 1);
    (void)n;
    c.cond.notify_all();
}

bool ThreadProgramData::dbgWaitReleased(int64 id, int64 timeout_ms) {
    ThreadProgramDataLiveCount& c = tpd_live_count();
    std::unique_lock<std::mutex> l(c.m);
    return c.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [&c, id]() { return !c.live.count(id); });
}
#endif

int ThreadProgramData::gettid() {
    // not td->tid: the thread's data is freed when the thread ends, while Programs can still hold this object
    return tid;
}

//! An entry of the thread cleanup list (tclist)
/** The threads that end walk the list with no lock while it is changed (qore#8090): a node is published with a
    release store of the pointer that links it, and is never freed, also once it has been unlinked (see tcl_retired)
    and when the process exits (see ~ThreadCleanupList()), so a walker never reads freed memory; an unlinked node
    keeps its next pointer, so a walker that is on it goes on with the nodes after it.
*/
class ThreadCleanupNode {
public:
    qtdest_t func;
    void* arg;
    //! the next node of the list, read by the walkers with acquire loads
    std::atomic<ThreadCleanupNode*> next{nullptr};
    //! the next node unlinked before this one (see tcl_retired)
    ThreadCleanupNode* next_retired = nullptr;
};

//! The first node of the thread cleanup list, the most recently added one; read by the walkers with acquire loads
/** Constant-initialized, so that a module that adds its function before the ThreadCleanupList object is constructed
    (a module linked into the executable) does not lose it.
*/
static std::atomic<ThreadCleanupNode*> tcl_head{nullptr};
//! Serializes the changes of the thread cleanup list; never held while a cleanup function runs
static std::mutex tcl_lock;
//! The nodes unlinked from the list, one for each registration removed (also of a function and argument added more
//! than once), never freed, as threads that are ending can still be on them (qore#8090)
static ThreadCleanupNode* tcl_retired = nullptr;

class ThreadParams {
public:
    AbstractQoreNode* fc;
    int tid;
    QoreProgram* pgm;

    DLLLOCAL ThreadParams(AbstractQoreNode* f, int t) : fc(f), tid(t), pgm(getProgram()){
    }
};

// this constructor must only be called with the QoreThreadList lock held
tid_node::tid_node(int ntid) {
    tid = ntid;
    next = nullptr;
    prev = thread_list.tid_tail;
    if (!thread_list.tid_head) {
        thread_list.tid_head = this;
    } else {
        thread_list.tid_tail->next = this;
    }
    thread_list.tid_tail = this;
}

// this destructor must only be called with the QoreThreadList lock held
tid_node::~tid_node() {
    if (prev) {
        prev->next = next;
    } else {
        thread_list.tid_head = next;
    }
    if (next) {
        next->prev = prev;
    } else {
        thread_list.tid_tail = prev;
    }
}

//! The helper of a background expression and the values of its parameters, for the thread that runs it
class BGThreadHelper {
public:
    QoreBackgroundHelperCode code;
    //! the generic specialization whose code started the thread, if any: the helper's IR is its own (issue #5765)
    /** Taken when the thread is created, so the specialization outlives its cache entry and the call that started the
        thread; released when the thread is done
    */
    QoreSpecializedIRRef owner;
    //! the helper's parameters
    std::vector<LocalVar*> params;
    //! the value of each parameter: referenced, owned until the thread instantiates the parameters
    std::vector<QoreValue> values;

    DLLLOCAL BGThreadHelper(const QoreBackgroundHelperCode& code) : code(code),
            owner(qore_ref_helper_specialization(code.ir)) {
    }

    DLLLOCAL ~BGThreadHelper() {
        assert(values.empty());
    }

    //! releases the values of the parameters, if they have not been instantiated
    DLLLOCAL void discardValues(ExceptionSink* xsink) {
        for (QoreValue& v : values) {
            v.discard(xsink);
        }
        values.clear();
    }

    //! runs the helper with its parameters instantiated with the values, which they take
    DLLLOCAL QoreValue run(ExceptionSink* xsink) {
        assert(params.size() == values.size());
        size_t num = params.size();
        for (size_t i = 0; i < num; ++i) {
            params[i]->instantiate(values[i]);
        }
        values.clear();
        // the parameters are uninstantiated in reverse order however the helper returns
        class ParamUninstantiator {
        public:
            ParamUninstantiator(const std::vector<LocalVar*>& params, ExceptionSink* xsink)
                    : params(params), xsink(xsink) {
            }

            ~ParamUninstantiator() {
                for (size_t i = params.size(); i; --i) {
                    params[i - 1]->uninstantiate(xsink);
                }
            }

        private:
            const std::vector<LocalVar*>& params;
            ExceptionSink* xsink;
        } param_uninstantiator(params, xsink);
        return qore_run_background_helper(code, xsink);
    }
};

//! makes the type arguments of the generic code that started a background thread current in the thread (qore#5732)
/** The type arguments of the starting code's call (its own type parameters) and its receiver type (the type
    parameters of its class)
*/
class BGTypeParamInstantiationHelper {
public:
    DLLLOCAL BGTypeParamInstantiationHelper(const QoreTypeParamInstantiation& inst,
            const QoreTypeInfo* receiver_type_info) : inst_set(!inst.empty()),
            receiver_set(receiver_type_info != nullptr) {
        if (inst_set) {
            old_inst = runtime_set_type_param_instantiation(&inst);
        }
        if (receiver_set) {
            old_receiver_type_info = runtime_set_receiver_type_info(receiver_type_info);
        }
        // the thread runs with types that the starting thread read through derived types (issue #6419)
        unsafe = inst_set || QoreParameterizedClassTypeInfo::isUnsafeReceiver(receiver_type_info);
        if (unsafe) {
            qore_type_unsafe_frame_add(1);
        }
    }

    DLLLOCAL ~BGTypeParamInstantiationHelper() {
        if (inst_set) {
            runtime_set_type_param_instantiation(old_inst);
        }
        if (receiver_set) {
            runtime_set_receiver_type_info(old_receiver_type_info);
        }
        if (unsafe) {
            qore_type_unsafe_frame_add(-1);
        }
    }

private:
    const QoreTypeParamInstantiation* old_inst = nullptr;
    const QoreTypeInfo* old_receiver_type_info = nullptr;
    bool inst_set;
    bool receiver_set;
    bool unsafe;
};

class BGThreadParams {
private:
    // call_obj: get and reference the current stack object, if any, for the new call stack
    QoreObject* call_obj;

    DLLLOCAL ~BGThreadParams() {
    }

public:
    QoreObject* obj = nullptr;
    //! true if the thread checks that \a obj has not been deleted when it starts (see QoreBackgroundHelperSelf)
    /** Always for a background call of a method of the object; the thread of a helper whose calls through self are
        elsewhere in the expression holds the object without checking it, as each call checks it (qore#5973)
    */
    bool check_obj = true;
    const qore_class_private* class_ctx;

    QoreValue fc;
    //! the helper and the values of its parameters, for a background expression evaluated by a helper
    std::unique_ptr<BGThreadHelper> helper;
    QoreProgram* pgm;
    std::vector<QoreObject*> closure_objs;
    //! the sandbox of the starting code, which governs the new thread as its outermost caller, or nullptr
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    //! the run-time parse options of the starting code, which the new thread runs with (qore#6208)
    // the thread runs as part of the lent Program call that starts it, if any (qore#7693)
    QoreThreadRuntimeParseOptions runtime_po = QoreThreadRuntimeParseOptions::captureForThreadWithLentCall();
    //! the caller Program of the starting code, which the code of the new thread has as its caller (qore#6852)
    std::unique_ptr<QoreCallerProgramCapture> caller{new QoreCallerProgramCapture};
    //! true if the starting thread runs the module cleanup or work that it handed over; the new thread is then part
    //! of the cleanup (see qore_module_cleanup_delegation())
    bool module_cleanup_delegate = qore_module_cleanup_delegation();
    int tid;
    const QoreProgramLocation* loc;
    //! the identity of the thread for its Program's lifecycle events
    ProgramThreadIdentity identity;
    //! the type arguments of the generic code that starts the thread, which its expression runs with (qore#5732)
    /** A copy: the instantiation of the starting code's call ends with that call, which the thread can outlive
    */
    QoreTypeParamInstantiation type_param_inst;
    //! the receiver type of the code that starts the thread, which binds the type parameters of its class (qore#5732)
    const QoreTypeInfo* receiver_type_info = nullptr;
    //! the declarations that the type arguments and the receiver type name, kept while the thread lives: the starting
    //! thread read them through derived types, and the new thread publishes a later epoch (issue #6419)
    std::vector<std::unique_ptr<QoreExternalTypeDeclRefs>> type_decl_refs;
    bool registered = false,
        started = false;

    DLLLOCAL BGThreadParams(QoreValue f, int t, std::vector<QoreObject*>&& n_closure_objs,
            std::unique_ptr<QoreInheritedSandbox>&& n_sandbox, ExceptionSink* xsink)
        : fc(f), pgm(getProgram()), closure_objs(std::move(n_closure_objs)), sandbox(std::move(n_sandbox)),
            tid(t) {
        assert(xsink);
        {
            ThreadData* td = thread_data.get();
            call_obj = td->current_obj;
            class_ctx = td->current_class;
            loc = td->runtime_loc ? td->runtime_loc : &loc_builtin;
            setIdentity(*td);
        }
        setTypeParamInstantiation();

        //printd(5, "BGThreadParams::BGThreadParams(f: %p (%s %d), t: %d) this: %p call_obj: %p '%s' cc: %p '%s' "
        //    "fct: %d\n", f, f->getTypeName(), f->getType(), t, this, call_obj,
        //    call_obj ? call_obj->getClassName() : "n/a", class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a",
        //    fc->getType());

        if (preregister(xsink)) {
            return;
        }

        qore_type_t fctype = fc.getType();
        if (fctype == NT_SELF_CALL) {
            SelfFunctionCallNode* sfcn = fc.get<SelfFunctionCallNode>();
            // the background copy of a self call holds the object of the starting code, on which the call is made: a
            // background expression nested in another one starts its thread in the thread of the outer one, which has
            // no object of its own (qore#5971)
            if (const SetSelfFunctionCallNode* set_self = dynamic_cast<const SetSelfFunctionCallNode*>(sfcn)) {
                call_obj = set_self->getSelf();
            }
            // issue #3223: do not override local class context if available
            if (!class_ctx) {
                const QoreClass* qc = sfcn->getClass();
                if (qc) {
                    class_ctx = qore_class_private::get(*qc);
                } else if (sfcn->isAbstractCall()) {
                    // an unqualified call of an abstract method has no parse-time class (issue #3070); its class
                    // context is the class of the call
                    class_ctx = sfcn->getClassContext();
                }
            }

            //printd(5, "BGThreadParams::BGThreadParams() sfcn: %p class: '%s' method: '%s' static: %d\n", sfcn,
            //    class_ctx->name.c_str(), sfcn->getMethod()->getName(), sfcn->getMethod()->isStatic());

            // issue #2653: calling a static method from inside a non-static method in the background operator
            // incorrectly extends the lifetime of the object
            // issue #5917: a self call can have no method: an implicit copy() call, and a call that the AOT runtime
            // dispatches by name (see SelfFunctionCallNode::backgroundCallIsStatic())
            if (!sfcn->backgroundCallIsStatic(call_obj)) {
                //printd(5, "BGThreadParams::BGThreadParams() real object method call: %p\n", call_obj);
                // must have a current object if an in-object method call is being executed
                // (i.e. $.method())
                // we reference the object so it won't go out of scope while the thread is running
                obj = call_obj;
                // the background copy of a self call (SetSelfFunctionCallNode) holds the object of the starting code,
                // so there is one here; a call dispatched by name is not assumed to have one, however
                assert(obj || (!sfcn->getMethod() && !sfcn->isCopyCall()));
                if (obj) {
                    obj->realRef();
                    call_obj = nullptr;
                }
            }
        }

        if (call_obj) {
            call_obj->tRef();
        }
    }

    //! creates the parameters of a thread evaluating a background expression with its helper
    /** @param n_helper the helper and the values of its parameters
        @param self_mode how the helper uses the object of the starting code: when it calls methods of the object, the
        thread holds it while it runs
    */
    DLLLOCAL BGThreadParams(std::unique_ptr<BGThreadHelper>&& n_helper, QoreBackgroundHelperSelf self_mode, int t,
            std::vector<QoreObject*>&& n_closure_objs, std::unique_ptr<QoreInheritedSandbox>&& n_sandbox,
            ExceptionSink* xsink)
        : helper(std::move(n_helper)), pgm(getProgram()), closure_objs(std::move(n_closure_objs)),
            sandbox(std::move(n_sandbox)), tid(t) {
        assert(xsink);
        {
            ThreadData* td = thread_data.get();
            call_obj = td->current_obj;
            class_ctx = td->current_class;
            loc = td->runtime_loc ? td->runtime_loc : &loc_builtin;
            setIdentity(*td);
        }
        setTypeParamInstantiation();

        if (preregister(xsink)) {
            return;
        }

        // the object is held for the thread's duration, as for a background call of a method of the object
        // (issue #2653: only when a method of the object is called)
        if (self_mode != QBHS_NONE && call_obj) {
            obj = call_obj;
            obj->realRef();
            call_obj = nullptr;
            // the object is checked when the thread starts only for a call of a method of the object, as with the
            // AST interpreter; the calls of a larger expression check it when they are made (qore#5973)
            check_obj = self_mode == QBHS_CHECKED;
        }

        if (call_obj) {
            call_obj->tRef();
        }
    }

    //! copies the type arguments and the receiver type of the generic code that starts the thread, if any
    DLLLOCAL void setTypeParamInstantiation() {
        const QoreTypeParamInstantiation* inst = runtime_get_type_param_instantiation();
        if (inst && !inst->empty()) {
            type_param_inst = *inst;
            for (const QoreTypeInfo* ti : type_param_inst.type_args) {
                type_decl_refs.emplace_back(new QoreExternalTypeDeclRefs(ti));
            }
        }
        receiver_type_info = runtime_get_receiver_type_info();
        if (QoreParameterizedClassTypeInfo::isUnsafeReceiver(receiver_type_info)) {
            type_decl_refs.emplace_back(new QoreExternalTypeDeclRefs(receiver_type_info));
        }
    }

    //! records the identity of the new thread and of the starting thread
    /** The starting thread is the parent only if it is a background thread of the same Program: the subscribers of
        a Program never see the threads of another one
    */
    DLLLOCAL void setIdentity(const ThreadData& td) {
        identity.thread_id = program_thread_new_id();
        identity.parent_tid = q_gettid();
        identity.parent_thread_id = td.bg_pgm_id == pgm->getProgramId() ? td.bg_thread_id : 0;
    }

    //! preregisters the new thread in the Program; returns -1 if an exception was raised
    DLLLOCAL int preregister(ExceptionSink* xsink) {
        if (qore_program_private::preregisterNewThread(*pgm, xsink)) {
            call_obj = nullptr;
            return -1;
        }

        registered = true;
        return 0;
    }

    DLLLOCAL void del() {
        // decrement program's thread count
        if (started) {
            qore_program_private::decThreadCount(*pgm, tid, nullptr);
            //printd(5, "BGThreadParams::del() this: %p pgm: %p\n", this, pgm);
            pgm->depDeref();
        } else if (registered) {
            qore_program_private::cancelPreregistration(*pgm);
        }

        delete this;
    }

    DLLLOCAL void startThread(ExceptionSink& xsink) {
        // register the new tid
        bool cancel = qore_program_private::registerNewThread(*pgm, tid);
        started = true;
        //printd(5, "BGThreadParams::startThread() this: %p pgm: %p\n", this, pgm);
        pgm->depRef();
        if (cancel) {
            thread_list.cancelThread(tid, "Program thread cancellation requested", pgm->getProgramId());
        }
    }

    /*
    DLLLOCAL QoreObject* getCallObject() {
        return obj ? obj : call_obj;
    }
    */

    DLLLOCAL QoreObject* getContextObject() {
        return obj;
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) {
        fc.discard(xsink);
        if (helper) {
            helper->discardValues(xsink);
        }
        derefClosureObjs(xsink);
        derefObj(xsink);
        derefCallObj();
    }

    //! releases the expression without evaluating it, for a thread that could not enter its Program
    DLLLOCAL void discardExpression(ExceptionSink* xsink) {
        fc.discard(xsink);
        fc = QoreValue();
        if (helper) {
            helper->discardValues(xsink);
            helper.reset();
        }
        derefClosureObjs(xsink);
    }

    DLLLOCAL void derefClosureObjs(ExceptionSink* xsink) {
        for (QoreObject* obj : closure_objs) {
            obj->realDeref(xsink);
        }
        closure_objs.clear();
    }

    DLLLOCAL void derefCallObj() {
        // dereference call object if present
        if (call_obj) {
            call_obj->tDeref();
            call_obj = nullptr;
        }
    }

    DLLLOCAL void derefObj(ExceptionSink* xsink) {
        if (obj) {
            obj->realDeref(xsink);
            obj = nullptr;
        }
    }

    DLLLOCAL QoreValue exec(ExceptionSink* xsink) {
        //printd(5, "BGThreadParams::exec() this: %p fc: %p (%s %d)\n", this, fc, fc->getTypeName(), fc->getType());
        QoreValue rv;
        if (helper) {
            rv = helper->run(xsink);
            helper.reset();
        } else {
            rv = fc.eval(xsink);
            fc.discard(xsink);
            fc = QoreValue();
        }
        derefClosureObjs(xsink);
        return rv;
    }
};

ThreadCleanupList::ThreadCleanupList() {
    // the list is constant-initialized (see tcl_head); a module can have added its function already
}

ThreadCleanupList::~ThreadCleanupList() {
    // the nodes are not freed: the destructor runs while the process exits, which does not join its other threads,
    // and a thread that is ending (a foreign thread that q_deregister_foreign_thread() detaches) can be walking the
    // list or running one of its functions then, with no lock; freeing them would let it read freed memory, and
    // waiting for it could wait for as long as a function of a module runs.  The storage stays reachable from
    // tcl_head and tcl_retired, and is released with the process (qore#8090)
}

void qore_thread_cleanup_list_ops::execImpl(ThreadCleanupList*) {
    // no lock: the list can be changed meanwhile (see ThreadCleanupNode)
    for (ThreadCleanupNode* w = tcl_head.load(std::memory_order_acquire); w;
            w = w->next.load(std::memory_order_acquire)) {
        w->func(w->arg);
    }
}

void ThreadCleanupList::push(qtdest_t func, void* arg) {
    ThreadCleanupNode* w = new ThreadCleanupNode;
    w->func = func;
    w->arg = arg;
    std::lock_guard<std::mutex> guard(tcl_lock);
    w->next.store(tcl_head.load(std::memory_order_relaxed), std::memory_order_relaxed);
    // publishes the node with its fields to the threads that walk the list
    tcl_head.store(w, std::memory_order_release);
}

//! Unlinks a node of the thread cleanup list and keeps it until the end of the process; tcl_lock must be held
/** @param link the pointer that links \a w (tcl_head or the next pointer of the node before it)
*/
static void tcl_unlink(std::atomic<ThreadCleanupNode*>& link, ThreadCleanupNode* w) {
    // w keeps its next pointer: a thread that is on it goes on with the nodes after it
    link.store(w->next.load(std::memory_order_relaxed), std::memory_order_release);
    w->next_retired = tcl_retired;
    tcl_retired = w;
}

bool ThreadCleanupList::remove(qtdest_t func, void* arg) {
    std::lock_guard<std::mutex> guard(tcl_lock);
    std::atomic<ThreadCleanupNode*>* link = &tcl_head;
    for (ThreadCleanupNode* w = link->load(std::memory_order_relaxed); w; w = link->load(std::memory_order_relaxed)) {
        if (w->func == func && w->arg == arg) {
            tcl_unlink(*link, w);
            return true;
        }
        link = &w->next;
    }
    return false;
}

void ThreadCleanupList::pop(bool exec) {
    ThreadCleanupNode* w;
    {
        std::lock_guard<std::mutex> guard(tcl_lock);
        w = tcl_head.load(std::memory_order_relaxed);
        if (!w) {
            return;
        }
        tcl_unlink(tcl_head, w);
    }
    // the function runs with no lock held, as it does when a thread ends; the node is kept, so it stays valid
    if (exec) {
        w->func(w->arg);
    }
}

#ifdef QORE_MANAGE_STACK
#ifdef QORE_CHECKPOINT_STACK
void checkpoint_stack_pos(const char* where) {
    ThreadData* td = thread_data.get();
    size_t p = get_stack_pos();
    printd(5, "checkpoint '%s': last: %p - p: %p = %d\n", where, td->last_stack_pos, p, td->last_stack_pos - p);
    td->last_stack_pos = p;
}
#endif

#if defined(__linux__)
size_t linux_get_stack_start_pos() {
    QoreFile f;
    if (!f.open("/proc/self/stat")) {
        QoreString ln;
        f.readLine(ln);

        // find last ')' char
        ssize_t off = ln.rfind(')');
        if (off > 0) {
            bool ok = true;
            for (unsigned i = 0; i < 26; ++i) {
                ssize_t next = ln.find(' ', off);
                if (next < 0) {
                    ok = false;
                    break;
                }
                off = next + 1;
            }
            if (ok) {
                size_t npos = strtoll(ln.c_str() + off, 0, 10);
                printd(5, "linux_get_stack_start_pos() stack start: %llx\n", (unsigned long long)npos);
                return npos;
            }
        }
    }

    return 0;
}
#endif

#if QORE_DESTRUCTOR_STACK_SLICE > 0
// sets the floor for a destructor whose stack check failed (see destructor_stack_floor, qore#6861) and returns true if
// the stack position is above it; called by the failing stack checks only, so that a destructor costs nothing more
static QORE_INTERN_NOINLINE QORE_INTERN_COLD bool destructor_stack_floor(ThreadData* td, size_t pos, size_t reserve) {
    // only while a destructor runs, and once: the destructors that it runs share the floor
    unsigned depth = q_object_destructor_depth();
    if (!depth || q_destructor_floor_depth() || !td->stack_limit) {
        return false;
    }
    // a sandbox's stack is never extended: not in a call into a sandbox with a stack size limit, whatever the
    // object, whether its limit is the limit in force or not (a deferred deletion's elided stack moves the limit, and
    // a call that starts with less stack left than its limit does not apply it), nor where a sandbox's stack is closed
    if (td->sandbox_budgets.isStackLost() || td->sandbox_budgets.isStackLimitLost()
        || td->sandbox_budgets.hasStackBudget()) {
        return false;
    }
    size_t old_limit = td->stack_limit;
#ifdef STACK_DIRECTION_DOWN
    size_t floor = old_limit > QORE_DESTRUCTOR_STACK_SLICE ? old_limit - QORE_DESTRUCTOR_STACK_SLICE : 1;
#else
    size_t floor = old_limit < SIZE_MAX - QORE_DESTRUCTOR_STACK_SLICE ? old_limit + QORE_DESTRUCTOR_STACK_SLICE
        : SIZE_MAX;
#endif
    td->destructor_floor_old_limit = old_limit;
    td->destructor_floor_limit = floor;
    td->setStackLimit(floor);
    q_set_destructor_floor_depth(depth);
#ifdef STACK_DIRECTION_DOWN
    return floor <= pos && pos - floor >= reserve;
#else
    return floor >= pos && floor - pos >= reserve;
#endif
}
#endif

//! Raises the exception of a call whose stack is beyond the thread's limit
/** A sandbox call can have tightened the limit (see qore_sandbox_tighten_stack()), or closed the stack because its
    limits cannot be enforced, or because the code of another tenant was entered in a trusted build (qore#6536).  Out
    of line and cold, so that the stack check of every call stays small

    @return -1
*/
static __attribute__((noinline, cold)) int raise_stack_limit(ExceptionSink* xsink, ThreadData* td) {
    if (td->sandbox_budgets.isIsolationRefused()) {
        td->sandbox_budgets.raiseIsolation(xsink, "call");
        return -1;
    }
    if (td->sandbox_budgets.isStackLost()) {
        td->sandbox_budgets.raiseLost(xsink, "call");
        return -1;
    }
    if (int64 sandbox_bytes = td->sandbox_budgets.findStackLimit(td->stack_limit)) {
        QoreSandboxBudgetStack::raiseStackLimit(xsink, sandbox_bytes);
        return -1;
    }
    xsink->raiseException("STACK-LIMIT-EXCEEDED", "this thread's stack has exceeded the stack size limit " \
        "(%lu bytes)", td->getUsableStackSize());
    return -1;
}

//! Returns true if entering a Program does nothing: the thread runs in it, with its local data of the Program
/** The case of ProgramThreadCountContextHelper::set() that returns at once, and so cannot fail; every other case enters
    the Program.  qore_reference_resolution_check() uses the same test to know that resolving a reference enters no
    Program (qore#7264), so the two cannot differ.
*/
static __attribute__((always_inline)) inline bool thread_program_entry_is_noop(const ThreadData* td,
        const QoreProgram* pgm) {
    return pgm == td->current_pgm && td->tlpd && td->entry_pgm == pgm && !td->cancel_defer_count
        && !td->dtor_cancel_defer_count;
}

static int check_stack_intern(ExceptionSink* xsink, ThreadData* td) {
#ifdef IA64_64
    //printd(5, "check_stack() bsp current: %p limit: %p\n", get_rse_bsp(), td->rse_limit);
    if (td->rse_limit < get_rse_bsp()) {
        xsink->raiseException("STACK-LIMIT-EXCEEDED", "this thread's stack has exceeded the IA-64 RSE (Register " \
            "Stack Engine) stack size limit (%ld bytes)", td->getUsableStackSize());
        return -1;
    }
#endif
    size_t pos = get_stack_pos();

#ifdef STACK_DIRECTION_DOWN
    //printd(5, "check_stack() current: %p limit: %p start: %p size: 0x%llx: depth: %lld\n", get_stack_pos(),
    //    td->stack_limit, td->stack_start, td->stack_size, td->stack_start - pos);
#else
    //printd(5, "check_stack() current: %p limit: %p start: %p size: 0x%llx: depth: %lld\n", get_stack_pos(),
    //    td->stack_limit, td->stack_start, td->stack_size, pos - td->stack_start);
#endif

#ifdef STACK_DIRECTION_DOWN
    if (td->stack_limit > pos) {
#else
    if (td->stack_limit < pos) {
#endif
#if QORE_DESTRUCTOR_STACK_SLICE > 0
        // a destructor runs on a slice of the stack guard (qore#6861)
        if (destructor_stack_floor(td, pos, 0)) {
            return 0;
        }
#endif
        return raise_stack_limit(xsink, td);
    }

    return 0;
}

int check_stack(ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    return check_stack_intern(xsink, td);
}

int check_stack(void* thread_data_ptr, ExceptionSink* xsink) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    return check_stack_intern(xsink, td);
}

// the stack check of check_stack_intern() for a frame that is not allocated yet (qore#6414); a function of its own, so
// that the check of every call is not changed
int check_stack_reserve(ExceptionSink* xsink, size_t reserve) {
    ThreadData* td = thread_data.get();
    // a thread with no stack guard (QTF_NO_STACK_GUARD) has no limit
    if (!td->stack_limit) {
        return 0;
    }
    size_t pos = get_stack_pos();
#ifdef STACK_DIRECTION_DOWN
    if (td->stack_limit <= pos && pos - td->stack_limit >= reserve) {
#else
    if (td->stack_limit >= pos && td->stack_limit - pos >= reserve) {
#endif
        return 0;
    }
#if QORE_DESTRUCTOR_STACK_SLICE > 0
    // a destructor runs on a slice of the stack guard (qore#6861)
    if (destructor_stack_floor(td, pos, reserve)) {
        return 0;
    }
#endif
    // the frame does not fit: raised as check_stack_intern() raises it for the limit
    return raise_stack_limit(xsink, td);
}
#endif

size_t qore_sandbox_tighten_stack(int64 bytes, size_t& saved) {
#ifdef QORE_MANAGE_STACK
    assert(bytes > 0);
    ThreadData* td = thread_data.get();
    saved = td->stack_limit;
    size_t pos = get_stack_pos();
    size_t limit;
#ifdef STACK_DIRECTION_DOWN
    // the lowest address the call may reach; a thread with no stack guard (0) has no limit of its own
    limit = static_cast<size_t>(bytes) >= pos ? 1 : pos - static_cast<size_t>(bytes);
    if (td->stack_limit && limit <= td->stack_limit) {
        return 0;
    }
#else
    limit = static_cast<size_t>(bytes) > SIZE_MAX - pos ? SIZE_MAX : pos + static_cast<size_t>(bytes);
    if (td->stack_limit && limit >= td->stack_limit) {
        return 0;
    }
#endif
    td->setStackLimit(limit);
    return limit;
#else
    // no stack guard on this platform; see check_stack()
    saved = 0;
    return 0;
#endif
}

#ifdef DEBUG
int64 qore_sandbox_dbg_cpu_used() {
    ThreadData* td = thread_data.get();
    const QoreSandboxCallBudget* budget = td ? td->sandbox_budgets.findCPUBudget() : nullptr;
    return budget ? qore_sandbox_dbg_measure_cpu(budget) : -1;
}

int64 qore_sandbox_dbg_budget_frames() {
    ThreadData* td = thread_data.get();
    return td ? static_cast<int64>(td->sandbox_budgets.frameCount()) : 0;
}
#endif

void qore_sandbox_restore_stack(size_t saved) {
#ifdef QORE_MANAGE_STACK
    thread_data.get()->setStackLimit(saved);
#endif
}

bool q_thread_stack_smaller_than_default() {
#ifdef QORE_MANAGE_STACK
    ThreadData* td = thread_data.get();
    // the primary thread's stack is the process's: it counts as enough stack, as does a thread with no stack limit
    if (!td || td->tid == initial_thread || !td->stack_limit) {
        return false;
    }
    // the size that new threads are created with; set_default_thread_stack_size() can change it
    return td->stack_size < q_thread_get_stack_size();
#else
    return false;
#endif
}

void q_destructor_stack_floor_leave() {
#if defined(QORE_MANAGE_STACK) && QORE_DESTRUCTOR_STACK_SLICE > 0
    ThreadData* td = thread_data.get();
    // the helpers that move the limit restore it in the reverse order; a limit set for the thread itself while the
    // destructor ran (enforcePrimaryStackSize()) is kept
    if (td->stack_limit == td->destructor_floor_limit) {
        td->setStackLimit(td->destructor_floor_old_limit);
    }
    td->destructor_floor_old_limit = td->destructor_floor_limit = 0;
#endif
}

QoreElidedStackHelper::QoreElidedStackHelper(size_t elided) {
#ifdef QORE_MANAGE_STACK
    ThreadData* td = thread_data.get();
    // a thread with no stack guard has no limit (see QTF_NO_STACK_GUARD)
    if (!elided || !td || !td->stack_limit) {
        return;
    }
    old_limit = td->stack_limit;
#ifdef STACK_DIRECTION_DOWN
    // a limit beyond the stack's start makes every check fail, as the recursion would have
    td->setStackLimit(elided > SIZE_MAX - old_limit ? SIZE_MAX : old_limit + elided);
#else
    // a limit of zero means no limit: the recursion would have exceeded the limit anywhere
    td->setStackLimit(elided >= old_limit ? 1 : old_limit - elided);
#endif
    shifted = true;
#endif
}

QoreElidedStackHelper::~QoreElidedStackHelper() {
#ifdef QORE_MANAGE_STACK
    if (shifted) {
        thread_data.get()->setStackLimit(old_limit);
    }
#endif
}

size_t QoreElidedStackHelper::getStackPos() {
#ifdef QORE_MANAGE_STACK
    return get_stack_pos();
#else
    return 0;
#endif
}

size_t QoreElidedStackHelper::getStackUsedSince(size_t outer_pos) {
#ifdef QORE_MANAGE_STACK
    size_t pos = get_stack_pos();
#ifdef STACK_DIRECTION_DOWN
    return outer_pos > pos ? outer_pos - pos : 0;
#else
    return pos > outer_pos ? pos - outer_pos : 0;
#endif
#else
    return 0;
#endif
}

int q_check_stack(ExceptionSink* xsink) {
#ifdef QORE_MANAGE_STACK
    return check_stack(xsink);
#else
    return 0;
#endif
}

void inc_active_exceptions(int diff) {
    ThreadData* td = thread_data.get();
    assert(diff == 1 || diff < 0);
    // the count is unsigned: a thread cannot handle more exceptions than are counted on it, which a sink that hands
    // its exceptions to another thread without ExceptionSink::markExternallyManaged() would do
    assert(diff == 1 || td->active_exceptions >= static_cast<unsigned>(-diff));
    td->active_exceptions += diff;
}

bool thread_data_saves_refused() {
    ThreadData* td = thread_data.get();
    return td && td->tld_save_refused;
}

bool thread_local_vars_finalizing() {
    ThreadData* td = thread_data.get();
    // the values of a thread are released when it ends, and between the tasks of a pool worker: the destructors run
    // then cannot give its variables values again, or the release would never end
    return td && (td->finalizing || td->tlv_clearing);
}

void get_thread_local_lvalue(uint64_t serial, const QoreProgram* pgm, qore_program_id_t pgm_id,
        QoreLValue<qore_gvar_ref_u>*& lvar, bool& is_new) {
    assert(serial);
    ThreadData* td = thread_data.get();
    // erasing the empty entries of deleted variables leaves the entries of the others in place
    if (td->tlv_deleted_pending.load(std::memory_order_acquire)) {
        td->eraseDeletedThreadLocalVars();
    }
    tlvmap_t::iterator i = td->tlvmap.lower_bound(serial);
    if (i == td->tlvmap.end() || i->first != serial) {
        i = td->tlvmap.emplace_hint(i, std::piecewise_construct, std::forward_as_tuple(serial),
            std::forward_as_tuple(pgm, pgm_id));
        is_new = true;
        try {
            AutoLocker al(tlv_registry.lck);
            tlv_registry.vars[serial].holders.push_back(ThreadLocalVarRegistry::Holder{td, &i->second.lv});
        } catch (...) {
            // an entry is registered for as long as it is in the map
            td->tlvmap.erase(i);
            throw;
        }
    } else {
        is_new = false;
    }
    lvar = &i->second.lv;
}

const QoreProgram* qore_get_thread_local_var_owner(qore_program_id_t& pgm_id) {
    // a variable is created in the Program that parses or loads it
    const QoreProgram* pgm = getProgram();
    pgm_id = pgm ? pgm->getProgramId() : 0;
    return pgm;
}

void release_thread_local_var(uint64_t serial, ExceptionSink* xsink) {
    if (!serial) {
        return;
    }
    // the values as they were in the entries of the threads; released outside the registry's lock
    std::unique_ptr<QoreLValue<qore_gvar_ref_u>[]> values;
    size_t count = 0;
    // the values that threads handed over to the registry (see ThreadData::releaseThreadLocalVarsOfProgram())
    std::vector<std::unique_ptr<ThreadLocalVarRegistry::Orphan>> orphans;
    {
        AutoLocker al(tlv_registry.lck);
        auto i = tlv_registry.vars.find(serial);
        if (i == tlv_registry.vars.end()) {
            return;
        }
        std::vector<ThreadLocalVarRegistry::Holder>& holders = i->second.holders;
        // the memory is allocated before any entry changes, so that the rest cannot fail
        values.reset(new QoreLValue<qore_gvar_ref_u>[holders.size()]);
        for (ThreadLocalVarRegistry::Holder& h : holders) {
            h.td->tlv_deleted.reserve(h.td->tlv_deleted.size() + 1);
        }
        for (ThreadLocalVarRegistry::Holder& h : holders) {
            // no thread uses a deleted variable: its value is taken out of the thread's entry, which its thread
            // erases; the value is moved as it is, as releasing it can take other locks (the lock of an object whose
            // real reference mark is removed) and wait
            h.lvar->moveValueTo(values[count++]);
            h.td->tlv_deleted.push_back(serial);
            h.td->tlv_deleted_pending.store(true, std::memory_order_release);
        }
        orphans.swap(i->second.orphans);
        tlv_registry.vars.erase(i);
    }
    // the values are released outside the lock: their destructors can run code
    for (size_t j = 0; j < count; ++j) {
        values[j].removeValue(true).discard(xsink);
    }
    for (std::unique_ptr<ThreadLocalVarRegistry::Orphan>& o : orphans) {
        o->lv.removeValue(true).discard(xsink);
    }
}

QoreProgram* get_set_program_call_context(QoreProgram* new_pgm) {
    ThreadData* td = thread_data.get();
    QoreProgram* pgm = td->call_program_context;
    td->call_program_context = new_pgm;
    return pgm;
}

void set_program_call_context(QoreProgram* new_pgm) {
    thread_data.get()->call_program_context = new_pgm;
}

// returns the current call context if set, otherwise the current program context
/* this function is exported in the public Qore API
*/
QoreProgram* qore_get_call_program_context() {
    ThreadData* td = thread_data.get();
    assert(td);
    QoreProgram* rv = td->call_program_context;
    return rv ? rv : td->current_pgm;
}

QoreAbstractModule* set_reexport(QoreAbstractModule* m, bool current_reexport, bool& old_reexport) {
    ThreadData* td = thread_data.get();
    uintptr_t rv = td->qmi;
    if (rv & 1) {
        old_reexport = true;
        rv ^= 1;
    } else
        old_reexport = false;

    td->qmi = (uintptr_t)m;
    if (current_reexport)
        td->qmi |= 1;

    return (QoreAbstractModule*)rv;
}

void set_reexport(QoreAbstractModule* m, bool reexport) {
    ThreadData* td = thread_data.get();
    td->qmi = (uintptr_t)m;
    if (reexport)
        td->qmi |= 1;
}

QoreAbstractModule* get_reexport_module() {
    // the low bit is the reexport flag of the module's own load
    return (QoreAbstractModule*)(thread_data.get()->qmi & ~(uintptr_t)1);
}

// returns 1 if data structure is already on stack, 0 if not (=OK)
int thread_push_container(const AbstractQoreNode* n) {
    std::pair<const_node_set_t::iterator, bool> rv = thread_data.get()->node_set.insert(n);
    return !rv.second;
}

QoreFormatBoundsContext* thread_get_format_bounds() {
    return thread_data.get()->format_bounds;
}

void thread_set_format_bounds(QoreFormatBoundsContext* ctx) {
    thread_data.get()->format_bounds = ctx;
}

void thread_pop_container(const AbstractQoreNode* n) {
    ThreadData* td = thread_data.get();

    const_node_set_t::iterator i = td->node_set.find(n);
    assert(i != td->node_set.end());
    td->node_set.erase(i);
}

int thread_ref_set(const lvalue_ref* r) {
    ThreadData* td = thread_data.get();
    if (td->ref_stack.contains(r)) {
        return -1;
    }
    td->ref_stack.push(r);
    return 0;
}

void thread_ref_remove(const lvalue_ref* r) {
    thread_data.get()->ref_stack.pop(r);
}

//! The checks of qore_reference_resolution_check() and qore_reference_fast_resolution_enter(), in the order of
//! RuntimeReferenceHelperBase: the entry into the Program, the stack, the circular reference
static __attribute__((always_inline)) inline int reference_resolution_check_intern(ThreadData* td,
        const QoreProgram* pgm, const lvalue_ref* r, ExceptionSink* xsink) {
    // the entry into the Program does nothing only in the case of ProgramThreadCountContextHelper::set() that returns
    // at once (no Program, or thread_program_entry_is_noop()); the others enter the Program, which can fail
    if (pgm && !thread_program_entry_is_noop(td, pgm)) {
        return 0;
    }
    // the stack check of RuntimeReferenceHelperBase
    if (check_stack_intern(xsink, td)) {
        return -1;
    }
    // a reference being resolved raises CIRCULAR-REFERENCE-ERROR
    if (td->ref_stack.contains(r)) {
        return 0;
    }
    return 1;
}

int qore_reference_resolution_check(const QoreProgram* pgm, const lvalue_ref* r, ExceptionSink* xsink) {
    return reference_resolution_check_intern(thread_data.get(), pgm, r, xsink);
}

int qore_reference_fast_resolution_enter(const QoreProgram* pgm, const lvalue_ref* r, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    int rc = reference_resolution_check_intern(td, pgm, r, xsink);
    if (rc == 1) {
        // as thread_ref_set() of RuntimeReferenceHelperBase
        td->ref_stack.push(r);
    }
    return rc;
}

LocalVarValue* thread_instantiate_lvar() {
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    assert(tlpd && "thread_instantiate_lvar called without tlpd - missing ProgramThreadCountContextHelper");
    LocalVarValue* var = tlpd->lvstack.instantiate();
    // Set declaration order for proper cleanup ordering (issue #5168)
    var->setDeclOrder(tlpd->getNextVarOrder());
    return var;
}

void thread_uninstantiate_lvar(ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    td->tlpd->lvstack.uninstantiate(xsink);
}

void thread_uninstantiate_self() {
    ThreadData* td = thread_data.get();
    td->tlpd->lvstack.uninstantiateSelf();
}

LocalVarValue* thread_find_lvar(const char* id) {
    ThreadData* td = thread_data.get();
    //printd(5, "thread_find_lvar() pgm: %p tlpd: %p id: %s\n", td->current_pgm, td->tlpd, id);
    return td->tlpd->lvstack.find(id);
}

LocalVarValue* thread_try_find_lvar(const char* id) {
    ThreadData* td = thread_data.get();
    //printd(5, "thread_try_find_lvar() pgm: %p tlpd: %p id: %s\n", td->current_pgm, td->tlpd, id);
    return td->tlpd->lvstack.findMaybe(id);
}

LocalVarValue* thread_find_lvar(const LocalVar* local) {
    ThreadData* td = thread_data.get();
    return td->tlpd->lvstack.find(local);
}

LocalVarValue* thread_try_find_lvar(const LocalVar* local) {
    ThreadData* td = thread_data.get();
    return td->tlpd->lvstack.findMaybe(local);
}

ClosureVarValue* thread_instantiate_closure_var(const char* n_id, const QoreTypeInfo* typeInfo, QoreValue& nval,
        bool assign, bool read_only) {
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    // Get declaration order for this stack entry (issue #5168)
    uint64_t order = tlpd->getNextVarOrder();
    ClosureVarValue* cvv = tlpd->cvstack.instantiate(n_id, typeInfo, nval, assign, order, read_only);
    return cvv;
}

bool thread_closure_var_on_stack(const ClosureVarValue* cvv) {
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    if (!tlpd) {
        return false;
    }
    return tlpd->cvstack.hasCvv(cvv);
}

ClosureVarValue* thread_instantiate_closure_var(const LocalVar* local, const QoreTypeInfo* runtimeTypeInfo,
        QoreValue& nval, bool assign) {
    // Binding can allocate. Finish it before changing the variable stack or transferring the initial value.
    ClosureVarValue* cvv = local->createClosureValue(runtimeTypeInfo, nval, assign);
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    return tlpd->cvstack.instantiateNew(cvv, tlpd->getNextVarOrder());
}

void thread_instantiate_closure_var(ClosureVarValue* cvar) {
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    // Get declaration order for this stack entry (issue #5168)
    // The order is stored per-stack-entry, NOT on the shared ClosureVarValue object,
    // because the same object can be pushed multiple times or across different threads
    uint64_t order = tlpd->getNextVarOrder();
    tlpd->cvstack.instantiate(cvar, order);
}

void thread_uninstantiate_closure_var(ExceptionSink* xsink) {
    thread_data.get()->tlpd->cvstack.uninstantiate(xsink);
}

ClosureVarValue* thread_find_closure_var(const char* id) {
    return thread_data.get()->tlpd->cvstack.find(id);
}

ClosureVarValue* thread_try_find_closure_var(const char* id) {
    return thread_data.get()->tlpd->cvstack.try_find(id);
}

ClosureVarValue* thread_try_find_closure_var_in_current_frame(const char* id) {
    return thread_data.get()->tlpd->cvstack.try_find_in_current_frame(id);
}

const QoreClosureBase* thread_set_runtime_closure_env(const QoreClosureBase* current) {
    ThreadData* td = thread_data.get();
    const QoreClosureBase* rv = td->closure_rt_env;
    td->closure_rt_env = current;
    return rv;
}

namespace {
//! the next declaration sequence number of a local variable
std::atomic<uint64_t> local_var_decl_seq{0};
}

uint64_t LocalVar::getNextDeclarationSeq() {
    return local_var_decl_seq.fetch_add(1, std::memory_order_relaxed);
}

bool LocalVarDeclarationOrder::operator()(const LocalVar* a, const LocalVar* b) const {
    uint64_t sa = a->getDeclarationSeq();
    uint64_t sb = b->getDeclarationSeq();
    // a copy of a variable has the sequence number of the original; the address orders them
    return sa != sb ? sa < sb : a < b;
}

cvv_vec_t* thread_get_closure_vars_for_vlist(const LVarSet* vlist) {
    if (!vlist || vlist->empty()) {
        return nullptr;
    }

    cvv_vec_t* cv = nullptr;
    for (lvar_set_t::const_iterator i = vlist->begin(), e = vlist->end(); i != e; ++i) {
        LocalVar* lv = *i;
        ClosureVarValue* frame_cvv = thread_try_find_closure_var_in_current_frame(lv->getName());
        ClosureVarValue* env_cvv = thread_try_get_runtime_closure_var(lv);
        ClosureVarValue* cvv = frame_cvv ? frame_cvv : env_cvv;
        if (!cvv) {
            cvv = thread_try_find_closure_var(lv->getName());
        }
        assert(cvv);
        if (!cvv) {
            continue;
        }
        if (!cv) {
            cv = new cvv_vec_t;
        }
        cv->push_back(cvv->refSelf());
    }
    return cv;
}

const QoreTypeInfo* parse_set_implicit_arg_type_info(const QoreTypeInfo* ti) {
    ThreadData* td = thread_data.get();
    const QoreTypeInfo* rv = td->implicit_arg_type_info;
    td->implicit_arg_type_info = ti;
    return rv;
}

const QoreTypeInfo* parse_get_implicit_arg_type_info() {
    return thread_data.get()->implicit_arg_type_info;
}

const QoreTypeInfo* parse_set_implicit_arg2_type_info(const QoreTypeInfo* ti) {
    ThreadData* td = thread_data.get();
    const QoreTypeInfo* rv = td->implicit_arg2_type_info;
    td->implicit_arg2_type_info = ti;
    return rv;
}

const QoreTypeInfo* parse_get_implicit_arg2_type_info() {
    return thread_data.get()->implicit_arg2_type_info;
}

unsigned parse_set_implicit_arg_ctx_depth(unsigned depth) {
    ThreadData* td = thread_data.get();
    unsigned rv = td->implicit_arg_ctx_depth;
    td->implicit_arg_ctx_depth = depth;
    return rv;
}

bool* parse_set_function_reads_implicit_args(bool* reads) {
    ThreadData* td = thread_data.get();
    bool* rv = td->fn_reads_implicit_args;
    td->fn_reads_implicit_args = reads;
    return rv;
}

void parse_note_implicit_arg_use() {
    ThreadData* td = thread_data.get();
    if (!td->implicit_arg_ctx_depth && td->fn_reads_implicit_args) {
        *td->fn_reads_implicit_args = true;
    }
}

void parse_set_try_reexport(bool tr) {
    thread_data.get()->try_reexport = tr;
}

bool parse_get_try_reexport() {
    return thread_data.get()->try_reexport;
}

void thread_set_closure_parse_env(ClosureParseEnvironment* cenv) {
    thread_data.get()->closure_parse_env = cenv;
}

ClosureVarValue* thread_get_runtime_closure_var(const LocalVar* id) {
    return thread_data.get()->closure_rt_env->find(id);
}

ClosureVarValue* thread_try_get_runtime_closure_var(const LocalVar* id) {
    const QoreClosureBase* env = thread_data.get()->closure_rt_env;
    return env ? env->find(id) : nullptr;
}

ClosureVarValue* thread_resolve_runtime_closure_var(const LocalVar* id) {
    if (!id) {
        return nullptr;
    }
    ThreadData* td = thread_data.get();
    const QoreClosureBase* env = td->closure_rt_env;
    if (!env || !td->tlpd) {
        return nullptr;
    }
    ClosureVarValue* frame_cvv = td->tlpd->cvstack.try_find_in_current_frame(id->getName());
    ClosureVarValue* env_cvv = env->find(id);
    if (frame_cvv && env_cvv && frame_cvv != env_cvv) {
        return frame_cvv;
    }
    if (env_cvv) {
        return env_cvv;
    }
    return frame_cvv ? frame_cvv : td->tlpd->cvstack.try_find(id->getName());
}

bool thread_has_runtime_closure_env() {
    return thread_data.get()->closure_rt_env != nullptr;
}

ClosureParseEnvironment* thread_get_closure_parse_env() {
    return thread_data.get()->closure_parse_env;
}

void thread_push_frame_boundary() {
    ThreadData* td = thread_data.get();
    td->tlpd->lvstack.pushFrameBoundary();
    // a frame boundary is pushed on both stacks or on neither: when the closure variable stack cannot allocate its
    // marker, the marker of the local variable stack is popped again (qore#8106)
    try {
        td->tlpd->cvstack.pushFrameBoundary();
    } catch (...) {
        td->tlpd->lvstack.popFrameBoundary();
#ifdef DEBUG
        qore_dbg_note_stack_block_failure(QDSBF_CLOSURE_FRAME_BOUNDARY);
#endif
        throw;
    }
}

void thread_pop_frame_boundary() {
    ThreadData* td = thread_data.get();
    td->tlpd->lvstack.popFrameBoundary();
    td->tlpd->cvstack.popFrameBoundary();
}

void qore_set_local_var_debug_type(QoreHashNode& v, const QoreTypeInfo* typeInfo, ExceptionSink* xsink) {
    if (!QoreTypeInfo::hasType(typeInfo)) {
        return;
    }
    v.setKeyValue("declaredType", new QoreStringNode(QoreTypeInfo::getName(typeInfo)), xsink);
    if (v.getKeyValue("value").isNothing() && !QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_NOTHING)) {
        v.setKeyValue("unassigned", true, xsink);
    }
}

// Native code owns these locals for the duration of its call. Keep only a description of them beside the
// actual frame: an inspection may come from a nested call, including one running in another Program.
namespace {
struct AOTLocalFrame;
constinit thread_local AOTLocalFrame* aot_local_frame = nullptr;
struct AOTLocalFrame {
    const ThreadLocalProgramData* data;
    int depth;
    const QoreAOTContext::NativeBodyLocals& native;
    ThreadLocalVariableData::Position top;
    AOTLocalFrame* outer;

    AOTLocalFrame(const ThreadLocalProgramData* data, const QoreAOTContext::NativeBodyLocals& native)
            : data(data), depth(data->lvstack.getFrameCount()), native(native), top(data->lvstack.position()),
              outer(aot_local_frame) {
        aot_local_frame = this;
    }

    ~AOTLocalFrame() {
        assert(aot_local_frame == this);
        aot_local_frame = outer;
    }

    bool matches(const ThreadLocalProgramData* target, int frame) const {
        return target == data && depth == target->lvstack.getFrameCount() - frame;
    }
};
}

static uint64_t qore_aot_call_private_body(QoreAOTContext* ctx, ExceptionSink* xsink) {
    const auto& native = *ctx->native_body_locals;
    AOTLocalFrame frame(get_thread_local_program_data(), native);
    return native.entry(ctx, xsink);
}

AotFunctionPtr qore_aot_bind_body(AotFunctionPtr fn, QoreAOTContext* ctx) {
    if (ctx && ctx->native_body_locals) {
        ctx->native_body_locals->entry = fn;
        return qore_aot_call_private_body;
    }
    return fn;
}

uint64_t qore_aot_call_body(AotFunctionPtr fn, QoreAOTContext* ctx, ExceptionSink* xsink) {
    if (ctx && ctx->native_body_locals) {
        AOTLocalFrame frame(get_thread_local_program_data(), *ctx->native_body_locals);
        return fn(ctx, xsink);
    }
    return fn(ctx, xsink);
}

QoreHashNode* thread_get_local_vars(int frame, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    bool aot_code;
    ThreadLocalProgramData* tlpd = ProgramThreadCountContextHelper::getContextFrame(frame, xsink, &aot_code);
    if (tlpd) {
        ThreadLocalVariableData::UnavailableLocals omitted;
        size_t examined = 0;
        for (AOTLocalFrame* f = aot_local_frame; f; f = f->outer) {
            if (!(++examined % 100) && qore_check_cancel(xsink, "AOT frame inspection")) {
                return nullptr;
            }
            if (!f->matches(tlpd, frame)) {
                continue;
            }
            // Merge declarations at their original positions. Body locals are pushed in declaration
            // order, whereas get_local_vars() visits the stack from the most recent slot down.
            auto pos = f->top;
            auto next = f->native.omitted.rbegin();
            for (auto it = f->native.declarations.rbegin(); it != f->native.declarations.rend()
                    && next != f->native.omitted.rend(); ++it) {
                if (!(++examined % 100) && qore_check_cancel(xsink, "AOT frame inspection")) {
                    return nullptr;
                }
                const LocalVarValue* slot = pos.peek();
                if (*it == *next) {
                    omitted[slot].push_back(*next);
                    ++next;
                } else if (slot && slot->local_var == *it) {
                    --pos.pos;
                }
            }
        }
        tlpd->lvstack.getLocalVars(**rv, frame, xsink, aot_code, omitted);
        if (*xsink) {
            return nullptr;
        }
        tlpd->cvstack.getLocalVars(**rv, frame, xsink);
        if (*xsink)
            return nullptr;
    } else if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

int64 thread_get_local_var_count(ExceptionSink* xsink) {
    // the stack that thread_instantiate_lvar() pushes local variables on
    ThreadLocalProgramData* tlpd = thread_data.get()->tlpd;
    return tlpd ? static_cast<int64>(tlpd->lvstack.getVarCount()) : 0;
}

// returns 0 = OK, 1 = no such variable or inaccessible frame, -1 exception setting variable
int thread_set_local_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink) {
    bool aot_code;
    ThreadLocalProgramData* tlpd = ProgramThreadCountContextHelper::getContextFrame(frame, xsink, &aot_code);
    // a frame that cannot be accessed because of an exception is not looked up again for a closure-bound variable
    if (!tlpd) {
        return *xsink ? -1 : 1;
    }
    int rc = tlpd->lvstack.setVarValue(frame, name, val, xsink, aot_code);
    if (rc == 1) {
        size_t examined = 0;
        for (AOTLocalFrame* f = aot_local_frame; f; f = f->outer) {
            if (!(++examined % 100) && qore_check_cancel(xsink, "AOT frame inspection")) {
                return -1;
            }
            if (f->matches(tlpd, frame)) {
                for (LocalVar* lv : f->native.omitted) {
                    if (!(++examined % 100) && qore_check_cancel(xsink, "AOT frame inspection")) {
                        return -1;
                    }
                    if (!strcmp(name, lv->getName())) {
                        qore_raise_native_local_set_error(name, xsink);
                        return -1;
                    }
                }
            }
        }
    }
    return rc;
}

// returns 0 = OK, 1 = no such variable or inaccessible frame, -1 exception setting variable
int thread_set_closure_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink) {
    ThreadLocalProgramData* tlpd = ProgramThreadCountContextHelper::getContextFrame(frame, xsink);
    return tlpd ? tlpd->cvstack.setVarValue(frame, name, val, xsink) : (*xsink ? -1 : 1);
}

void parse_push_ns_name(const char* name) {
    ThreadData* td = thread_data.get();
    td->pushNsName(name);
}

std::string parse_pop_ns_name(std::string& path) {
    ThreadData* td = thread_data.get();
    return td->popNsName(path);
}

void parse_push_name(const char* name) {
    ThreadData* td = thread_data.get();
    td->pushName(name);
}

std::string parse_pop_name(std::string& path) {
    ThreadData* td = thread_data.get();
    return td->popName(path);
}

std::string get_ns_path(const char* name) {
    ThreadData* td = thread_data.get();
    return td->getNsPath(name);
}

void set_thread_resource(AbstractThreadResource* atr) {
    ThreadData* td = thread_data.get();
    td->trlist->set(atr);
}

int remove_thread_resource(AbstractThreadResource* atr) {
    ThreadData* td = thread_data.get();
    return td->trlist->remove(atr);
}

bool check_thread_resource(AbstractThreadResource* atr) {
    ThreadData* td = thread_data.get();
    return td->trlist->check(atr);
}

void set_thread_resource(const ResolvedCallReferenceNode* rcr, const QoreValue arg) {
    thread_data.get()->trlist->set(rcr, arg);
}

int remove_thread_resource(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink) {
    return thread_data.get()->trlist->remove(rcr, xsink);
}

void mark_thread_resources() {
    ThreadData* td = thread_data.get();
    ThreadResourceList* trl = new ThreadResourceList(td->trlist);
    td->trlist = trl;
}


// returns 0 if the last mark has been cleared, -1 if there are more marks to check
static int purge_thread_resources_to_mark(ThreadData* td, ExceptionSink* xsink) {
    td->trlist->purge(xsink);

    if (td->trlist->prev) {
        ThreadResourceList* tr = td->trlist;
        td->trlist = tr->prev;
        delete tr;
        return -1;
    }
    return 0;
}

// returns 0 if the last mark has been cleared, -1 if there are more marks to check
int purge_thread_resources_to_mark(ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    return purge_thread_resources_to_mark(td, xsink);
}

void purge_thread_resources(ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    while (purge_thread_resources_to_mark(td, xsink));
}

void purge_pgm_thread_resources(const QoreProgram* pgm, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();

    ThreadResourceList* tr = td->trlist;
    while (tr) {
        tr->purge(pgm, xsink);
        tr = tr->prev;
    }
}

void parse_try_module_inc() {
    ThreadData* td = thread_data.get();
    td->tm.inc();
}

bool parse_try_module_dec(const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    return td->tm.dec(loc);
}

unsigned parse_try_module_get() {
    return thread_data.get()->tm.count;
}

void parse_try_module_set(unsigned c) {
    thread_data.get()->tm.count = c;
}

void parse_cond_push(bool mark) {
    ThreadData* td = thread_data.get();
    if (!td->pcs) {
        td->pcs = new ParseConditionalStack;
    }
    td->pcs->push(mark);
    // a conditional directive before the header of a user module: the modules that the module requests before its
    // header can depend on where it is loaded (qore#6386)
    if (mark) {
        QoreProgram* pgm = getProgram();
        if (pgm) {
            qore_program_private* pp = qore_program_private::get(*pgm);
            if (!pp->module_header_closed) {
                pp->conditional_before_module_header = true;
            }
        }
    }
}

bool parse_cond_else() {
    ThreadData* td = thread_data.get();
    return td->pcs ? td->pcs->checkElse() : false;
}

bool parse_cond_can_else(const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    return td->pcs ? td->pcs->canProcessElse(loc) : false;
}

void parse_cond_mark_else() {
    ThreadData* td = thread_data.get();
    if (td->pcs) {
        td->pcs->markElseSeen();
    }
}

bool parse_cond_has_else() {
    ThreadData* td = thread_data.get();
    return td->pcs ? td->pcs->hasElseSeen() : false;
}

bool parse_cond_pop(const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    if (!td->pcs) {
        parse_error(*loc, "unmatched %%endif");
        return false;
    }
    return td->pcs->pop(loc);
}

bool parse_cond_test(const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    if (!td->pcs) {
        parse_error(*loc, "%%else without %%ifdef");
        return false;
    }
    return td->pcs->test(loc);
}

void push_parse_options(const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    // the context saved when the current file began is the file's
    assert(td->plStack);
    qore_program_private::get(*td->current_pgm)->pushParseOptions(loc, td->plStack->push_frame);
}

// called when a StatementBlock has "on_exit" blocks
void pushBlock(block_list_t::iterator i) {
    ThreadData* td = thread_data.get();
    td->on_block_exit_list.push_back(i);
}

// called when a StatementBlock has "on_exit" blocks
block_list_t::iterator popBlock() {
    ThreadData* td = thread_data.get();
    block_list_t::iterator i = td->on_block_exit_list.back();
    td->on_block_exit_list.pop_back();
    return i;
}

// called by each "on_exit" statement to activate its code for the block exit
void advance_on_block_exit() {
    ThreadData* td = thread_data.get();
    --td->on_block_exit_list.back();
}

// new file name, current parse state
void beginParsing(const char* file, void* ps, const char* src, int offset) {
    ThreadData* td = thread_data.get();
    //printd(5, "beginParsing() td: %p of %p (%s), (stack: %s) src: %s:%d\n", td, file, file ? file : "(null)",
    //  (td->plStack ? td->plStack->file : "n/a"), src ? src : "(null)", offset);

    // store current position
    ProgramParseContext* pl = new ProgramParseContext(td->parse_file, td->parse_source, td->parse_offset,
        td->parseState, td->pcs, td->plStack);
    td->plStack = pl;

    // set new position
    td->parse_file = file;
    td->parse_source = src;
    td->parse_offset = offset;
    td->parseState = ps;
    td->pcs = 0;
}

void* endParsing(bool report_open_blocks) {
    ThreadData* td = thread_data.get();
    //printd(5, "endParsing() td: %p restoreParseOptions pgm: %p parse_file: %p '%s' src: %s:%d\n", td, td->current_pgm, td->parse_loc.getFile(), td->parse_loc.getFile(), td->parse_loc.getSource() ? td->parse_loc.getSource() : "(null)", td->parse_loc.offset);
    // the options of a file with %push-parse-options end with it; the restrictions that it locked are kept once the
    // parse state has been restored below
    assert(td->plStack);
    qore_program_private* pp = qore_program_private::get(*td->current_pgm);
    bool pushed = pp->endPushedFile(td->plStack->push_frame);

    void* rv = td->parseState;

    // ensure there are no conditional blocks left open at EOF
    td->endFileParsing(report_open_blocks);

    assert(td->plStack);
    assert(!td->pcs);

    ProgramParseContext* pl = td->plStack->next;
    //printd(5, "endParsing() td: %p ending parsing of '%s', returning %p, setting file: %p '%s'\n", td, td->parse_file, rv, td->plStack->file, td->plStack->file);

    td->parse_file       = td->plStack->file;
    td->parse_source     = td->plStack->source;
    td->parse_offset     = td->plStack->offset;
    td->parseState       = td->plStack->parseState;
    td->pcs              = td->plStack->pcs;
    delete td->plStack;
    td->plStack = pl;

    if (pushed) {
        // if this fails, the parse state is consistent, and qore_program_private::ParseOverlayScope tries again
        pp->keepLockedRestrictions();
    }

    return rv;
}

bool parse_has_parent_buffer() {
    // endParsing() returns this saved buffer: the including file's, or none for the main file
    return (bool)thread_data.get()->parseState;
}

// thread-local functions
bool is_valid_qore_thread() {
   return (bool)thread_data.get();
}

bool rc_set_current_from_thread(RuntimeConfig& rc) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // as getProgram(), get_thread_local_program_data(), runtime_get_object_and_class(), get_runtime_stack_location()
    // and getReturnTypeInfo() return them
    rc.setProgram(td->current_pgm);
    rc.setThreadLocalProgramData(td->tlpd);
    rc.setObject(td->current_obj);
    rc.setClass(td->current_class);
    rc.setStackLocation(td->current_stack_location.load(std::memory_order_relaxed));
    rc.setReturnTypeInfo(td->returnTypeInfo);
    return true;
}

int q_gettid() noexcept {
    // when destroying objects in the static namespace, this function is called after thread data is destroyed
    // to grab locks; therefore in such cases we return TID 0
    ThreadData* td = thread_data.get();
    return td ? td->tid : 0;
}

VLock* getVLock() {
   ThreadData* td = thread_data.get();
   return &td->vlock;
}

Context* get_context_stack() {
   return (thread_data.get())->context_stack;
}

void update_context_stack(Context* cstack) {
    ThreadData* td = thread_data.get();
    td->context_stack = cstack;
}

// only called from the current thread, no locking needed
const QoreStackLocation* get_runtime_stack_location() {
    return thread_data.get()->current_stack_location.load(std::memory_order_relaxed);
}

// An override only narrows the options of the code running under it: it adds the restricting options of its value
// that the mask covers, and removes the explicitly-allowed options that the mask covers and its value lacks.  It never
// lifts a restriction of the code itself, so code of another Program that runs while it is active (a callback, a
// closure, Program::run()) keeps its own restrictions, and a module keeps those it inherited
//! the options that an override replaces, by QoreRuntimePoState::override_replace
alignas(16) static const QoreParseOptions qore_override_replace_options[2] = {
    QoreParseOptions(), QoreParseOptions(QORE_MODULE_OWN_ACCESS_OPTIONS),
};

static inline QoreParseOptions apply_runtime_po_override(ThreadData* td, const QoreParseOptions& po) {
    if (!td->runtime_po_state.override_mask) {
        return po;
    }
    const QoreParseOptions& mask = td->runtime_po_state.override_mask;
    const QoreParseOptions& value = td->runtime_po_state.override_value;
    QoreParseOptions positive_mask = mask & QoreParseOptions::POSITIVE_OPTIONS;
    QoreParseOptions restricting_mask = mask & ~QoreParseOptions::POSITIVE_OPTIONS;
    QoreParseOptions rv = (po | (value & restricting_mask)) & ~(positive_mask & ~value);
    // these options are those of the override only, so a restriction of the code that made the call does not stay
    // the flag selects all or none of the options from a table: the per-statement path of the AST interpreter inlines
    // this function, whose operations on the options are vectorized as for options stored in the state
    const QoreParseOptions& replace_opts = qore_override_replace_options[td->runtime_po_state.override_replace];
    const QoreParseOptions replace = replace_opts & mask;
    return (rv & ~replace) | (value & replace);
}

// Whether a thread that pops a call stack location can leave all the ordering to the walker's heavy barrier
/* Popping a location is a Dekker handshake with a thread walking the stack (see publish_popped_stack_location()):
   each side stores its own variable and then loads the other's, and a full memory barrier has to separate the store
   from the load on BOTH sides.  Pops happen twice on every function and method call; walks happen when something
   asks for every thread's call stack, which is rare.  So when the operating system can do it, the walker issues a
   barrier on behalf of every thread of the process (membarrier(MEMBARRIER_CMD_PRIVATE_EXPEDITED) on Linux), and a
   pop only has to keep the compiler from reordering its store and its load: on x86-64 that makes it two plain
   moves, with no locked instruction.  Where that is not available, a pop uses sequentially consistent operations.

   Set once in init_qore_threads(), before any other thread exists, and never changed: a pop that relied on the
   walker's barrier while a walk went without one would be unsafe.
*/
bool stack_walk_heavy_barrier = false;

// Chooses how pops are ordered against walks of the call stack; called once, before any other thread exists
static void init_stack_walk_barrier() {
#ifdef QORE_HAVE_MEMBARRIER
    long cmds = syscall(__NR_membarrier, MEMBARRIER_CMD_QUERY, 0, 0);
    if (cmds > 0 && (cmds & MEMBARRIER_CMD_PRIVATE_EXPEDITED)
        && !syscall(__NR_membarrier, MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED, 0, 0)) {
        stack_walk_heavy_barrier = true;
    }
#endif
}

// Issues a full memory barrier on every running thread of the process; only called if stack_walk_heavy_barrier
static void stack_walk_barrier() {
#ifdef QORE_HAVE_MEMBARRIER
    assert(stack_walk_heavy_barrier);
    // the process registered for the command in init_stack_walk_barrier(), and the kernel does not fail it for a
    // registered process; an interrupted call is retried
    long rc;
    do {
        rc = syscall(__NR_membarrier, MEMBARRIER_CMD_PRIVATE_EXPEDITED, 0, 0);
    } while (rc && errno == EINTR);
    if (rc) {
        // the threads that rely on this barrier have only a compiler barrier of their own, and cannot switch to a
        // full fence now: continuing could free memory that they still read (qore#7459)
        fprintf(stderr, "qore: membarrier(MEMBARRIER_CMD_PRIVATE_EXPEDITED) failed: %s; aborting\n",
            strerror(errno));
        abort();
    }
#else
    assert(false);
#endif
}

void qore_process_heavy_barrier() {
    stack_walk_barrier();
}

//! What published a location on a thread's call stack, as reported by dbg_read_stacks_at_frame()
enum class StackPushKind : uint8_t {
    //! an ordinary call or a JIT/IR frame
    Ordinary,
    //! a native (JIT or AOT) call that publishes its frame without a runtime helper (push_native_call_stack_location())
    Native,
    //! a location of an external module (QoreExternalRuntimeStackLocationHelper), which can be published before it
    //! is fully constructed (see design/call-stack-publication.md), so its virtual methods must not be called then
    External,
};

#ifdef DEBUG
namespace {
//! The state of dbg_read_stacks_at_frame()
/** A reader arms it with a set of call names, and the first other thread that then publishes a location with one of
    those names parks right after publishing it, until the reader has read every thread's call stack.  A walk of the
    stack of a thread that keeps calling observes the state after that thread's next pop (see
    QoreThreadList::walkCallStack()), so this is how a test observes a short leaf frame for certain.
*/
class DbgStackParkState {
public:
    std::mutex m;
    std::condition_variable cond;
    //! the call names that park a thread, and the call names of the caller frame required (empty: any caller)
    std::vector<std::string> names;
    std::vector<std::string> callers;
    //! the thread that reads the stacks, which never parks
    const ThreadData* reader = nullptr;
    //! incremented each time a reader arms the hook
    uint64_t generation = 0;
    //! the generation whose parked thread has been released
    uint64_t released_generation = 0;
    //! set while a thread is parked
    bool parked = false;
    int parked_tid = 0;
    StackPushKind parked_kind = StackPushKind::Ordinary;

    //! returns true if the location matches; called with the lock held
    bool matches(const QoreStackLocation* stack_loc) const {
        if (std::find(names.begin(), names.end(), stack_loc->getCallName()) == names.end()) {
            return false;
        }
        if (callers.empty()) {
            return true;
        }
        const QoreStackLocation* caller = stack_loc->getNext();
        return caller && std::find(callers.begin(), callers.end(), caller->getCallName()) != callers.end();
    }
};
}

static DbgStackParkState dbg_stack_park;
//! Set while dbg_read_stacks_at_frame() waits for a thread to park; checked on every push in DEBUG builds only
static std::atomic<bool> dbg_stack_park_armed{false};

//! Parks this thread if it has just published a location that dbg_read_stacks_at_frame() waits for
/** Called from the push paths of native code, which must not throw: a failure of the standard library's locking
    (which raises only for invalid use) leaves the thread unparked, and the reader times out.
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void dbg_stack_location_published(ThreadData* td,
        const QoreStackLocation* stack_loc, StackPushKind kind) noexcept {
    try {
        std::unique_lock<std::mutex> lock(dbg_stack_park.m);
        if (!dbg_stack_park_armed.load(std::memory_order_relaxed) || td == dbg_stack_park.reader
                || !dbg_stack_park.matches(stack_loc)) {
            return;
        }
        dbg_stack_park_armed.store(false, std::memory_order_relaxed);
        dbg_stack_park.parked = true;
        dbg_stack_park.parked_tid = td->tid;
        dbg_stack_park.parked_kind = kind;
        uint64_t generation = dbg_stack_park.generation;
        dbg_stack_park.cond.notify_all();
        // the location stays published while this thread waits, holding no lock that a reader of the call stacks
        // needs
        dbg_stack_park.cond.wait(lock, [generation] () {
            return dbg_stack_park.released_generation >= generation;
        });
    } catch (const std::exception&) {
        assert(false);
    }
}
#endif

// Publishes a location pushed on this thread's call stack
/* A push needs no handshake with a thread walking this stack: the new location is linked to the current one before
   it is published, with release ordering, so a walk either starts below it or sees it fully linked.  A location a walk
   can reach is only ever freed by a pop, and publish_popped_stack_location() makes a pop wait for the walk.  In a
   DEBUG build, a location that dbg_read_stacks_at_frame() waits for parks the thread right after it is published.
*/
template <StackPushKind Kind = StackPushKind::Ordinary>
static const QoreStackLocation* publish_pushed_stack_location(ThreadData* td, QoreStackLocation* stack_loc) {
    const QoreStackLocation* rv = td->current_stack_location.load(std::memory_order_relaxed);
    stack_loc->setNext(rv);
    td->current_stack_location.store(stack_loc, std::memory_order_release);
#ifdef DEBUG
    if constexpr (Kind != StackPushKind::External) {
        if (dbg_stack_park_armed.load(std::memory_order_relaxed)) [[unlikely]] {
            dbg_stack_location_published(td, stack_loc, Kind);
        }
    }
#endif
    return rv;
}

#ifdef DEBUG
//! Adds the strings of a list to a vector; returns -1 with an exception raised if an element is not a string
static int dbg_stack_park_names(const QoreListNode* list, const char* param, std::vector<std::string>& names,
        ExceptionSink* xsink) {
    names.clear();
    if (!list) {
        return 0;
    }
    ConstListIterator i(list);
    while (i.next()) {
        QoreValue v = i.getValue();
        if (v.getType() != NT_STRING) {
            xsink->raiseException("DBG-STACK-PARK-ERROR", "element %zu of the %s list is type '%s'; expecting "
                "'string'", i.index(), param, v.getFullTypeName());
            return -1;
        }
        QoreStringDataHelper str(v);
        names.emplace_back(str.c_str(), str.size());
    }
    return 0;
}

QoreHashNode* qore_dbg_read_stacks_at_frame(const QoreListNode* names, const QoreListNode* callers,
        int64 timeout_ms, ExceptionSink* xsink) {
    std::vector<std::string> name_vec;
    std::vector<std::string> caller_vec;
    if (dbg_stack_park_names(names, "names", name_vec, xsink)
            || dbg_stack_park_names(callers, "callers", caller_vec, xsink)) {
        return nullptr;
    }
    if (name_vec.empty()) {
        xsink->raiseException("DBG-STACK-PARK-ERROR", "no call names given");
        return nullptr;
    }
    int tid;
    StackPushKind kind;
    try {
        std::unique_lock<std::mutex> lock(dbg_stack_park.m);
        if (dbg_stack_park_armed.load(std::memory_order_relaxed) || dbg_stack_park.parked) {
            xsink->raiseException("DBG-STACK-PARK-ERROR", "another thread is already reading stacks in "
                "dbg_read_stacks_at_frame()");
            return nullptr;
        }
        dbg_stack_park.names.swap(name_vec);
        dbg_stack_park.callers.swap(caller_vec);
        dbg_stack_park.reader = thread_data.get();
        ++dbg_stack_park.generation;
        dbg_stack_park_armed.store(true, std::memory_order_relaxed);
        // at most a day, so that the deadline cannot overflow
        int64 wait_ms = timeout_ms > 0 ? (timeout_ms < 86400000 ? timeout_ms : 86400000) : 0;
        if (!dbg_stack_park.cond.wait_for(lock, std::chrono::milliseconds(wait_ms),
                [] () { return dbg_stack_park.parked; })) {
            // no thread can park any more: a thread checks the flag with the lock held
            dbg_stack_park_armed.store(false, std::memory_order_relaxed);
            dbg_stack_park.reader = nullptr;
            xsink->raiseException("DBG-STACK-PARK-TIMEOUT", "no other thread published a call stack location "
                "with a requested name within %lld ms", (long long)timeout_ms);
            return nullptr;
        }
        tid = dbg_stack_park.parked_tid;
        kind = dbg_stack_park.parked_kind;
    } catch (const std::exception& e) {
        xsink->raiseException("DBG-STACK-PARK-ERROR", "cannot wait for a thread to park: %s", e.what());
        return nullptr;
    }

    // releases the parked thread on every path out of this function
    class ParkReleaseHelper {
    public:
        ~ParkReleaseHelper() {
            try {
                std::lock_guard<std::mutex> lock(dbg_stack_park.m);
                dbg_stack_park.released_generation = dbg_stack_park.generation;
                dbg_stack_park.parked = false;
                dbg_stack_park.reader = nullptr;
                dbg_stack_park.cond.notify_all();
            } catch (const std::exception&) {
                // the lock is never in invalid use here
                assert(false);
            }
        }
    } release_helper;

    // read while the thread is parked with the location published
    ReferenceHolder<QoreHashNode> stacks(getAllCallStacks(), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("tid", tid, xsink);
    rv->setKeyValue("kind", new QoreStringNode(kind == StackPushKind::Native ? "native" : "ordinary"), xsink);
    rv->setKeyValue("stacks", stacks.release(), xsink);
    return *xsink ? nullptr : rv.release();
}
#endif

// Publishes a location restored on this thread's call stack, and waits for any walk that may still read the one
// replaced
/* The location being replaced is about to be destroyed with the frame that pushed it, and another thread may be
   walking this stack in getAllCallStacks().  This is a Dekker handshake with QoreThreadList::walkCallStack(): this
   thread stores the new location and then loads stack_walked, and a walker stores stack_walked and then loads the
   location, with a full barrier between the store and the load on both sides (see stack_walk_heavy_barrier).  So
   either this thread sees the walker's flag and waits for the walk to end by taking stack_walk_lck, which the walker
   holds throughout, or the walker's load comes after this store and it starts from the restored location, never
   reaching the one replaced.

   A walk is rare and a pop happens on every call, so the pop is the side kept cheap: with the walker's heavy
   barrier it is a plain store and a plain load, on memory no other thread writes.  The process-wide read lock this
   replaced was two contended lock operations, on one mutex shared by every thread, on every call.
*/
static void publish_popped_stack_location(ThreadData* td, const QoreStackLocation* stack_loc) {
#ifdef DEBUG
    {
        // The handshake below only protects the locations a walker can reach if the stack changes strictly
        // last-in, first-out: this must restore the current location's successor, or push a location already linked
        // to it (RuntimeConfigStackHelper), or leave it as it is.  A location destroyed while another one still
        // links to it would be reachable by a walk without any pop having waited for that walk.
        const QoreStackLocation* cur = td->current_stack_location.load(std::memory_order_relaxed);
        assert(!cur || stack_loc == cur || stack_loc == cur->getNext() || (stack_loc && stack_loc->getNext() == cur));
    }
#endif
    if (stack_walk_heavy_barrier) {
        td->current_stack_location.store(stack_loc, std::memory_order_release);
        // the walker's heavy barrier orders the store and the load in hardware; this keeps the compiler from
        // reordering them
        std::atomic_signal_fence(std::memory_order_seq_cst);
        // Acquire, not relaxed: reading the flag that a finished walk cleared must order this thread's reuse of
        // the popped location's memory after that walk's reads of it.  With a relaxed load, the stores that follow
        // could be performed before the load on a weakly ordered processor, while the walk is still reading.
        if (!td->stack_walked.load(std::memory_order_acquire)) {
            return;
        }
    } else {
        td->current_stack_location.store(stack_loc, std::memory_order_seq_cst);
        if (!td->stack_walked.load(std::memory_order_seq_cst)) {
            return;
        }
    }
    // the walker holds this lock until it has finished reading the stack
    AutoLocker al(td->stack_walk_lck);
}

//! Sets the Program of the code that makes a call whose frame is pushed in the initialization of a module's Program
//! (qore#7289; see QoreModuleInitFrames)
/** A call made while the call context is the one that the code loading the module set is made by the code that ran
    before the call: the Program that the call's Program context helper replaced if the call switched the thread to
    another Program, otherwise the current one.  Out of line and cold, so that the frame push, which is inlined in the
    call path, only tests whether a module's initialization runs.
*/
static QORE_INTERN_NOINLINE __attribute__((cold)) void qore_module_init_frame_caller(ThreadData* td,
        const QoreStackLocation* stack_loc, QoreProgram* frame_pgm, QoreProgram*& current_pgm) {
    if (!frame_pgm || frame_pgm != td->module_init_frames.call_ctx) {
        return;
    }
    // only the frame of a call's Program context helper (CodeEvaluationHelper) takes the call context as its Program;
    // any other location that passes a Program, such as the frame of a call that the IR interpreter runs inline, passes
    // the Program of the code that makes the call, which it keeps, even when it is the call context
    const ProgramThreadCountContextHelper* ch = dynamic_cast<const ProgramThreadCountContextHelper*>(stack_loc);
    if (!ch) {
        return;
    }
    if (ch == td->current_pgm_ctx && ch->getOldProgram()) {
        current_pgm = ch->getOldProgram();
    } else {
        current_pgm = td->current_pgm;
    }
}

// The frame push is inlined in the call path (CodeEvaluationHelper) where the caller is in the same compilation unit:
// the module initialization check (qore#7289) put it over the compiler's inlining limit, which made every call pay for
// an out-of-line call.  The check itself costs about 4 instructions per frame push; it is made here, at the one point
// where every frame gets its Program, rather than by each code that reads the Program of a frame.  The attribute is on the definitions only, without "inline", so that callers in other
// compilation units (a build without a single compilation unit, or its chunks) call the external definition; GCC warns
// that such a function "might not be inlinable", which is expected here.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#define QORE_FRAME_PUSH_INLINE __attribute__((always_inline))
#else
#define QORE_FRAME_PUSH_INLINE
#endif

// pushes a new location on the stack (update_get_runtime_stack_location() and
// update_get_runtime_external_stack_location())
template <StackPushKind Kind>
static QORE_INTERN_ALWAYS_INLINE const QoreStackLocation* update_get_runtime_stack_location_impl(
        QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        QoreProgram* frame_pgm) {
    ThreadData* td = thread_data.get();

    // only the frame that AOT code pushes for a native cross-module call takes the caller's Program that the call
    // set; no other frame can be pushed while it is set (qore#7101)
    assert(!td->call_site_pgm);
    // written before the location is pushed: other threads can read it from then on
    current_pgm = frame_pgm ? frame_pgm : td->current_pgm;
    // in the initialization of a module's Program, a call made while the call context is the one that the code
    // loading the module set is made by the code that ran before the call (qore#7289); the location of an external
    // module has no Program of its own, so no virtual method of it is called here
    if (__builtin_expect(td->module_init_frames.pgm != nullptr, 0)) {
        qore_module_init_frame_caller(td, stack_loc, frame_pgm, current_pgm);
    }
    current_stmt = td->runtime_statement;
    // a call site is the location of the frame that took it, if any, never of a frame that the callee pushes
    td->call_site_loc = nullptr;

    return publish_pushed_stack_location<Kind>(td, stack_loc);
}

// called when pushing a new location on the stack
QORE_FRAME_PUSH_INLINE const QoreStackLocation* update_get_runtime_stack_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm, QoreProgram* frame_pgm) {
    return update_get_runtime_stack_location_impl<StackPushKind::Ordinary>(stack_loc, current_stmt, current_pgm,
        frame_pgm);
}

const QoreStackLocation* update_get_runtime_external_stack_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm) {
    return update_get_runtime_stack_location_impl<StackPushKind::External>(stack_loc, current_stmt, current_pgm,
        nullptr);
}

QORE_FRAME_PUSH_INLINE const QoreStackLocation* update_get_runtime_stack_builtin_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& old_runtime_loc, QoreProgram* frame_pgm) {
    return update_get_runtime_stack_builtin_location(thread_data.get(), stack_loc, current_stmt, current_pgm,
        old_runtime_loc, frame_pgm);
}

QORE_FRAME_PUSH_INLINE const QoreStackLocation* update_get_runtime_stack_builtin_location(void* thread_data_ptr,
        QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& old_runtime_loc, QoreProgram* frame_pgm) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());

    // only the frame that AOT code pushes for a native cross-module call takes the caller's Program that the call
    // set; no other frame can be pushed while it is set (qore#7101)
    assert(!td->call_site_pgm);
    // written before the location is pushed: other threads can read it from then on
    current_pgm = frame_pgm ? frame_pgm : td->current_pgm;
    // in the initialization of a module's Program, a call made while the call context is the one that the code
    // loading the module set is made by the code that ran before the call (qore#7289)
    if (__builtin_expect(td->module_init_frames.pgm != nullptr, 0)) {
        qore_module_init_frame_caller(td, stack_loc, frame_pgm, current_pgm);
    }
    current_stmt = td->runtime_statement;
    // a call site is the location of the frame that took it, if any, never of a frame that the callee pushes
    td->call_site_loc = nullptr;

    old_runtime_loc = td->runtime_loc;
    td->runtime_loc = &loc_builtin;
    return publish_pushed_stack_location(td, stack_loc);
}

#undef QORE_FRAME_PUSH_INLINE
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

void* get_thread_data_for_native_calls() {
    return thread_data.get();
}

void* runtime_thread_data_if_not_in_context(QoreObject* obj, const qore_class_private* cls) {
    ThreadData* td = thread_data.get();
    // the data of the thread's RuntimeConfig is looked up by the CalleeContextHelper if not yet known
    const RuntimeConfig::Impl* rc = td->rc;
    if (rc && td->current_obj == obj && td->current_class == cls && rc->obj == obj && rc->cls == cls) {
        return nullptr;
    }
    return td;
}

template <bool AOT>
static QORE_INTERN_ALWAYS_INLINE const QoreStackLocation* push_native_call_stack_location_impl(
        void* thread_data_ptr, QoreStackLocation* stack_loc,
        const QoreProgramLocation* call_loc, const QoreProgramLocation*& frame_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& runtime_loc, const QoreProgramLocation* callee_loc) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());

    // written before the location is pushed: other threads can read it from then on; the frame of a call that AOT
    // code makes records the Program of the caller of a native cross-module call, which entered the callee's Program
    // before the frame is pushed (qore#7101)
    if (AOT && td->call_site_pgm) {
        current_pgm = td->call_site_pgm;
        td->call_site_pgm = nullptr;
    } else {
        // only the frame that AOT code pushes for a native cross-module call takes the caller's Program that the call
        // set; no other frame can be pushed while it is set (qore#7101)
        assert(!td->call_site_pgm);
        current_pgm = td->current_pgm;
    }
    current_stmt = td->runtime_statement;
    runtime_loc = td->runtime_loc;
    if (call_loc) {
        frame_loc = call_loc;
    } else if (td->call_site_loc) {
        frame_loc = td->call_site_loc;
    } else {
        frame_loc = runtime_loc;
    }
    // the location of the call is the location of this frame, not of the frames of calls that the callee makes
    td->call_site_loc = nullptr;

    const QoreStackLocation* prev = publish_pushed_stack_location<StackPushKind::Native>(td, stack_loc);
    if (callee_loc) {
        td->runtime_statement = nullptr;
        td->runtime_loc = callee_loc;
    }
    return prev;
}

const QoreStackLocation* push_native_call_stack_location(void* thread_data_ptr, QoreStackLocation* stack_loc,
        const QoreProgramLocation* call_loc, const QoreProgramLocation*& frame_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& runtime_loc, const QoreProgramLocation* callee_loc) {
    return push_native_call_stack_location_impl<false>(thread_data_ptr, stack_loc, call_loc, frame_loc, current_stmt,
        current_pgm, runtime_loc, callee_loc);
}

const QoreStackLocation* push_aot_native_call_stack_location(void* thread_data_ptr, QoreStackLocation* stack_loc,
        const QoreProgramLocation* call_loc, const QoreProgramLocation*& frame_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& runtime_loc, const QoreProgramLocation* callee_loc) {
    return push_native_call_stack_location_impl<true>(thread_data_ptr, stack_loc, call_loc, frame_loc, current_stmt,
        current_pgm, runtime_loc, callee_loc);
}

void pop_native_call_stack_location(void* thread_data_ptr, const QoreStackLocation* stack_loc,
        const AbstractStatement* runtime_stmt, const QoreProgramLocation* runtime_loc) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    td->runtime_statement = runtime_stmt;
    td->runtime_loc = runtime_loc;
    publish_popped_stack_location(td, stack_loc);
}

// called when restoring the previous location, and by RuntimeConfigStackHelper to push one it has already linked
void update_runtime_stack_location(const QoreStackLocation* stack_loc) {
    publish_popped_stack_location(thread_data.get(), stack_loc);
}

void update_runtime_stack_location(const QoreStackLocation* stack_loc, const QoreProgramLocation* runtime_loc) {
    update_runtime_stack_location(thread_data.get(), stack_loc, runtime_loc);
}

void update_runtime_stack_location(void* thread_data_ptr, const QoreStackLocation* stack_loc,
        const QoreProgramLocation* runtime_loc) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    td->runtime_loc = runtime_loc;
    publish_popped_stack_location(td, stack_loc);
}

const AbstractStatement* get_runtime_statement() {
    return thread_data.get()->runtime_statement;
}

const QoreProgramLocation* get_runtime_location() {
    return thread_data.get()->runtime_loc;
}

const QoreProgramLocation* take_runtime_call_location() {
    return take_runtime_call_location(thread_data.get());
}

const QoreProgramLocation* take_runtime_call_location(void* thread_data_ptr) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    const QoreProgramLocation* loc = td->call_site_loc;
    if (loc) {
        td->call_site_loc = nullptr;
        return loc;
    }
    return td->runtime_loc;
}

const QoreProgramLocation* hide_runtime_call_site(const QoreProgramLocation**& slot,
        const QoreProgramLocation*& prev) {
    return hide_runtime_call_site(thread_data.get(), slot, prev);
}

const QoreProgramLocation* hide_runtime_call_site(void* thread_data_ptr, const QoreProgramLocation**& slot,
        const QoreProgramLocation*& prev) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    slot = &td->call_site_loc;
    prev = td->call_site_loc;
    td->call_site_loc = nullptr;
    return td->runtime_loc;
}

void* set_runtime_call_site(const QoreProgramLocation* loc, const QoreProgramLocation*& prev) {
    ThreadData* td = thread_data.get();
    prev = td->call_site_loc;
    td->call_site_loc = loc;
    return td;
}

QoreProgram* set_runtime_call_site_program(QoreProgram* pgm) {
    ThreadData* td = thread_data.get();
    // the frame of the previous call took the Program that its call set before this call can set one (qore#7101)
    assert(!td->call_site_pgm);
    QoreProgram* prev = td->call_site_pgm;
    td->call_site_pgm = pgm;
    return prev;
}

void restore_runtime_call_site_program(QoreProgram* prev) {
    thread_data.get()->call_site_pgm = prev;
}

void clear_runtime_call_site() {
    ThreadData* td = thread_data.get();
    // also called on threads being set up or torn down, such as in an exception thrown during initialization
    if (td) {
        td->call_site_loc = nullptr;
    }
}

void restore_runtime_call_site(void* thread_data_ptr, const QoreProgramLocation* prev) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    td->call_site_loc = prev;
}

int swap_runtime_statement_location(ExceptionSink* xsink, const AbstractStatement* stmt, const QoreProgramLocation* loc,
        QoreParseOptions po, const AbstractStatement*& old_stmt, const QoreProgramLocation*& old_loc, QoreParseOptions& old_po) {
    ThreadData* td = thread_data.get();
    old_stmt = td->runtime_statement;
    old_loc = td->runtime_loc;
    old_po = td->runtime_po_state.po;
    td->runtime_statement = stmt;
    td->runtime_loc = loc;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);

#ifdef QORE_MANAGE_STACK
    // a caller that gives no exception sink, such as one that restores a location, cannot receive the exception
    return xsink ? check_stack_intern(xsink, td) : 0;
#else
    return 0;
#endif
}

void restore_compiled_body_options(ExceptionSink* xsink, const AbstractStatement* stmt, const QoreProgramLocation* loc,
        QoreParseOptions po) {
    ThreadData* td = thread_data.get();
    td->runtime_statement = stmt;
    td->runtime_loc = loc;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
#ifdef QORE_MANAGE_STACK
    if (xsink) {
        check_stack_intern(xsink, td);
    }
#endif
}

void enter_compiled_body_options(ExceptionSink* xsink, QoreParseOptions po, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc, QoreParseOptions& old_po) {
    ThreadData* td = thread_data.get();
    old_stmt = td->runtime_statement;
    old_loc = td->runtime_loc;
    old_po = td->runtime_po_state.po;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
#ifdef QORE_MANAGE_STACK
    if (xsink) {
        check_stack_intern(xsink, td);
    }
#endif
}

void swap_runtime_location(const QoreProgramLocation* loc, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc) {
    ThreadData* td = thread_data.get();
    old_stmt = td->runtime_statement;
    old_loc = td->runtime_loc;
    td->runtime_statement = nullptr;
    td->runtime_loc = loc;
}

void swap_runtime_parse_options(const QoreParseOptions& po, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc, QoreParseOptions& old_po) {
    ThreadData* td = thread_data.get();
    old_stmt = td->runtime_statement;
    old_loc = td->runtime_loc;
    old_po = td->runtime_po_state.po;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
}

// the per-statement path of the AST interpreter (AbstractStatement::exec()) inlines update_runtime_statement_location():
// lowered top-level code switches the options with functions of its own, so that it adds no caller to the functions
// of that path, which changed the compiler's inlining decisions for it (an extra call per AST statement)
__attribute__((noinline, cold)) void swap_toplevel_code_parse_options(const QoreParseOptions& po,
        const AbstractStatement*& old_stmt, const QoreProgramLocation*& old_loc, QoreParseOptions& old_po) {
    ThreadData* td = thread_data.get();
    old_stmt = td->runtime_statement;
    old_loc = td->runtime_loc;
    old_po = td->runtime_po_state.po;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
}

__attribute__((noinline, cold)) void set_toplevel_code_parse_options(const QoreParseOptions& po) {
    ThreadData* td = thread_data.get();
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
    rc_get_tls_ref().setParseOptions(po);
}

__attribute__((noinline, cold)) void restore_toplevel_code_parse_options(const AbstractStatement* stmt,
        const QoreProgramLocation* loc, const QoreParseOptions& po) {
    ThreadData* td = thread_data.get();
    td->runtime_statement = stmt;
    td->runtime_loc = loc;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
}

void update_runtime_statement_location(const AbstractStatement* stmt, const QoreProgramLocation* loc,
        const QoreParseOptions& po) {
    ThreadData* td = thread_data.get();
    td->runtime_statement = stmt;
    td->runtime_loc = loc;
    td->runtime_po_state.po = apply_runtime_po_override(td, po);
}

void update_runtime_statement_location(const AbstractStatement* stmt, const QoreProgramLocation* loc) {
    ThreadData* td = thread_data.get();
    td->runtime_statement = stmt;
    td->runtime_loc = loc;
}

// IR and native code address the call site as the slot after the runtime location (qore_call_site_slot());
// ThreadData has no virtual bases, so offsetof() is exact although the class is not standard-layout
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(ThreadData, call_site_loc) == offsetof(ThreadData, runtime_loc)
    + sizeof(const QoreProgramLocation*), "the call site must follow the runtime location in ThreadData");
#pragma GCC diagnostic pop

RuntimeLocationCache get_runtime_location_cache() {
    ThreadData* td = thread_data.get();
    return RuntimeLocationCache{
        &td->runtime_loc,
        &td->runtime_statement,
        td
    };
}

extern "C" DLLEXPORT int qore_rt_enter_aot_fast_function(ExceptionSink* xsink, QoreNativeEntrySlots* slots) {
    ThreadData* td = thread_data.get();
#ifdef QORE_MANAGE_STACK
    if (check_stack_intern(xsink, td)) {
        return -1;
    }
#endif
    if (td->current_pgm && qore_program_private::get(*td->current_pgm)->hasDebuggerAttached()) {
        return 1;
    }
    slots->thread_data = td;
    slots->loc_ptr = &td->runtime_loc;
    slots->stmt_ptr = &td->runtime_statement;
    return 0;
}

void set_parse_file_info(QoreProgramLocation& loc) {
    ThreadData* td = thread_data.get();
    loc.setFile(td->parse_file);
    loc.setSource(td->parse_source);
    loc.offset = td->parse_offset;
    //printd(5, "set_parse_file_info() setting %s src: %s:%d\n", loc.getFile(), loc.getSource() ? loc.getSource() : "(null)", loc.offset);
}

const char* get_parse_code() {
    return (thread_data.get())->parse_code;
}

void parseSetCodeInfo(const char* parse_code, const QoreTypeInfo* returnTypeInfo,
        const AbstractQoreFunctionVariant* variant, const char*& old_code, const QoreTypeInfo*& old_returnTypeInfo,
        const AbstractQoreFunctionVariant*& old_variant) {
    ThreadData* td = thread_data.get();
    old_code = td->parse_code;
    old_returnTypeInfo = td->parse_return_type_info;
    old_variant = td->parse_code_variant;
    td->parse_code = parse_code;
    td->parse_return_type_info = returnTypeInfo;
    td->parse_code_variant = variant;
}

const AbstractQoreFunctionVariant* get_parse_code_variant() {
    return (thread_data.get())->parse_code_variant;
}

void parseRestoreCodeInfo(const char* parse_code, const QoreTypeInfo* returnTypeInfo,
        const AbstractQoreFunctionVariant* variant) {
    ThreadData* td = thread_data.get();
    td->parse_code = parse_code;
    td->parse_return_type_info = returnTypeInfo;
    td->parse_code_variant = variant;
}

const QoreTypeInfo* parse_get_return_type_info() {
    return (thread_data.get())->parse_return_type_info;
}

const QoreTypeInfo* getReturnTypeInfo() {
    return (thread_data.get())->returnTypeInfo;
}

const QoreTypeInfo* saveReturnTypeInfo(const QoreTypeInfo* returnTypeInfo) {
    return saveReturnTypeInfo(thread_data.get(), returnTypeInfo);
}

const QoreTypeInfo* saveReturnTypeInfo(void* thread_data_ptr, const QoreTypeInfo* returnTypeInfo) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    const QoreTypeInfo* rv = td->returnTypeInfo;
    td->returnTypeInfo = returnTypeInfo;
    return rv;
}

const AbstractQoreZoneInfo* currentTZ() {
    ThreadData* td = thread_data.get();
    if (td->tpd) {
        if (td->tlpd && td->tlpd->tz_set)
            return td->tlpd->tz;
        if (td->current_pgm)
            return qore_program_private::currentTZIntern(*(td->current_pgm));
    }
    return QTZM.getLocalZoneInfo();
}

void set_thread_tz(const AbstractQoreZoneInfo* tz) {
    ThreadData* td = thread_data.get();
    if (!td->tlpd) {
        printd(0, "set_thread_tz(%p '%s') ignored - no current thread-local program data\n", tz,
            tz ? tz->getRegionName() : "(null)");
        return;
    }
    td->tlpd->setTZ(tz);
}

const AbstractQoreZoneInfo* get_thread_tz(bool& set) {
    ThreadData* td = thread_data.get();
    if (!td->tlpd) {
        printd(0, "get_thread_tz() ignored - no current thread-local program data\n");
        set = false;
        return 0;
    }
    set = td->tlpd->tz_set;
    return td->tlpd->tz;
}

void clear_thread_tz() {
    ThreadData* td = thread_data.get();
    if (!td->tlpd) {
        printd(0, "clear_thread_tz() ignored - no current thread-local program data\n");
        return;
    }
    td->tlpd->clearTZ();
}

ThreadProgramData* get_thread_program_data() {
   ThreadData* td = thread_data.get();
   assert(td);
   return td->tpd;
}

ThreadProgramData* get_thread_program_data_if_any() {
   ThreadData* td = thread_data.get();
   return td ? td->tpd : nullptr;
}

ThreadLocalProgramData* get_thread_local_program_data() {
   ThreadData* td = thread_data.get();
   assert(td);
   return td->tlpd;
}

static void sync_runtime_config_program(const ThreadData* td);

void thread_ensure_local_program_data() {
    ThreadData* td = thread_data.get();
    assert(td);
    if (td->tlpd || !td->current_pgm) {
        return;
    }
    // A thread with no Program data yet (a binary module's initialization, which runs before any entry; a switch of
    // the current Program to one where the thread has no data, qore#6537) has the current Program without td->tlpd.
    // Set up td->tlpd so that runtime operations (e.g. object construction in AOT init functions) can instantiate
    // local variables on the thread's lvstack.  The data is created as an entry creates it (saveProgram()), so that
    // the thread and the Program record it consistently.  If it throws, td->tlpd is as it was
    td->tpd->saveProgram(false);
    // the thread's RuntimeConfig carries the thread-local data with the Program (see
    // sync_runtime_config_program())
    sync_runtime_config_program(td);
    printd(5, "thread_ensure_local_program_data() set tlpd=%p for pgm=%p\n",
        td->tlpd, td->current_pgm);
}

// pushes a new argv reference counter
void new_argv_ref() {
   thread_data.get()->argv_refs.push();
}

// increments the parse argv reference counter
void inc_argv_ref() {
   thread_data.get()->argv_refs.inc();
}

// pushes an "ignore numeric reference" context
void push_ignore_numeric_argv_ref() {
   thread_data.get()->argv_refs.push_numeric();
}

// pops an "ignore numeric reference" context
void pop_ignore_numeric_argv_ref() {
   thread_data.get()->argv_refs.pop_numeric();
}

// increments the parse argv numeric reference counter
void inc_numeric_argv_ref() {
   thread_data.get()->argv_refs.inc_numeric();
}

// gets the parse argv reference counter and pops the context
int get_pop_argv_ref() {
   return thread_data.get()->argv_refs.pop();
}

// clears the argv reference stack
void clear_argv_ref() {
    thread_data.get()->argv_refs.clear();
}

int get_implicit_element() {
    // Read from tl_runtime_config - the authoritative source for element
    return rc_get_tls_ref().getElement();
}

int save_implicit_element(int n_element) {
    // Update tl_runtime_config - the authoritative source for element - directly (qore#5694)
    return rc_tls_swap_element(n_element);
}

void qore_get_runtime_context(QoreRuntimeContext* rc) {
    if (!rc) {
        return;
    }

    ThreadData* td = thread_data.get();
    if (!td) {
        rc->pgm = nullptr;
        rc->loc = nullptr;
        rc->stmt = nullptr;
        rc->po = 0;
        rc->stack_loc = nullptr;
        rc->element = 0;
        return;
    }

    QoreProgram* pgm = td->current_pgm;
    rc->pgm = pgm ? pgm : td->call_program_context;
    rc->loc = td->runtime_loc;
    rc->stmt = td->runtime_statement;
    rc->po = td->runtime_po_state.po.getLo();
    rc->stack_loc = td->current_stack_location.load(std::memory_order_relaxed);
    rc->element = get_implicit_element();
}

void end_signal_thread(ExceptionSink* xsink) {
    ThreadProgramData* tpd = thread_data.get()->tpd;
    tpd->del(xsink);
    // the signal thread runs the next handler with the same data (qore#7025)
    tpd->reuseAfterDel();
}

bool q_thread_module_program_cache_enabled() {
    ThreadData* td = thread_data.get();
    return td && td->tpd && td->tpd->moduleProgramDataCacheEnabled();
}

void set_module_context(QoreModuleContext* qmc) {
    ThreadData* td = thread_data.get();
    td->qmc = qmc;
}

QoreModuleContext* get_module_context() {
    return thread_data.get()->qmc;
}

QoreModuleDefContext* set_module_def_context(QoreModuleDefContext* qmd) {
    ThreadData* td = thread_data.get();
    QoreModuleDefContext* rv = td->qmd;
    td->qmd = qmd;
    return rv;
}

//! the module definition context of the thread, if it defines the module of the Program being parsed
static QoreModuleDefContext* get_module_def_context(ThreadData* td) {
    QoreModuleDefContext* qmd = td->qmd;
    // another Program parsed while a module is loaded (ex: by its init closure) is not the module's: its module
    // declarations are not the module's
    if (qmd) {
        const QoreProgram* def_pgm = qmd->getDefinitionProgram();
        if (def_pgm && def_pgm != td->current_pgm) {
            return nullptr;
        }
    }
    return qmd;
}

QoreModuleDefContext* get_module_def_context() {
    return get_module_def_context(thread_data.get());
}

void parse_set_module_def_context_name(const QoreProgramLocation* loc, const char* name) {
    ThreadData* td = thread_data.get();
    if (get_module_def_context(td)) {
        QoreUserModuleDefContextHelper* uqmd = static_cast<QoreUserModuleDefContextHelper*>(td->qmd);
        // set name and setup for parsing any header closures / call references
        uqmd->setNameInit(loc, name);
    }
}

const char* set_module_context_name(const char* n) {
    ThreadData* td = thread_data.get();
    const char* rv = td->module_context_name;
    td->module_context_name = n;
    return rv;
}

const char* get_module_context_name() {
    ThreadData* td = thread_data.get();
    return td ? td->module_context_name : nullptr;
}

const char* set_module_context_path(const char* p) {
    ThreadData* td = thread_data.get();
    const char* rv = td->module_context_path;
    td->module_context_path = p;
    return rv;
}

const char* get_module_context_path() {
    ThreadData* td = thread_data.get();
    return td ? td->module_context_path : nullptr;
}

void ModuleContextNamespaceList::clear() {
    for (mcnl_t::iterator i = begin(), e = end(); i != e; ++i)
        delete (*i).nns;
    mcnl_t::clear();
}

void ModuleContextFunctionList::clear() {
    for (mcfl_t::iterator i = begin(), e = end(); i != e; ++i)
        (*i).v->deref();
    mcfl_t::clear();
}

LVarStackBreakHelper::LVarStackBreakHelper() {
    ThreadData* td = thread_data.get();
    if (!td->vstack) {
        vnode = nullptr;
    } else {
        vnode = td->vstack;
        td->vstack = nullptr;
    }
}

LVarStackBreakHelper::~LVarStackBreakHelper() {
    if (vnode) {
        thread_data.get()->vstack = vnode;
    }
}

// The thread's RuntimeConfig carries the current Program and its thread-local data for the code that holds a
// reference to it across nested calls (ex: a statement block evaluating its statements); every helper that changes
// the thread's current Program must therefore also update the RuntimeConfig, and restore it when the helper exits,
// in the same way as the object and class context helpers below; otherwise the caller keeps seeing the Program of
// the last cross-Program call it made
static void sync_runtime_config_program(const ThreadData* td) {
    // the data of the thread's RuntimeConfig, which stays in place for the life of the thread, is looked up once and
    // updated directly, without the calls of the RuntimeConfig's exported interface
    if (!td->rc) {
        td->rc = rc_get_tls_impl();
    }
    td->rc->pgm = td->current_pgm;
    td->rc->tlpd = td->tlpd;
    // the thread's RuntimeConfig keeps its data (it is never assigned)
    assert(rc_get_tls_ref().getProgram() == td->current_pgm);
}

ProgramCallContextHelper::ProgramCallContextHelper(QoreProgram* new_pgm) {
    if (new_pgm) {
        ThreadData* td = thread_data.get();
        pgm = td->call_program_context;
        td->call_program_context = new_pgm;
    } else {
        pgm = reinterpret_cast<QoreProgram*>(-1);
    }
}

ProgramCallContextHelper::~ProgramCallContextHelper() {
    if (pgm != reinterpret_cast<QoreProgram*>(-1)) {
        ThreadData* td = thread_data.get();
        td->call_program_context = pgm;
    }
}

//! returns the thread's local data in the Program for a switch of the current Program to it, or nullptr
/** The data is never created here, and the Program's thread initialization code is not run.  Data is returned only
    where it cannot be cleared while the thread uses it: if \a held, the caller keeps the Program's data from being
    cleared (it holds the Program's thread count or its parse lock); otherwise only if the thread is in the Program
    (qore#6537)
*/
static ThreadLocalProgramData* get_program_context_tlpd(ThreadData* td, QoreProgram* pgm, bool held) {
    // the thread's data is that of the current Program
    if (pgm == td->current_pgm) {
        return td->tlpd;
    }
    if (!td->tpd) {
        return nullptr;
    }
    return held
        ? qore_program_private::findThreadVarData(pgm, td->tpd)
        : qore_program_private::findThreadVarDataIfEntered(pgm, td->tpd, td->tid);
}

QoreProgramContextHelper::QoreProgramContextHelper(QoreProgram* pgm) {
    // allow the program context to be skipped with a nullptr arg
    if (!pgm) {
        old_pgm = reinterpret_cast<QoreProgram*>(-1);
        return;
    }
    ThreadData* td  = thread_data.get();
    ThreadLocalProgramData* new_tlpd = get_program_context_tlpd(td, pgm, false);
    // the thread's local data is switched with the current Program; the data replaced is kept in the thread, as the
    // helper's public layout has room for the Program only (qore#6537).  First, as it can throw: the thread is then
    // as it was
    td->pushProgramContextData(new_tlpd, td->current_pgm);
    old_pgm = td->current_pgm;
    set_thread_current_pgm(td, pgm);
    sync_runtime_config_program(td);
}

QoreProgramContextHelper::~QoreProgramContextHelper() {
    if (old_pgm == reinterpret_cast<QoreProgram*>(-1)) {
        return;
    }
    ThreadData* td  = thread_data.get();
    set_thread_current_pgm(td, old_pgm);
    td->popProgramContextData();
    sync_runtime_config_program(td);
    qore_type_retirement_exit_scan(td);
}

//! Sets the call Program context \a pgm of the frame of a method or a closure if the thread does not have it already
/** @return true if the call Program context was changed, in which case \a old_call_pgm is the caller's
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_switch_method_call_program_context(ThreadData* td, QoreProgram* pgm,
        QoreProgram*& old_call_pgm) {
    // the frame has the call Program context of its caller already, as for a call within a class's Program
    if (!pgm || td->call_program_context == pgm) {
        return false;
    }
    old_call_pgm = td->call_program_context;
    td->call_program_context = pgm;
    return true;
}

//! The part of qore_set_method_call_program_context() for a class whose source Program is not the current Program
/** The class's source Program, which is referenced unless it has module lifetime (see
    qore_class_private::getSourceProgramForCall()), or else the Program of the object
*/
static QORE_INTERN_NOINLINE bool qore_set_method_call_program_context_other(ThreadData* td,
        const qore_class_private* c, QoreObject* obj, QoreProgram*& old_call_pgm, QoreProgram*& referenced_class_pgm) {
    bool referenced = false;
    QoreProgram* pgm = c ? c->getSourceProgramForCall(td->current_pgm, referenced) : nullptr;
    if (referenced) {
        referenced_class_pgm = pgm;
    }
    if (!pgm) {
        // the Program of the object, or for code without a class or an object (a closure created outside a class),
        // the Program it runs in, which the call has entered (qore#7394)
        pgm = obj ? obj->getProgram() : (c ? nullptr : td->current_pgm);
    }
    return qore_switch_method_call_program_context(td, pgm, old_call_pgm);
}

//! Sets the call Program context of the frame of a method or a closure as CodeContextHelperBase::init() does (qore#7079)
/** The source Program of the class \a c, which is kept for the frame unless the thread runs in it already, or else the
    Program of the object \a obj; nothing is written if the thread has that context already.  The current Program is
    read from \a td, and the usual case (the class's source Program is the current Program) is tested inline, so that
    the fast call paths make no other call for it.

    @param old_call_pgm set to the caller's call Program context if it was changed
    @param referenced_class_pgm set to the class's source Program if a reference to it was taken

    @return true if the call Program context was changed
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_set_method_call_program_context(ThreadData* td, const qore_class_private* c,
        QoreObject* obj, QoreProgram*& old_call_pgm, QoreProgram*& referenced_class_pgm) {
    if (c && c->isSourceProgram(td->current_pgm)) {
        return qore_switch_method_call_program_context(td, td->current_pgm, old_call_pgm);
    }
    return qore_set_method_call_program_context_other(td, c, obj, old_call_pgm, referenced_class_pgm);
}

//! Releases the reference to the class's source Program that qore_set_method_call_program_context() took
static QORE_INTERN_NOINLINE void qore_release_method_call_program(QoreProgram* referenced_class_pgm,
        ExceptionSink* xsink) {
    // released once the frame no longer refers to it
    if (xsink) {
        referenced_class_pgm->deref(xsink);
    } else {
        // a path without an exception sink: an exception of the release is reported by the local sink
        ExceptionSink xs;
        referenced_class_pgm->deref(&xs);
    }
}

//! Restores the call Program context that qore_set_method_call_program_context() changed and releases the reference
//! that it took, if any
static QORE_INTERN_ALWAYS_INLINE void qore_restore_method_call_program_context(ThreadData* td, bool switched,
        QoreProgram* old_call_pgm, QoreProgram* referenced_class_pgm, ExceptionSink* xsink) {
    if (switched) {
        td->call_program_context = old_call_pgm;
    }
    if (referenced_class_pgm) {
        qore_release_method_call_program(referenced_class_pgm, xsink);
    }
}

CalleeProgramContextHelper::CalleeProgramContextHelper(void* thread_data_ptr, const qore_class_private* cls,
        ExceptionSink* xsink) : CalleeContextHelper(thread_data_ptr, cls) {
    this->xsink = xsink;
    call_pgm_switched = qore_set_method_call_program_context(td, cls, nullptr, old_call_pgm, referenced_class_pgm);
    call_pgm_restore = call_pgm_switched || referenced_class_pgm;
}

CalleeProgramContextHelper::CalleeProgramContextHelper(QoreListNode* argv, ExceptionSink* xsink,
        const qore_class_private* cls) : CalleeContextHelper(argv, xsink, cls) {
    call_pgm_switched = qore_set_method_call_program_context(td, cls, nullptr, old_call_pgm, referenced_class_pgm);
    call_pgm_restore = call_pgm_switched || referenced_class_pgm;
}

void CalleeProgramContextHelper::restoreCallProgramContext() {
    qore_restore_method_call_program_context(td, call_pgm_switched, old_call_pgm, referenced_class_pgm, xsink);
}

namespace {
//! Records the class frame that \a helper enters in an open update scope (qore#7795)
/** Out of line, so that the class context helpers, which call it only while a scope is open, keep the frames and the
    code of the calls that they are inlined in; a builtin class is trusted and not recorded.  A frame that stays in
    its caller's class is recorded as well: the caller's frame may have been entered before the innermost scope opened,
    which then does not count it.  Fails closed: a frame that cannot be recorded makes the check of every open scope
    count restricted code (see qore_thread_sandboxed_entered_since())
*/
QORE_INTERN_NOINLINE void qore_scope_class_frame_record(ThreadData* td, const void* helper,
        const qore_class_private* cls) noexcept {
    assert(td->shared_update_scopes);
    if (!cls || cls->sys) {
        return;
    }
    try {
        td->scope_class_frames.push_back({helper, cls});
    } catch (std::bad_alloc&) {
        td->scope_class_frames_lost = true;
    }
}

//! Removes the class frame that \a helper recorded, if it recorded one, when it restores its caller's class context
/** The frames are recorded and removed in the order of the helpers' lives (they are locals of the frames of calls,
    also when an exception unwinds them), so the frame of \a helper is the innermost one if it recorded one; it is
    matched by the helper and by the class that the helper entered, which the thread has until the helper restores its
    caller's.  The frames of a scope are removed when it ends in any case (qore_thread_shared_update_scope_end())
*/
QORE_INTERN_NOINLINE void qore_scope_class_frame_remove(ThreadData* td, const void* helper) noexcept {
    std::vector<QoreScopeClassFrame>& frames = td->scope_class_frames;
    if (!frames.empty() && frames.back().helper == helper && frames.back().cls == td->current_class) {
        frames.pop_back();
    }
}

//! Records the class that \a helper enters if an update scope is open on the thread (qore#7795)
/** Without an open scope, the cost is one test of a field of the thread's data
*/
QORE_INTERN_ALWAYS_INLINE void qore_scope_class_enter(ThreadData* td, const void* helper,
        const qore_class_private* cls) {
    if (__builtin_expect(td->shared_update_scopes != 0, 0)) {
        qore_scope_class_frame_record(td, helper, cls);
    }
}

//! Removes the class frame that \a helper recorded, if an update scope is open on the thread; called before the
//! helper restores its caller's class context
QORE_INTERN_ALWAYS_INLINE void qore_scope_class_leave(ThreadData* td, const void* helper) {
    if (__builtin_expect(td->shared_update_scopes != 0, 0)) {
        qore_scope_class_frame_remove(td, helper);
    }
}
}

void qore_thread_shared_update_scope_begin() {
    ThreadData* td = thread_data.get();
    assert(td);
    ++td->shared_update_scopes;
}

size_t qore_thread_scope_class_frame_count() {
    ThreadData* td = thread_data.get();
    return td ? td->scope_class_frames.size() : 0;
}

void qore_thread_shared_update_scope_end(const QoreThreadProgramMarker& marker) {
    ThreadData* td = thread_data.get();
    assert(td && td->shared_update_scopes);
    std::vector<QoreScopeClassFrame>& frames = td->scope_class_frames;
    // the frames entered in the scope have ended with it; any frame left of a helper that did not remove its own
    // cannot outlive the scope, so that no later helper can be taken for it
    assert(frames.size() == marker.class_frames);
    if (frames.size() > marker.class_frames) {
        frames.resize(marker.class_frames);
    }
    if (!--td->shared_update_scopes) {
        frames.clear();
        td->scope_class_frames_lost = false;
    }
}

//! Replaces the thread's implicit arguments with \a restore and then releases them
/** The arguments are no longer the thread's current ones when their release starts: the code that the destructors of
    their values run cannot see a list whose count reached 0 as the current arguments, which code that saves them with a
    reference of its own (qore_rt_push_implicit_arg(), SetImplicitArgv) would raise from 0 and release again, freeing
    the list a second time while its free runs (qore#5694)

    \a restore and \a xsink are references to the members of the helper, so that they are read after the thread's data
    is looked up, only where they are used: read before, they were kept in registers saved across the lookup, which
    cost each call two instructions
*/
static inline void thread_release_implicit_args(ThreadData* td, QoreListNode* const& restore,
        ExceptionSink* const& xsink) {
    QoreListNode* argv = td->current_implicit_arg;
    td->current_implicit_arg = restore;
    if (argv) {
        argv->deref(xsink);
    }
}

CalleeContextHelper::CalleeContextHelper(void* thread_data_ptr, const qore_class_private* cls)
        : td(static_cast<ThreadData*>(thread_data_ptr)) {
    assert(td && td == thread_data.get());
    switchContext(cls);
}

CalleeContextHelper::CalleeContextHelper(QoreListNode* argv, ExceptionSink* xsink, const qore_class_private* cls)
        : td(thread_data.get()), xsink(xsink), old_argv(td->current_implicit_arg), argv_set(true) {
    assert(xsink);
    td->current_implicit_arg = argv;
    switchContext(cls);
}

// inlined explicitly into the constructors, which the calls of user code construct (tools/hot-inlining.txt)
QORE_INTERN_ALWAYS_INLINE void CalleeContextHelper::switchContext(const qore_class_private* cls) {
    // the data of the thread's RuntimeConfig, which stays in place for the life of the thread, is looked up once
    if (!td->rc) {
        td->rc = rc_get_tls_impl();
    }
    RuntimeConfig::Impl* rc = td->rc;
    // nothing to switch: the thread has the callee's context, as a plain function called from a plain function or
    // from top-level code
    if (!td->current_obj && td->current_class == cls && !rc->obj && rc->cls == cls) {
        return;
    }
    switched = true;
    old_obj = td->current_obj;
    old_class = td->current_class;
    old_rc_obj = rc->obj;
    old_rc_class = rc->cls;
    td->current_obj = nullptr;
    td->current_class = cls;
    rc->obj = nullptr;
    rc->cls = cls;
    qore_scope_class_enter(td, this, cls);
}

CalleeContextHelper::CalleeContextHelper(void* thread_data_ptr, QoreObject* obj, const qore_class_private* cls)
        : td(static_cast<ThreadData*>(thread_data_ptr)) {
    assert(td && td == thread_data.get());
    switchObjectContext(obj, cls);
}

void CalleeContextHelper::switchObjectContext(QoreObject* obj, const qore_class_private* cls) {
    // as switchContext(), with the given object
    if (!td->rc) {
        td->rc = rc_get_tls_impl();
    }
    RuntimeConfig::Impl* rc = td->rc;
    // nothing to switch: the thread has the context already, as for a method that calls a method of its own object
    if (td->current_obj == obj && td->current_class == cls && rc->obj == obj && rc->cls == cls) {
        return;
    }
    switched = true;
    old_obj = td->current_obj;
    old_class = td->current_class;
    old_rc_obj = rc->obj;
    old_rc_class = rc->cls;
    td->current_obj = obj;
    td->current_class = cls;
    rc->obj = obj;
    rc->cls = cls;
    qore_scope_class_enter(td, this, cls);
}

void CalleeContextHelper::restoreContext() {
    assert(switched && td->rc);
    qore_scope_class_leave(td, this);
    td->current_obj = old_obj;
    td->current_class = old_class;
    td->rc->obj = old_rc_obj;
    td->rc->cls = old_rc_class;
}

void CalleeContextHelper::releaseArgv() {
    if (argv_set) {
        thread_release_implicit_args(td, nullptr, xsink);
    }
}

void CalleeContextHelper::restoreArgv() {
    // as ~ArgvContextHelper()
    thread_release_implicit_args(td, old_argv, xsink);
}

//! Returns the data of the thread's RuntimeConfig, which stays in place for the life of the thread and is looked up once
//! (see ThreadData::rc and CalleeContextHelper::switchContext()): the object and class contexts of a method call are
//! switched and restored without a lookup of the thread-local RuntimeConfig, which cost a call (rc_get_tls_ref())
//! where the unit had less inline room (qore#6624)
static QORE_INTERN_ALWAYS_INLINE RuntimeConfig::Impl& thread_rc_impl(ThreadData* td) {
    if (!td->rc) {
        td->rc = rc_get_tls_impl();
    }
    return *td->rc;
}

ObjectSubstitutionHelper::ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c)
        : td(thread_data.get()) {
    old_obj = td->current_obj;
    old_class = td->current_class;
    td->current_obj = obj;
    td->current_class = c;
    qore_scope_class_enter(td, this, c);
    RuntimeConfig::Impl& rc = thread_rc_impl(td);
    old_rc_obj = rc.obj;
    old_rc_class = rc.cls;
    rc.obj = obj;
    rc.cls = c;
}

ObjectSubstitutionHelper::ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c, bool keep_class)
        : td(thread_data.get()) {
    old_obj = td->current_obj;
    old_class = td->current_class;
    td->current_obj = obj;
    td->current_class = keep_class ? old_class : c;
    qore_scope_class_enter(td, this, td->current_class);
    RuntimeConfig::Impl& rc = thread_rc_impl(td);
    old_rc_obj = rc.obj;
    old_rc_class = rc.cls;
    rc.obj = obj;
    if (!keep_class) {
        rc.cls = c;
    }
}

ObjectSubstitutionHelper::ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c,
        QoreSetCallProgramContext tag, ExceptionSink* xsink)
        : ObjectSubstitutionHelper(thread_data.get(), obj, c, tag, xsink) {
}

ObjectSubstitutionHelper::ObjectSubstitutionHelper(ThreadData* td, QoreObject* obj, const qore_class_private* c,
        QoreSetCallProgramContext, ExceptionSink* xsink) : td(td), call_pgm_xsink(xsink) {
    assert(td == thread_data.get());
    // as the constructor without the call Program context, in one call
    old_obj = td->current_obj;
    old_class = td->current_class;
    td->current_obj = obj;
    td->current_class = c;
    qore_scope_class_enter(td, this, c);
    RuntimeConfig::Impl& rc = thread_rc_impl(td);
    old_rc_obj = rc.obj;
    old_rc_class = rc.cls;
    rc.obj = obj;
    rc.cls = c;
    call_pgm_switched = qore_set_method_call_program_context(td, c, obj, old_call_pgm, referenced_class_pgm);
}

ObjectSubstitutionHelper::~ObjectSubstitutionHelper() {
    assert(td == thread_data.get());
    // the call Program context is restored first, as the frame's helper for it was destroyed first
    if (call_pgm_switched || referenced_class_pgm) {
        qore_restore_method_call_program_context(td, call_pgm_switched, old_call_pgm, referenced_class_pgm,
            call_pgm_xsink);
    }
    qore_scope_class_leave(td, this);
    td->current_obj = old_obj;
    td->current_class = old_class;
    RuntimeConfig::Impl& rc = thread_rc_impl(td);
    rc.obj = old_rc_obj;
    rc.cls = old_rc_class;
}

namespace {
//! RAII guard for ThreadLocalVariableData::pushFrameBoundary() / popFrameBoundary() on a known ThreadData.
struct QoreLvFrameGuard {
    ThreadData* td;

    explicit QoreLvFrameGuard(ThreadData* td) : td(td) {
        td->tlpd->lvstack.pushFrameBoundary();
    }

    ~QoreLvFrameGuard() {
        assert(td == thread_data.get());
        td->tlpd->lvstack.popFrameBoundary();
    }
};

//! RAII guard for ThreadClosureVariableStack::pushFrameBoundary() / popFrameBoundary() on a known ThreadData.
struct QoreCvFrameGuard {
    ThreadData* td;

    explicit QoreCvFrameGuard(ThreadData* td) : td(td) {
        td->tlpd->cvstack.pushFrameBoundary();
    }

    ~QoreCvFrameGuard() {
        assert(td == thread_data.get());
        td->tlpd->cvstack.popFrameBoundary();
    }
};

//! RAII guard that clears and restores ThreadData::closure_rt_env on a known ThreadData.
struct QoreClosureEnvGuard {
    ThreadData* td;
    const QoreClosureBase* old_env;

    explicit QoreClosureEnvGuard(ThreadData* td) : td(td), old_env(td->closure_rt_env) {
        td->closure_rt_env = nullptr;
    }

    ~QoreClosureEnvGuard() {
        assert(td == thread_data.get());
        td->closure_rt_env = old_env;
    }
};

//! RAII guard for optional implicit arguments (only constructed when the callee reads argv, qore#7043).
struct QoreOptionalImplicitArgsGuard {
    std::optional<ArgvContextHelper> args;

    QoreOptionalImplicitArgsGuard(const UserVariantBase* uvb, ExceptionSink* xsink) {
        if (__builtin_expect(uvb->usesArgv(), 0)) {
            args.emplace(nullptr, xsink);
        }
    }
};

//! RAII guard for compiled body parse options via QoreProgramLocationHelper.
struct QoreOptionalBodyOptionsGuard {
    std::optional<QoreProgramLocationHelper> loc_helper;

    QoreOptionalBodyOptionsGuard(const UserVariantBase* uvb, QoreProgram* pgm) {
        if (__builtin_expect(uvb->getUserSignature()->getParseLocation() != nullptr, 1)) {
            loc_helper.emplace(nullptr, uvb->getParseOptions(qore_program_private::getParseOptions(*pgm)));
        }
    }
};

//! Consolidated context for owning native AOT method calls (qore#7043, #6860).
/** Composes independent RAII guards in construction order (and reverse destruction order) so any exception thrown
    mid-construction (e.g. std::bad_alloc from frame-boundary stack growth or ArgvContextHelper) cleanly unwinds every
    already-constructed guard without leaking thread state or Program references, while reusing ObjectSubstitutionHelper,
    QoreRtUserCallOverrideHelper, QoreRtReceiverTypeInfoGuard, and QoreProgramLocationHelper directly.
*/
struct QoreNativeMethodContext {
    QoreLvFrameGuard lv_frame;
    QoreCvFrameGuard cv_frame;
    QoreClosureEnvGuard closure_env;
    ObjectSubstitutionHelper osh;
    QoreOptionalImplicitArgsGuard implicit_args;
    QoreRtUserCallOverrideHelper po_override;
    QoreRtReceiverTypeInfoGuard receiver_ti_guard;
    QoreOptionalBodyOptionsGuard body_options;

    QoreNativeMethodContext(ThreadData* td, QoreObject* obj, const qore_class_private* cls_priv,
            const UserVariantBase* uvb, QoreProgram* pgm, const QoreTypeInfo* receiver_ti, ExceptionSink* xsink)
        : lv_frame(td),
          cv_frame(td),
          closure_env(td),
          osh(td, obj, cls_priv, QoreSetCallProgramContext{}, xsink),
          implicit_args(uvb, xsink),
          po_override(td, pgm, uvb, pgm),
          receiver_ti_guard(receiver_ti),
          body_options(uvb, pgm) {
    }
};
static_assert(sizeof(QoreNativeMethodContext) <= QORE_RT_NATIVE_METHOD_STATE_SIZE);
static_assert(alignof(QoreNativeMethodContext) <= QORE_RT_NATIVE_METHOD_STATE_ALIGN);
}

QORE_INTERN_NOINLINE int qore_native_method_context_enter(void* storage, QoreProgram* ctx_pgm,
        const QoreMethod* qmethod, const QoreClass* target_qc, const MethodVariantBase* method,
        const UserVariantBase* uvb, const QoreTypeInfo* receiver_ti, bool is_self_method,
        QoreObject* explicit_obj, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    QoreProgram* pgm = td->current_pgm;
    if (__builtin_expect(!pgm || pgm != uvb->pgm || pgm != ctx_pgm || qore_program_private::isSandboxed(pgm)
            || (qore_program_private::hasThreadEntryHandlers(*pgm) && thread_entry_pending(pgm)), 0)) {
        return 0;
    }
    const QoreClass* method_cls = qmethod->getClass();
    const qore_class_private* method_cls_priv = qore_class_private::get(*method_cls);
    // Fast path: when the declaring class's source Program is this thread's active Program, it cannot be deleted
    // while this thread runs in it, so qore_get_method_pgm_context() would return pgm with !sourceDeleted().
    if (__builtin_expect(!method_cls_priv || !method_cls_priv->isSourceProgram(pgm), 0)) {
        QoreSourceProgramHolder holder(nullptr);
        QoreProgram* owner = qore_get_method_pgm_context(*method_cls, holder);
        if ((owner && owner != pgm) || holder.sourceDeleted()) {
            return 0;
        }
    }
    QoreObject* obj = explicit_obj;
    const bool is_static = qmethod->isStatic();
    if (obj) {
        if (__builtin_expect(is_static, 0)) {
            return 0;
        }
    } else if (!is_static) {
        if (__builtin_expect(!is_self_method, 0)) {
            return 0;
        }
        RuntimeConfig::Impl& rc_cur = RuntimeConfigObjectHelper::currentThreadImpl();
        obj = rc_cur.obj ? rc_cur.obj : td->current_obj;
        if (!obj) {
            return 0;
        }
    }
    if (obj) {
        // an object that another thread destroys is entered on the generic path, which refuses the call while the
        // destructor runs (qore_object_private::startCall(), qore#7509), as is one that has been deleted, which raises
        // the error
        if (qore_object_private::checkFastCallEntry(obj) || obj->getClass() != target_qc
                || qore_object_private::get(*obj)->sandbox_provenance
                || qore_method_private::isCopy(*qmethod)) {
            return 0;
        }
        receiver_ti = qore_get_object_receiver_type_info(obj);
        if (QoreTypeInfo::getParameterizedClassType(receiver_ti)) {
            return 0;
        }
    }
    new (storage) QoreNativeMethodContext(td, obj, method->getClassPriv(), uvb, pgm, receiver_ti, xsink);
    return 1;
}

QORE_INTERN_NOINLINE void qore_native_method_context_leave(void* storage) {
    static_cast<QoreNativeMethodContext*>(storage)->~QoreNativeMethodContext();
}

class qore_object_context_helper : public ObjectSubstitutionHelper {
public:
    DLLLOCAL qore_object_context_helper(QoreObject* obj, QoreClass* cls)
            : ObjectSubstitutionHelper(obj, qore_class_private::get(*cls)) {
    }
};

QoreObjectContextHelper::QoreObjectContextHelper(QoreObject* obj, QoreClass* cls)
        : priv(new qore_object_context_helper(obj, cls)) {
}

QoreObjectContextHelper::~QoreObjectContextHelper() {
    delete priv;
}

ClassOnlySubstitutionHelper::ClassOnlySubstitutionHelper(const qore_class_private* qc) {
    ThreadData* td = thread_data.get();
    old_class = td->current_class;
    td->current_class = qc;
    qore_scope_class_enter(td, this, qc);
    RuntimeConfig& rc = rc_get_tls_ref();
    old_rc_class = rc.getClass();
    rc.setClass(qc);
    do_rc_update = true;
}

ClassOnlySubstitutionHelper::~ClassOnlySubstitutionHelper() {
    ThreadData* td = thread_data.get();
    qore_scope_class_leave(td, this);
    td->current_class = old_class;
    if (do_rc_update) {
        rc_get_tls_ref().setClass(old_rc_class);
    }
}

OptionalClassOnlySubstitutionHelper::OptionalClassOnlySubstitutionHelper(const qore_class_private* qc)
        : subst(qc ? true : false) {
    if (qc) {
        ThreadData* td = thread_data.get();
        old_class = td->current_class;
        td->current_class = qc;
        qore_scope_class_enter(td, this, qc);
        RuntimeConfig& rc = rc_get_tls_ref();
        old_rc_class = rc.getClass();
        rc.setClass(qc);
    }
}

OptionalClassOnlySubstitutionHelper::~OptionalClassOnlySubstitutionHelper() {
    if (subst) {
        ThreadData* td = thread_data.get();
        qore_scope_class_leave(td, this);
        td->current_class = old_class;
        rc_get_tls_ref().setClass(old_rc_class);
    }
}

OptionalClassObjSubstitutionHelper::OptionalClassObjSubstitutionHelper(const qore_class_private* qc)
        : subst(qc ? true : false) {
    if (qc) {
        ThreadData* td = thread_data.get();
        old_obj = td->current_obj;
        old_class = td->current_class;
        td->current_obj = nullptr;
        td->current_class = qc;
        qore_scope_class_enter(td, this, qc);
        RuntimeConfig& rc = rc_get_tls_ref();
        old_rc_obj = rc.getObject();
        old_rc_class = rc.getClass();
        rc.setObject(nullptr);
        rc.setClass(qc);
    }
}

OptionalClassObjSubstitutionHelper::~OptionalClassObjSubstitutionHelper() {
    if (subst) {
        ThreadData* td = thread_data.get();
        qore_scope_class_leave(td, this);
        td->current_obj = old_obj;
        td->current_class = old_class;
        RuntimeConfig& rc = rc_get_tls_ref();
        rc.setObject(old_rc_obj);
        rc.setClass(old_rc_class);
    }
}

CodeContextHelperBase::CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
        ExceptionSink* xsink, bool ref_obj) : xsink(xsink) {
    init(code, obj, c, ref_obj, nullptr);
}

CodeContextHelperBase::CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
        ExceptionSink* xsink, bool ref_obj, QoreClassSourceProgramInfo& spgm_info) : xsink(xsink) {
    init(code, obj, c, ref_obj, &spgm_info);
}

CodeContextHelperBase::CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
        ExceptionSink* xsink, bool ref_obj, bool user_code) : xsink(xsink) {
    init(code, obj, c, ref_obj, nullptr, user_code);
}

QORE_INTERN_ALWAYS_INLINE void CodeContextHelperBase::init(const char* code, QoreObject* obj,
        const qore_class_private* c, bool ref_obj, QoreClassSourceProgramInfo* spgm_info, bool user_code) {
    ThreadData* td  = thread_data.get();
    old_code = td->current_code;
    td->current_code = code;

    old_obj = td->current_obj;
    td->current_obj = obj;

    old_class = td->current_class;
    td->current_class = c;
    qore_scope_class_enter(td, this, c);
    // the class context of the caller, for builtin code that applies the caller's member access (reflection)
    old_caller_class = td->caller_class;
    td->caller_class = old_class;
    RuntimeConfig& rc = rc_get_tls_ref();
    old_rc_obj = rc.getObject();
    old_rc_class = rc.getClass();
    rc.setObject(obj);
    rc.setClass(c);
    do_rc_update = true;

    if (obj && ref_obj && obj != old_obj && !qore_object_private::get(*obj)->startCall(c, code, xsink)) {
        do_ref = true;
    } else {
        do_ref = false;
        // a call on the current object takes no reference, but its arguments can have deleted the object too: the
        // call raises the same error as for another object, so that every execution mode raises it (issue #5824)
        if (obj && ref_obj && obj == old_obj) {
            qore_object_private::get(*obj)->checkCurrentObjectCall(c, code, xsink);
        }
    }

    // issue #3024 / issue #3390: save & update the program call context from the code context
    // (class/object) for every frame.  This reverts ca3139789's ("preserve AOT runtime caller
    // contexts") gating of this block behind "no active execution program" back to develop's
    // proven per-frame update.  The gating broke the JNI object-capture path: a runtime
    // Program::callFunction() invoked on a Program object reached through getProgram() left
    // call_program_context pointing at the wrapped target Program, so set_save_object_callback()
    // and the object-save path (both via qore_get_call_program_context()) resolved to different
    // Programs -- the capture callback landed where the caller's objects are NOT created (issue
    // #3390).  AOTSmoke (221/221) and the IR suite (49/49) confirm ca3139789's AOT protection
    // lives in its getProgram() change, not in this gating.
    QoreProgram* call_program_context;
    // the class's source Program is kept for the frame unless the thread runs in it already
    bool class_spgm_referenced = false;
    QoreProgram* class_spgm = c ? c->getSourceProgramForCall(class_spgm_referenced) : nullptr;
    if (class_spgm_referenced) {
        referenced_class_pgm = class_spgm;
    }
    if (spgm_info) {
        spgm_info->pgm = class_spgm;
        spgm_info->referenced = class_spgm_referenced;
    }
    if (class_spgm) {
        call_program_context = class_spgm;
    } else if (obj) {
        call_program_context = obj->getProgram();
    } else if (user_code && td->current_pgm != td->call_program_context) {
        // the body of user code without a class or an object (a plain function, a closure created outside a class)
        // runs with the call Program context of the Program it runs in, which the call has entered: the calls that it
        // makes are made by its Program (qore#7394)
        call_program_context = td->current_pgm;
    } else {
        call_program_context = nullptr;
    }
    if (call_program_context) {
        old_call_program_context = td->call_program_context;
        td->call_program_context = call_program_context;
        do_program_context = true;
    } else {
        do_program_context = false;
    }
}

bool qore_set_function_call_program_context(void*& thread_data_ptr, QoreProgram*& old) {
    if (!thread_data_ptr) {
        thread_data_ptr = thread_data.get();
    }
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    if (!td->current_pgm || td->current_pgm == td->call_program_context) {
        return false;
    }
    old = td->call_program_context;
    td->call_program_context = td->current_pgm;
    return true;
}

void qore_restore_function_call_program_context(void* thread_data_ptr, QoreProgram* old) {
    assert(thread_data_ptr && thread_data_ptr == thread_data.get());
    static_cast<ThreadData*>(thread_data_ptr)->call_program_context = old;
}

CodeContextHelperBase::~CodeContextHelperBase() {
    ThreadData* td = thread_data.get();
    if (do_program_context) {
        td->call_program_context = old_call_program_context;
    }
    if (do_ref) {
        assert(td->current_obj);
        qore_object_private::get(*td->current_obj)->endCall(xsink);
    }
    qore_scope_class_leave(td, this);
    td->current_code = old_code;
    td->current_obj = old_obj;
    td->current_class = old_class;
    td->caller_class = old_caller_class;
    if (do_rc_update) {
        RuntimeConfig& rc = rc_get_tls_ref();
        rc.setObject(old_rc_obj);
        rc.setClass(old_rc_class);
    }
    // released once the frame no longer refers to it
    if (referenced_class_pgm) {
        assert(xsink);
        referenced_class_pgm->deref(xsink);
    }
}

ArgvContextHelper::ArgvContextHelper(QoreListNode* argv, ExceptionSink* n_xsink) : xsink(n_xsink) {
    ThreadData* td  = thread_data.get();
    old_argv = td->current_implicit_arg;
    td->current_implicit_arg = argv;
    //printd(5, "ArgvContextHelper::ArgvContextHelper() setting argv: %p\n", argv);
}

ArgvContextHelper::~ArgvContextHelper() {
    thread_release_implicit_args(thread_data.get(), old_argv, xsink);
    //printd(5, "ArgvContextHelper::~ArgvContextHelper() setting argv: %p\n", old_argv);
}

void ArgvContextHelper::releaseArgv() {
    thread_release_implicit_args(thread_data.get(), nullptr, xsink);
}

SingleArgvContextHelper::SingleArgvContextHelper(QoreValue val, ExceptionSink* n_xsink) : xsink(n_xsink) {
    //printd(5, "SingleArgvContextHelper::SingleArgvContextHelper() this: %p arg: %p (%s)\n", this, val, val ? val->getTypeName() : 0);
    ThreadData* td = thread_data.get();
    old_argv = td->current_implicit_arg;
    QoreListNode* argv;
    if (!val.isNothing()) {
        argv = new QoreListNode(autoTypeInfo);
        argv->push(val, n_xsink);
    } else {
        argv = nullptr;
    }
    td->current_implicit_arg = argv;
}

SingleArgvContextHelper::~SingleArgvContextHelper() {
    thread_release_implicit_args(thread_data.get(), old_argv, xsink);
}

const QoreListNode* thread_get_implicit_args() {
    //printd(5, "thread_get_implicit_args() returning %p\n", thread_data.get()->current_implicit_arg);
    return thread_data.get()->current_implicit_arg;
}

void thread_set_implicit_args(QoreListNode* argv) {
    thread_data.get()->current_implicit_arg = argv;
}

//! Returns an empty list for the implicit arguments of the thread: one of its spare lists, or a new one
static QoreListNode* thread_take_implicit_argv(ThreadData* td) {
    if (QoreListNode* argv = td->takeSpareImplicitArgv()) {
        qore_list_private::prepareReuse(*argv);
        return argv;
    }
    QoreListNode* argv = new QoreListNode(autoTypeInfo);
    qore_list_private::get(*argv)->implicit_argv = true;
    return argv;
}

// documented in qore_thread_intern.h
const QoreListNode* thread_push_two_implicit_args(QoreValue val0, QoreValue val1, bool canonical,
        ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    QoreListNode* old_argv = td->current_implicit_arg;
    // the current arguments are never a list whose free has started (see thread_pop_implicit_args()): native code
    // saves them with a reference of its own (qore_rt_push_implicit_args2())
    assert(!old_argv || old_argv->reference_count());
    QoreListNode* argv = thread_take_implicit_argv(td);
    qore_list_private* p = qore_list_private::get(*argv);
    // the list keeps its declared element type (auto), as the AST interpreter's argument list keeps it (qore#7914): the
    // pushes do not fold the types of the values into the list's type.  Only a new list can fail to grow (a spare
    // list has its storage): its MEMORY-ALLOCATION-ERROR (qore#7466) stays raised and is seen at the next check of the
    // fold's expression, while the arguments are set, as for thread_push_single_implicit_arg(), so that the push is
    // always restored by its PopImplicitArg or by the frame's exit
    for (QoreValue val : {val0, val1}) {
        if (canonical) {
            // the list owns the value whatever the outcome
            qore_list_private::pushCanonicalRaising(*argv, val, xsink);
        } else {
            // the holder keeps the value until the list stores it: memory that cannot be allocated raises the
            // exception and releases it (qore#7466)
            ValueHolder holder(val, xsink);
            p->pushHeld(holder, xsink);
        }
    }
    td->current_implicit_arg = argv;
    return old_argv;
}

// documented in qore_thread_intern.h
const QoreListNode* thread_push_single_implicit_arg(QoreValue val, bool canonical, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    QoreListNode* old_argv = td->current_implicit_arg;
    // the current arguments are never a list whose free has started (see thread_pop_implicit_args()): native code
    // saves them with a reference of its own (qore_rt_push_implicit_arg())
    assert(!old_argv || old_argv->reference_count());
    // a value of NOTHING gives no list, as SingleArgvContextHelper gives none, so that $$ is NOTHING (qore#5804); NULL
    // is a value
    if (val.isNothing()) {
        td->current_implicit_arg = nullptr;
        return old_argv;
    }
    QoreListNode* argv = thread_take_implicit_argv(td);
    if (canonical) {
        qore_list_private::pushCanonical(*argv, val, xsink);
    } else {
        // preserves the complex type of the value (ex: hash<string, bool>)
        qore_list_private::get(*argv)->pushIntern(val);
    }
    td->current_implicit_arg = argv;
    return old_argv;
}

// documented in qore_thread_intern.h
void thread_pop_implicit_args(QoreListNode* old_argv, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    QoreListNode* argv = td->current_implicit_arg;
    // the old arguments are restored before the list is released, as by thread_release_implicit_args(): the list is
    // not the current arguments of the thread while the destructors of its values run code, so that code cannot take a
    // reference to it, and it gets another spare list or a new one if it needs one
    td->current_implicit_arg = old_argv;
    if (!argv) {
        return;
    }
    // the thread holds the only reference to the list while its values are released for reuse; it goes to the spare
    // lists only after their release, empty and still referenced only by the thread (qore#5694)
    if (qore_list_private::releaseForReuse(*argv, xsink)) {
        assert(argv->reference_count() == 1);
        assert(argv->empty());
        if (td->canKeepSpareImplicitArgv()) {
            td->keepSpareImplicitArgv(argv);
            return;
        }
        // the spare lists are full (code that the destructors ran can have filled them): the empty list is freed,
        // which runs no code
    }
    argv->deref(xsink);
}

// documented in qore_thread_intern.h
QoreListNode* thread_take_call_args(size_t nargs) {
    ThreadData* td = thread_data.get();
    if (nargs <= LIST_PAD) [[likely]] {
        if (QoreListNode* args = td->takeSpareImplicitArgv()) {
            qore_list_private::prepareReuse(*args);
            return args;
        }
        // held until it is returned: the reservation below can fail with std::bad_alloc
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), nullptr);
        qore_list_private* p = qore_list_private::get(**args);
        p->implicit_argv = true;
        // the storage that a spare list keeps (LIST_PAD + 1 entries, see qore_list_private::releaseForReuse(); the
        // storage of one entry and its padding): a call of up to LIST_PAD arguments reserves no more, so that its list
        // goes back to the spare lists
        p->reserve(1);
        assert(p->allocated == LIST_PAD + 1);
        return args.release();
    }
    // a call of more arguments than a small spare list holds takes the larger spare list, whose storage is kept up to
    // QORE_THREAD_CALL_ARGS_LARGE_MAX entries
    if (QoreListNode* args = td->takeSpareCallArgsLarge()) {
        qore_list_private::prepareReuse(*args);
        return args;
    }
    // a new list, which the call grows to its size; it is kept as the larger spare list when the call returns
    QoreListNode* args = new QoreListNode(autoTypeInfo);
    qore_list_private::get(*args)->implicit_argv = true;
    return args;
}

// documented in qore_thread_intern.h
void thread_release_call_args(QoreListNode* args, ExceptionSink* xsink) {
    // the values are released before the list goes to the spare lists, so that code that their destructors run takes
    // another spare list or a new one if it needs one
    if (qore_list_private::releaseForReuse(*args, xsink, QORE_THREAD_CALL_ARGS_LARGE_MAX)) {
        assert(args->reference_count() == 1);
        assert(args->empty());
        ThreadData* td = thread_data.get();
        size_t allocated = qore_list_private::get(*args)->allocated;
        if (allocated == LIST_PAD + 1) [[likely]] {
            if (td->canKeepSpareImplicitArgv()) {
                td->keepSpareImplicitArgv(args);
                return;
            }
        } else if (allocated > LIST_PAD + 1) {
            // the larger spare list: code that the destructors ran can have set it meanwhile, and the list with the
            // larger storage is kept, so that calls of different numbers of arguments do not replace it in turn
            QoreListNode* old = td->spare_call_args_large;
            if (!old || qore_list_private::get(*old)->allocated < allocated) {
                args = td->keepSpareCallArgsLarge(args);
                if (!args) {
                    return;
                }
                // the list replaced is empty: its release runs no code
            }
        }
        // the spare lists are full (or the storage of the list is smaller than a spare list's, after a failed
        // reservation): the empty list is freed, which runs no code
    }
    args->deref(xsink);
}

bool runtime_in_object_method(const char* name, const QoreObject* o) {
    ThreadData* td = thread_data.get();
    return (td->current_obj == o && td->current_code == name) ? true : false;
}

QoreObject* runtime_get_stack_object() {
    return (thread_data.get())->current_obj;
}

const qore_class_private* runtime_get_class() {
    return (thread_data.get())->current_class;
}

const qore_class_private* runtime_get_caller_class() {
    return (thread_data.get())->caller_class;
}

void runtime_get_object_and_class(QoreObject*& obj, const qore_class_private*& qc) {
    ThreadData* td = thread_data.get();
    obj = td->current_obj;
    qc = td->current_class;
}

void runtime_get_program_and_class(QoreProgram*& pgm, const qore_class_private*& qc) {
    ThreadData* td = thread_data.get();
    assert(td);
    pgm = td->current_pgm;
    qc = td->current_class;
}

const QoreTypeInfo* runtime_get_receiver_type_info() {
    return thread_data.get()->current_receiver_type_info;
}

const QoreTypeInfo* runtime_set_receiver_type_info(const QoreTypeInfo* ti) {
    return runtime_set_receiver_type_info(thread_data.get(), ti);
}

const QoreTypeInfo* runtime_set_receiver_type_info(void* thread_data_ptr, const QoreTypeInfo* ti) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    const QoreTypeInfo* old = td->current_receiver_type_info;
    td->current_receiver_type_info = ti;
    return old;
}

namespace {
//! marks a thread entry or exit handler running on the thread: entries made while it runs run no handlers
class ThreadEntryHandlerRunHelper {
public:
    ThreadEntryHandlerRunHelper(ThreadData* td) : td(td) {
        ++td->entry_handler_depth;
    }

    ~ThreadEntryHandlerRunHelper() {
        assert(td->entry_handler_depth);
        --td->entry_handler_depth;
    }

private:
    ThreadData* td;
};

//! runs a thread entry or exit handler; its exceptions are raised in the given sink
QoreValue run_thread_entry_handler(ThreadData* td, ResolvedCallReferenceNode* handler, const QoreListNode* args,
        ExceptionSink& xsink) {
    ThreadEntryHandlerRunHelper rh(td);
    try {
        return handler->invoke(args, &xsink);
    } catch (AbstractException& e) {
        e.convert(&xsink);
    }
    return QoreValue();
}
}

bool thread_entry_pending(const QoreProgram* pgm) {
    if (!qore_program_private::hasThreadEntryHandlers(*pgm)) {
        return false;
    }
    // a thread without Qore thread data has entered no Program
    ThreadData* td = thread_data.get();
    return !td || td->entry_pgm != pgm;
}

int ThreadEntryHandlerFrame::enter(QoreProgram* pgm, ExceptionSink* xsink) {
    return enter(thread_data.get(), pgm, xsink);
}

int ThreadEntryHandlerFrame::enter(ThreadData* td, QoreProgram* pgm, ExceptionSink* xsink) {
    assert(!active);
    assert(!handlers);
    assert(pgm);
    old_entry_pgm = td->entry_pgm;
    td->entry_pgm = pgm;
    active = true;
    // no handler runs for a thread that stays in the Program it has entered, or for an entry made by a handler, so
    // that a handler can call into Programs that have handlers without recursion; a Program without handlers, the
    // usual case, is checked without the call that runs them
    if (old_entry_pgm == pgm || td->entry_handler_depth || !qore_program_private::hasThreadEntryHandlers(*pgm)) {
        return 0;
    }
    return enterHandlers(td, pgm, xsink);
}

int ThreadEntryHandlerFrame::enterHandlers(ThreadData* td, QoreProgram* pgm, ExceptionSink* xsink) {
    handlers = qore_program_private::refThreadEntryHandlers(*pgm);
    if (!handlers || !handlers->on_enter) {
        return 0;
    }
    // the caller's sink can already hold an exception, as when a destructor runs while the stack unwinds, so the
    // handler gets a sink of its own, which also tells whether it failed
    ExceptionSink handler_xsink;
    try {
        {
            // the handler runs with the options of the code that set it (qore#6208)
            QoreThreadRuntimeParseOptionsHelper po_helper(&handlers->po);
            token = run_thread_entry_handler(td, handlers->on_enter, nullptr, handler_xsink);
        }
#ifdef DEBUG
        if (qore_dbg_program_entry_fails(QDPES_ENTRY_HANDLER)) {
            throw std::bad_alloc();
        }
#endif
    } catch (...) {
        // a C++ exception (std::bad_alloc) during or after the handler fails the entry as a Qore exception does: the
        // frame is left without the exit handler, and the exception propagates to the code that enters the Program,
        // which undoes the rest of the entry (issue #6198)
        failEntry(td, handler_xsink);
        if (xsink) {
            xsink->assimilate(handler_xsink);
        }
        handler_cpp_exception = true;
        throw;
    }
    if (!handler_xsink) {
        return 0;
    }
    // the entry failed: no exit handler runs for it
    failEntry(td, handler_xsink);
    if (xsink) {
        xsink->assimilate(handler_xsink);
    }
    return -1;
}

//! records a C++ exception that a handler step raised in \a xsink; never throws
static void record_entry_handler_failure(ExceptionSink& xsink, const char* step) noexcept {
    try {
        xsink.raiseException("THREAD-ENTRY-HANDLER-ERROR", "the Program's thread %s handler could not be completed: "
            "out of memory or an internal error", step);
    } catch (...) {
        // nothing more can be recorded
    }
}

void ThreadEntryHandlerFrame::failEntry(ThreadData* td, ExceptionSink& handler_xsink) noexcept {
    try {
        token.discard(&handler_xsink);
    } catch (...) {
        record_entry_handler_failure(handler_xsink, "entry");
    }
    token = QoreValue();
    try {
        handlers->deref(&handler_xsink);
    } catch (...) {
        record_entry_handler_failure(handler_xsink, "entry");
    }
    handlers = nullptr;
    td->entry_pgm = old_entry_pgm;
    active = false;
}

void ThreadEntryHandlerFrame::exit(ExceptionSink* xsink) {
    if (!active) {
        return;
    }
    exit(thread_data.get(), xsink);
}

void ThreadEntryHandlerFrame::exit(ThreadData* td, ExceptionSink* xsink) {
    if (!active) {
        return;
    }
    assert(td == thread_data.get());
    // the frames of a thread are exited in the reverse order of their entry
    assert(td->entry_pgm);
    // the exit handler runs only if the entry handler ran
    if (handlers) {
        exitHandlers(td, xsink);
    }
    td->entry_pgm = old_entry_pgm;
    active = false;
}

void ThreadEntryHandlerFrame::exitHandlers(ThreadData* td, ExceptionSink* xsink) {
    assert(handlers);
    // the handler runs even if an exception is pending; it gets a sink of its own, whose exceptions are added after
    // the pending ones
    ExceptionSink handler_xsink;
    // the frame is left in any case: a C++ exception (std::bad_alloc) from the handler or its arguments is recorded
    // in the sink, so that the code that leaves or undoes an entry completes (issue #6198)
    try {
#ifdef DEBUG
        if (qore_dbg_program_entry_fails(QDPES_EXIT_HANDLER)) {
            throw std::bad_alloc();
        }
#endif
        if (handlers->on_exit) {
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &handler_xsink);
            // the list takes the reference to the value returned by the entry handler, whatever the outcome of the
            // push, so the frame gives it up first
            QoreValue entry_value = token;
            token = QoreValue();
            args->push(entry_value, &handler_xsink);
            // the handler runs with the options of the code that set it (qore#6208)
            QoreThreadRuntimeParseOptionsHelper po_helper(&handlers->po);
            ValueHolder rv(run_thread_entry_handler(td, handlers->on_exit, *args, handler_xsink), &handler_xsink);
        }
    } catch (...) {
        record_entry_handler_failure(handler_xsink, "exit");
    }
    // the value of the entry handler, if the exit handler did not take it
    try {
        token.discard(&handler_xsink);
    } catch (...) {
        record_entry_handler_failure(handler_xsink, "exit");
    }
    token = QoreValue();
    try {
        handlers->deref(&handler_xsink);
    } catch (...) {
        record_entry_handler_failure(handler_xsink, "exit");
    }
    handlers = nullptr;
    if (xsink) {
        xsink->assimilate(handler_xsink);
    }
}

namespace {
//! the state of the entries into Programs with module lifetime without their thread count
struct ModuleUncountedEntries {
    //! the waiter in qore_stop_module_uncounted_entries() waits on it; threads leaving their last entry notify it
    /** A leaf lock: no other lock is taken while it is held
    */
    std::mutex m;
    std::condition_variable cond;
    //! incremented under \a m by each notification, so that the waiter, which checks the threads without \a m, misses
    //! none
    unsigned gen = 0;
    QoreForkStdMutex fork_handler{m, QFLR_LEAF, "module_uncounted_entries", QFLM_ACQUIRE, {&cond}};

    void notify() {
        {
            std::lock_guard<std::mutex> l(m);
            ++gen;
        }
        cond.notify_all();
    }
};

ModuleUncountedEntries& module_uncounted_entries() {
    // never destroyed: threads can leave module code while static objects are destroyed
    static ModuleUncountedEntries* e = new ModuleUncountedEntries;
    return *e;
}

//! true until qore_stop_module_uncounted_entries()
/** A namespace-scope object with constant initialization, which is valid before and after static initialization: it
    is read on every entry into a module's Program, unlike the waiter's state (ModuleUncountedEntries)
*/
std::atomic<bool> module_uncounted_active{true};

//! the TID of the thread that runs the module cleanup once the Programs of the modules are closed to other threads,
//! or -1; see qore_close_module_programs()
std::atomic<int> module_programs_closed_tid{-1};

//! returns true if the Programs of the modules are closed to the given thread; see qore_close_module_programs()
/** They stay open to the thread that runs the module cleanup and to the threads that run the work it handed over
*/
bool qore_module_programs_closed(const ThreadData* td) {
    int tid = module_programs_closed_tid.load(std::memory_order_seq_cst);
    return tid >= 0 && tid != td->tid && !td->module_cleanup_delegate;
}

//! enters a Program with module lifetime without its thread count, if such entries are still allowed
/** The thread counts its own entries; the sequentially consistent increment and load pair with the store and the
    loads of qore_stop_module_uncounted_entries(), so either the stopping thread sees the entry, or the entry sees that
    entries without the thread count have stopped and takes the thread count instead
*/
bool qore_module_uncounted_entry(ThreadData* td) {
    if (!module_uncounted_active.load(std::memory_order_acquire)) {
        return false;
    }
    td->module_uncounted.fetch_add(1, std::memory_order_seq_cst);
    if (module_uncounted_active.load(std::memory_order_seq_cst)) {
        return true;
    }
    // stopped meanwhile: the entry takes the thread count
    if (td->module_uncounted.fetch_sub(1, std::memory_order_seq_cst) == 1) {
        module_uncounted_entries().notify();
    }
    return false;
}

//! leaves an entry made with qore_module_uncounted_entry()
void qore_module_uncounted_exit(ThreadData* td) {
    if (td->module_uncounted.fetch_sub(1, std::memory_order_seq_cst) == 1
            && !module_uncounted_active.load(std::memory_order_seq_cst)) {
        module_uncounted_entries().notify();
    }
}
}

//! raises the exception of an entry into a module's Program that qore_close_module_programs() refuses
//! the description of the exception that refuses an entry into the Program of a module once the module cleanup has
//! closed them (see qore_module_entry_refusals_only())
static const char* QORE_MODULE_PROGRAMS_CLOSED_DESC = "the Program of a module cannot be entered by another thread "
    "while the modules are deleted at the end of the process";

static QORE_INTERN_NOINLINE void qore_raise_module_programs_closed(ThreadData* td, ExceptionSink* xsink) {
    ++td->module_entry_refusals;
    if (xsink) {
        xsink->raiseException("PROGRAM-ERROR", "%s", QORE_MODULE_PROGRAMS_CLOSED_DESC);
    }
}

bool qore_module_programs_closed_current() {
    int tid = module_programs_closed_tid.load(std::memory_order_seq_cst);
    if (tid < 0) {
        return false;
    }
    ThreadData* td = thread_data.get();
    return td && tid != td->tid && !td->module_cleanup_delegate;
}

#ifdef DEBUG
static thread_local int qore_dbg_program_plock_depth = 0;

void qore_dbg_program_plock_enter() {
    ++qore_dbg_program_plock_depth;
}

void qore_dbg_program_plock_leave() {
    assert(qore_dbg_program_plock_depth > 0);
    --qore_dbg_program_plock_depth;
}
#endif

void qore_raise_module_programs_closed_current(ExceptionSink* xsink) {
#ifdef DEBUG
    // Never construct a QoreException (which walks frames and calls Program::getStatementId() -> plock) while
    // holding any Program's plock (qore#8252).
    assert(qore_dbg_program_plock_depth == 0);
#endif
    ThreadData* td = thread_data.get();
    if (td) {
        qore_raise_module_programs_closed(td, xsink);
    } else if (xsink) {
        xsink->raiseException("PROGRAM-ERROR", "%s", QORE_MODULE_PROGRAMS_CLOSED_DESC);
    }
}

const char* qore_module_programs_closed_desc() {
    return QORE_MODULE_PROGRAMS_CLOSED_DESC;
}

//! returns true if the value is a string equal to the given one
static bool qore_value_is_string(const QoreValue& v, const char* str) {
    // the value can be an inline short string, which has no node (issue #7038)
    QoreStringDataHelper sv(v);
    return sv && !strcmp(sv.c_str(), str);
}

bool qore_module_entry_refusals_only(ExceptionSink* xsink) {
    // the ExceptionSink operations are in the library's ops class (#4380)
    QoreException* e = qore_exception_sink_ops(xsink).getException();
    if (!e) {
        return false;
    }
    for (; e; e = e->next) {
        if (!qore_value_is_string(e->err, "PROGRAM-ERROR") || !qore_value_is_string(e->desc,
                QORE_MODULE_PROGRAMS_CLOSED_DESC)) {
            return false;
        }
    }
    return true;
}

namespace {
//! the deadline of the module cleanup in milliseconds, set by qore_set_module_cleanup_timeout() or the
//! QORE_MODULE_CLEANUP_TIMEOUT environment variable (qore#7027)
std::atomic<int64> module_cleanup_timeout_ms{QORE_DEFAULT_MODULE_CLEANUP_TIMEOUT_MS};
//! true once qore_set_module_cleanup_timeout() has set the deadline, which the environment variable then does not
std::atomic<bool> module_cleanup_timeout_set{false};
//! the time of the start of the module cleanup (q_clock_getmicros_monotonic()), or -1 before
//! qore_close_module_programs()
std::atomic<int64> module_cleanup_start_us{-1};
//! true once the module cleanup has reached its deadline and canceled the work that it waited for
std::atomic<bool> module_cleanup_deadline_reached{false};
//! the time that the module cleanup waits after its deadline for the handles of work handed over to another thread
//! (qore_module_cleanup_hold_work()), in milliseconds, or -1 for the default (qore#7239)
std::atomic<int64> module_cleanup_handover_grace_ms{-1};
//! true once qore_set_module_cleanup_handover_grace() has set it, which the environment variable then does not
std::atomic<bool> module_cleanup_handover_grace_set{false};
//! true once the module cleanup has stopped waiting for handles that were not released in time: the modules and
//! their Programs are left as they are, as the threads that hold the handles can still run in them (qore#7239)
std::atomic<bool> module_cleanup_abandoned{false};
}

//! the work of the module cleanup that the current thread runs and that the cleanup counts: the owner of the
//! dispatcher item, if any (see QoreModuleCleanupCountedWorkScope)
thread_local const std::string* qore_module_cleanup_counted_owner = nullptr;
//! true while the current thread runs a dispatcher item that the module cleanup counts
thread_local bool qore_module_cleanup_counted_item_running = false;

int qore_set_module_cleanup_handover_grace(int64 grace_ms) {
    if (grace_ms < 0) {
        return -1;
    }
    module_cleanup_handover_grace_ms.store(grace_ms, std::memory_order_relaxed);
    module_cleanup_handover_grace_set.store(true, std::memory_order_relaxed);
    return 0;
}

int64 qore_get_module_cleanup_handover_grace() {
    int64 grace = module_cleanup_handover_grace_ms.load(std::memory_order_relaxed);
    if (grace >= 0) {
        return grace;
    }
    int64 timeout = qore_get_module_cleanup_timeout();
    return timeout > QORE_DEFAULT_MODULE_CLEANUP_HANDOVER_GRACE_MS ? timeout
        : QORE_DEFAULT_MODULE_CLEANUP_HANDOVER_GRACE_MS;
}

bool qore_module_cleanup_abandoned() {
    return module_cleanup_abandoned.load(std::memory_order_acquire);
}

bool qore_module_cleanup_counted_work_running() {
    return qore_module_cleanup_counted_item_running || qore_module_cleanup_task_running;
}

int qore_set_module_cleanup_timeout(int64 timeout_ms) {
    if (timeout_ms < 0) {
        return -1;
    }
    module_cleanup_timeout_ms.store(timeout_ms, std::memory_order_relaxed);
    module_cleanup_timeout_set.store(true, std::memory_order_relaxed);
    return 0;
}

int64 qore_get_module_cleanup_timeout() {
    return module_cleanup_timeout_ms.load(std::memory_order_relaxed);
}

void qore_init_module_cleanup_timeout() {
    if (module_cleanup_timeout_set.load(std::memory_order_relaxed)) {
        return;
    }
    const char* env = getenv("QORE_MODULE_CLEANUP_TIMEOUT");
    if (!env) {
        return;
    }
    // a non-negative decimal integer of milliseconds, nothing else
    char* end = nullptr;
    errno = 0;
    long long v = *env >= '0' && *env <= '9' ? strtoll(env, &end, 10) : -1;
    if (v < 0 || errno || !end || *end) {
        fprintf(stderr, "error: QORE_MODULE_CLEANUP_TIMEOUT='%s' is not valid: expecting a non-negative integer "
            "number of milliseconds; the default of %d ms is used\n", env, QORE_DEFAULT_MODULE_CLEANUP_TIMEOUT_MS);
        fflush(stderr);
        return;
    }
    module_cleanup_timeout_ms.store(v, std::memory_order_relaxed);
}

void qore_init_module_cleanup_handover_grace() {
    if (module_cleanup_handover_grace_set.load(std::memory_order_relaxed)) {
        return;
    }
    const char* env = getenv("QORE_MODULE_CLEANUP_HANDOVER_GRACE");
    if (!env) {
        return;
    }
    // a non-negative decimal integer of milliseconds, nothing else
    char* end = nullptr;
    errno = 0;
    long long v = *env >= '0' && *env <= '9' ? strtoll(env, &end, 10) : -1;
    if (v < 0 || errno || !end || *end) {
        fprintf(stderr, "error: QORE_MODULE_CLEANUP_HANDOVER_GRACE='%s' is not valid: expecting a non-negative integer "
            "number of milliseconds; the default is used\n", env);
        fflush(stderr);
        return;
    }
    module_cleanup_handover_grace_ms.store(v, std::memory_order_relaxed);
}

bool qore_module_cleanup_deadline_passed() {
    return module_cleanup_deadline_reached.load(std::memory_order_acquire);
}

void qore_close_module_programs() {
    // the deadline of the work that the cleanup waits for is measured from here (see qore_module_cleanup_drain_work())
    module_cleanup_start_us.store(q_clock_getmicros_monotonic(), std::memory_order_relaxed);
    module_programs_closed_tid.store(q_gettid(), std::memory_order_seq_cst);
}

namespace {
//! the work that the module cleanup has handed over and that has not ended (qore#6928)
/** Its lock is a leaf lock (QFLR_LEAF): its holders only count and signal.  None of the work counted exists in a
    child process created with fork(), so the child handler resets the count.
*/
struct QoreModuleCleanupWork : public QoreForkHandler {
    QoreModuleCleanupWork() : QoreForkHandler(QFLR_LEAF, "module_cleanup_work") {
    }

    void prepare() noexcept override {
        lock.lock();
    }

    void parent() noexcept override {
        lock.unlock();
    }

    void child() noexcept override {
        // only the forking thread is left, which holds the lock since prepare(); a waiter of the parent does not exist
        // in the child, so the condition is initialized again
        qore_condition_ops(&cond).reinitAfterFork();
        count = 0;
        handles.clear();
        forked = true;
#ifdef DEBUG
        dbg_held = false;
#endif
        lock.unlock();
    }

    QoreThreadLock lock;
    QoreCondition cond;
    //! true in a child process created with fork(): work that the forking thread held when the count was reset can
    //! end in it, which is not counted
    bool forked = false;
    //! the number of pieces of work counted (see QoreModuleCleanupWorkFlag), including the handles below
    size_t count = 0;
    //! the handles of counted work handed over to another thread that are still held, with who took them and where
    //! (qore_module_cleanup_hold_work(), qore#7239); each one is counted in @ref count
    std::map<int64, std::string> handles;
#ifdef DEBUG
    //! true if the dbg_async_io_hold_module_cleanup_work() test hook has held work that the cleanup must release
    bool dbg_held = false;
#endif

    //! Returns the state, which is never destroyed: work can end in a thread that runs after static destruction
    static QoreModuleCleanupWork& get() {
        static QoreModuleCleanupWork* state = new QoreModuleCleanupWork;
        return *state;
    }
};
}

void qore_module_cleanup_work_begin() {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    ++work.count;
}

void qore_module_cleanup_work_end() {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    if (!work.count) {
        // work of the forking thread that ended in the child, after the count was reset there
        assert(work.forked);
        return;
    }
    if (!--work.count) {
        work.cond.broadcast();
    }
}

bool qore_module_cleanup_handle_held(int64 id) {
    if (id <= 0) {
        return false;
    }
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    return work.handles.find(id) != work.handles.end();
}

size_t qore_module_cleanup_handle_count() {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    return work.handles.size();
}

#ifdef DEBUG
bool qore_dbg_module_cleanup_wait_handles(size_t count, const char* where, int64 timeout_ms) {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    int64 deadline_us = q_clock_getmicros_monotonic() + timeout_ms * 1000;
    AutoLocker al(work.lock);
    // every change of the state is broadcast on the condition (see qore_module_cleanup_hold_work())
    while (true) {
        size_t n = 0;
        for (auto& i : work.handles) {
            if (!where || i.second.find(where) != std::string::npos) {
                ++n;
            }
        }
        if (n >= count) {
            break;
        }
        int64 remaining_us = deadline_us - q_clock_getmicros_monotonic();
        if (remaining_us <= 0) {
            return false;
        }
        work.cond.wait2(work.lock, (remaining_us + 999) / 1000);
    }
    return true;
}
#endif

//! Returns a new random handle id (positive or 0) for qore_module_cleanup_hold_work(); called without the lock
/** The id comes from the cryptographically secure generator of OpenSSL, so that code cannot predict the handles of
    other work from the handles that it takes itself; if that generator fails, from a Mersenne Twister of the thread
    seeded from the random device, or, if that throws, from the clock
*/
static int64 qore_module_cleanup_new_handle_id() {
    uint64_t v = 0;
    if (RAND_bytes(reinterpret_cast<unsigned char*>(&v), sizeof v) != 1) {
        ERR_clear_error();
        thread_local std::unique_ptr<std::mt19937_64> fallback_rng;
        if (!fallback_rng) {
            uint64_t seed;
            try {
                std::random_device rd;
                seed = (static_cast<uint64_t>(rd()) << 32) ^ rd();
            } catch (std::exception&) {
                seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())
                    ^ reinterpret_cast<uintptr_t>(&v);
            }
            fallback_rng.reset(new std::mt19937_64(seed));
        }
        v = (*fallback_rng)();
    }
    return static_cast<int64>(v & 0x7fffffffffffffffull);
}

int64 qore_module_cleanup_hold_work(const std::string& where) {
    // only the work that the cleanup counts can hand it over, so that a handle cannot keep the cleanup waiting for
    // work that it does not wait for in the first place
    if (!qore_module_cleanup_counted_work_running()) {
        return 0;
    }
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    try {
        // a random handle that other code cannot guess, so that it cannot release a handle of other work or run code
        // as work of the cleanup with it (see runModuleCleanupWork()); drawn without the lock, which is a leaf lock
        int64 id = qore_module_cleanup_new_handle_id();
        SafeLocker sl(work.lock);
        // checked under the lock, which the cleanup holds when it drops the handles
        if (qore_module_cleanup_abandoned()) {
            return 0;
        }
        // a collision (or 0), which is very unlikely, is drawn again, also without the lock
        while (!id || work.handles.find(id) != work.handles.end()) {
            sl.unlock();
            id = qore_module_cleanup_new_handle_id();
            sl.lock();
            if (qore_module_cleanup_abandoned()) {
                return 0;
            }
        }
        work.handles.emplace(id, where);
        ++work.count;
        // a cleanup that waits without a time limit for the other work waits for the handles until the end of the
        // grace period from now on
        work.cond.broadcast();
        return id;
    } catch (std::bad_alloc&) {
        // without memory, the work is not handed over: the cleanup does not wait for it, as before
        return 0;
    }
}

bool qore_module_cleanup_release_work(int64 id) {
    if (id <= 0) {
        return false;
    }
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    // a handle released before, or that the cleanup no longer counts once it stopped waiting for it
    std::map<int64, std::string>::iterator i = work.handles.find(id);
    if (i == work.handles.end()) {
        return false;
    }
    work.handles.erase(i);
    assert(work.count);
    if (!--work.count) {
        work.cond.broadcast();
    }
    return true;
}

//! stops counting the handles that are still held; returns their descriptions; called with the lock held
static std::vector<std::string> qore_module_cleanup_drop_handles(QoreModuleCleanupWork& work) {
    std::vector<std::string> names;
    try {
        names.reserve(work.handles.size());
        for (auto& i : work.handles) {
            names.push_back(i.second);
        }
    } catch (std::bad_alloc&) {
        // the handles are dropped anyway; the warning then names fewer of them
    }
    assert(work.count >= work.handles.size());
    work.count -= work.handles.size();
    work.handles.clear();
    // the threads that hold them can still run in the Programs of the modules: those are left as they are
    module_cleanup_abandoned.store(true, std::memory_order_release);
    if (!work.count) {
        work.cond.broadcast();
    }
    return names;
}

#ifdef DEBUG
void qore_dbg_module_cleanup_work_held() {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    work.dbg_held = true;
    work.cond.broadcast();
}
#endif

//! returns the count of the work of the cleanup
static size_t qore_module_cleanup_work_count() {
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    AutoLocker al(work.lock);
    return work.count;
}

//! waits until the count of the work of the cleanup is zero; see qore_module_cleanup_drain_work()
/** With \a deadline_us >= 0 (a time of q_clock_getmicros_monotonic()), the wait ends at that time: returns true if it
    ended there with work still counted
*/
static void qore_module_cleanup_report_dropped_handles(const std::vector<std::string>& names);

static bool qore_module_cleanup_wait_work(bool after_cancel, int64 deadline_us, int64 handle_deadline_us) {
#ifdef DEBUG
    if (after_cancel) {
        qore_dbg_module_cleanup_drain_point(QDMCDP_WAIT_AFTER_CANCEL);
    }
#endif
    QoreModuleCleanupWork& work = QoreModuleCleanupWork::get();
    SafeLocker sl(work.lock);
#ifdef DEBUG
    // the work that the test hook holds, also while the cleanup waits, runs now (see
    // dbg_async_io_hold_module_cleanup_work())
    work.dbg_held = true;
#endif
    while (true) {
#ifdef DEBUG
        if (work.dbg_held) {
            work.dbg_held = false;
            sl.unlock();
            qore_dbg_release_held_module_cleanup_work("the module cleanup waits for its work", false);
            sl.lock();
            continue;
        }
#endif
        if (!work.count) {
            return false;
        }
        if (deadline_us < 0) {
            // after the deadline: the work handed over to other threads is waited for until the end of the grace
            // period (qore_get_module_cleanup_handover_grace()); then the handles that are still held are no longer
            // waited for, and the modules are left as they are; the other work is waited for as before (qore#7239)
            if (!work.handles.empty()) {
                int64 remaining_us = handle_deadline_us - q_clock_getmicros_monotonic();
                if (remaining_us <= 0) {
                    std::vector<std::string> names = qore_module_cleanup_drop_handles(work);
                    sl.unlock();
                    qore_module_cleanup_report_dropped_handles(names);
                    sl.lock();
                    continue;
                }
                work.cond.wait2(work.lock, (remaining_us + 999) / 1000);
                continue;
            }
            work.cond.wait(work.lock);
            continue;
        }
        int64 remaining_us = deadline_us - q_clock_getmicros_monotonic();
        if (remaining_us <= 0) {
            return true;
        }
        // rounded up, so that the wait does not end before the deadline
        work.cond.wait2(work.lock, (remaining_us + 999) / 1000);
    }
}

//! writes the warning that the cleanup no longer waits for the handles of work handed over to other threads
static void qore_module_cleanup_report_dropped_handles(const std::vector<std::string>& names) {
    // a literal, so that the arguments are checked against it, and the size of the buffer follows from it
#define QORE_DROPPED_HANDLES_HEAD "warning: the module cleanup at the end of the process waited " QLLD " ms after " \
        "its deadline (QORE_MODULE_CLEANUP_HANDOVER_GRACE) for %zu piece%s of work handed over to other threads, " \
        "which did not end; the modules are left as they are:"
    // the text, and the most that the two numbers (20 digits and a sign each) and the plural suffix can add
    char head[sizeof(QORE_DROPPED_HANDLES_HEAD) + 2 * 21 + 1];
    snprintf(head, sizeof head, QORE_DROPPED_HANDLES_HEAD, qore_get_module_cleanup_handover_grace(), names.size(),
        names.size() == 1 ? "" : "s");
#undef QORE_DROPPED_HANDLES_HEAD
    // written with one call, so that the output of other threads does not split it
    try {
        std::string msg = head;
        for (size_t i = 0; i < names.size(); ++i) {
            msg += i ? ", " : " ";
            msg += names[i];
        }
        msg += '\n';
        fputs(msg.c_str(), stderr);
    } catch (std::bad_alloc&) {
        fputs(head, stderr);
        for (size_t i = 0; i < names.size(); ++i) {
            fputs(i ? ", " : " ", stderr);
            fputs(names[i].c_str(), stderr);
        }
        fputc('\n', stderr);
    }
    fflush(stderr);
}

void qore_module_cleanup_report_canceled(int kind, const std::vector<std::string>& names) {
    if (names.empty()) {
        // timers only, or the work still counted is the work of operations that the cleanup canceled already
        return;
    }
    char head[256];
    snprintf(head, sizeof head, "warning: the module cleanup at the end of the process %s its deadline of " QLLD
        " ms (QORE_MODULE_CLEANUP_TIMEOUT) and canceled the asynchronous I/O operation%s %s:",
        kind == QMCRC_AT_DEADLINE ? "reached" : "is past", qore_get_module_cleanup_timeout(),
        names.size() == 1 ? "" : "s",
        kind == QMCRC_SUBMITTED_AFTER_DEADLINE ? "submitted after it" : "that had not ended");
    // written with one call, so that the output of other threads does not split it
    try {
        std::string msg = head;
        for (size_t i = 0; i < names.size(); ++i) {
            msg += i ? ", " : " ";
            msg += names[i];
        }
        msg += '\n';
        fputs(msg.c_str(), stderr);
    } catch (std::bad_alloc&) {
        // without memory for the message, its parts are written one after the other
        fputs(head, stderr);
        for (size_t i = 0; i < names.size(); ++i) {
            fputs(i ? ", " : " ", stderr);
            fputs(names[i].c_str(), stderr);
        }
        fputc('\n', stderr);
    }
    fflush(stderr);
}

//! runs a cancel round of the module cleanup; at or after its deadline, writes a warning that names the operations
//! that it canceled; returns the number of operations and timers canceled
/** See qore_async_io_cancel_module_cleanup_uncounted()
*/
static size_t qore_module_cleanup_cancel_round(bool at_deadline) {
    if (!qore_module_cleanup_deadline_passed()) {
        return qore_async_io_cancel_module_cleanup_uncounted();
    }
    std::vector<std::string> names;
    size_t canceled = qore_async_io_cancel_module_cleanup_uncounted(true, &names);
    qore_module_cleanup_report_canceled(at_deadline ? QMCRC_AT_DEADLINE : QMCRC_PAST_DEADLINE, names);
    return canceled;
}

void qore_module_cleanup_drain_work() {
    // the work that the cleanup counts ends, and can submit operations and timers of its own, which it does not count
    // (their context is captured from it): these are canceled for the cleanup, whose onComplete() is then counted, and
    // so on until none is left, so that no work of the cleanup outlives the module it runs in (qore#7027)
    // The round is a command round-trip with every I/O thread: an operation that completed on its own before an I/O
    // thread processed it has its onComplete() queued, and so counted, and so has a timer that fired; so the drain
    // ends only when a round cancels nothing and the count is still zero after it
    // The operations that the work of the cleanup submits are counted and waited for until the deadline of the
    // cleanup, measured from its start (qore_close_module_programs()): then those not ended are canceled, once, and
    // their onComplete() runs as counted work; after the deadline, the cleanup does not wait for the time of any
    // operation (qore#7027)
    int64 start_us = module_cleanup_start_us.load(std::memory_order_relaxed);
    if (start_us < 0) {
        start_us = q_clock_getmicros_monotonic();
    }
    int64 timeout_ms = qore_get_module_cleanup_timeout();
    int64 deadline_us;
    if (__builtin_mul_overflow(timeout_ms, static_cast<int64>(1000), &deadline_us)
            || __builtin_add_overflow(deadline_us, start_us, &deadline_us)) {
        deadline_us = std::numeric_limits<int64>::max();
    }
    int64 grace_us;
    int64 handle_deadline_us;
    if (__builtin_mul_overflow(qore_get_module_cleanup_handover_grace(), static_cast<int64>(1000), &grace_us)
            || __builtin_add_overflow(grace_us, deadline_us, &handle_deadline_us)) {
        handle_deadline_us = std::numeric_limits<int64>::max();
    }
    bool after_cancel = false;
    while (true) {
        bool timed = !module_cleanup_deadline_reached.load(std::memory_order_acquire);
        if (qore_module_cleanup_wait_work(after_cancel, timed ? deadline_us : -1, handle_deadline_us)) {
            // set before the cancel round: the work of the cleanup cannot start new asynchronous work from now on,
            // and the rounds that follow cancel all of its operations that are not canceled yet
            module_cleanup_deadline_reached.store(true, std::memory_order_release);
            qore_module_cleanup_cancel_round(true);
            after_cancel = true;
            continue;
        }
        after_cancel = qore_module_cleanup_cancel_round(false) > 0;
        if (!after_cancel && !qore_module_cleanup_work_count()) {
            break;
        }
    }
}

uint64_t qore_module_entry_refusals() {
    ThreadData* td = thread_data.get();
    return td ? td->module_entry_refusals : 0;
}

thread_local bool qore_module_cleanup_task_running = false;

bool qore_module_cleanup_handed_over_work() {
    if (module_programs_closed_tid.load(std::memory_order_seq_cst) < 0) {
        return false;
    }
    ThreadData* td = thread_data.get();
    return td && td->module_cleanup_delegate;
}

bool qore_module_cleanup_delegation() {
    // the load pairs with the store of qore_close_module_programs(): the thread that runs the cleanup made it, and a
    // thread running work that it handed over was started or given the work after it
    if (module_programs_closed_tid.load(std::memory_order_seq_cst) < 0) {
        return false;
    }
    ThreadData* td = thread_data.get();
    return td && !qore_module_programs_closed(td);
}

QoreModuleCleanupDelegateHelper::QoreModuleCleanupDelegateHelper(bool delegate) {
    if (delegate) {
        td = thread_data.get();
        assert(td);
        ++td->module_cleanup_delegate;
    }
}

void QoreModuleCleanupDelegateHelper::reset() {
    if (td) {
        assert(td->module_cleanup_delegate);
        --td->module_cleanup_delegate;
        td = nullptr;
    }
}

void qore_stop_module_uncounted_entries() {
    ModuleUncountedEntries& e = module_uncounted_entries();
    module_uncounted_active.store(false, std::memory_order_seq_cst);
    ThreadData* self = thread_data.get();
    // the cleanup does not run in module code that it entered without the thread count: the module's Program would be
    // torn down under it
    assert(!self || !self->module_uncounted.load(std::memory_order_relaxed));
    while (true) {
        unsigned gen;
        {
            std::lock_guard<std::mutex> l(e.m);
            gen = e.gen;
        }
        // every thread is checked, also the signal thread and threads being deregistered, which can run module code
        // too, with the thread list lock held, which keeps their thread data in place, but without the leaf lock
        // a foreign thread (a thread of another runtime, a daemon thread of the Python module, for example) is not waited
        // for: it can be blocked in module code for as long as the process lives; the Programs of the modules are left
        // as they are then (see qore_program_private::leaveForeignThreads())
        bool busy = thread_list.anyThreadData([self](ThreadData* td) -> bool {
            return td != self && !td->foreign && td->module_uncounted.load(std::memory_order_seq_cst);
        });
        if (!busy) {
            // no entry without the thread count can be made any more, so the foreign threads found now are the only
            // ones that can be in module code without being counted in a Program
            if (thread_list.anyThreadData([](ThreadData* td) -> bool {
                    return td->foreign && td->module_uncounted.load(std::memory_order_seq_cst);
                })) {
                qore_foreign_threads_in_module_code.store(true, std::memory_order_release);
            }
            return;
        }
#ifdef DEBUG
        // a test learns that the cleanup waits for a thread's entries (called with no lock held)
        if (qore_dbg_module_uncounted_stop_wait_hook_t hook = qore_dbg_module_uncounted_stop_wait_hook.load()) {
            hook();
        }
#endif
        // a thread that has left its last entry since the generation was read has notified already
        std::unique_lock<std::mutex> l(e.m);
        e.cond.wait(l, [&e, gen]() -> bool { return e.gen != gen; });
    }
}

ProgramThreadCountContextHelper::~ProgramThreadCountContextHelper() {
    if (!restore) {
        printd(5, "ProgramThreadCountContextHelper::~ProgramThreadCountContextHelper() this:%p no restore\n", this);
        // the Program was current but not entered: set() entered it without switching
        if (entry_frame.isActive()) {
            entry_frame.exit(ctx_td, xsink);
        }
        restoreDeferral();
        return;
    }
    // the exit handler runs while the thread is still in the Program, before anything is restored
    entry_frame.exit(ctx_td, xsink);
    restoreContext();
}

void ProgramThreadCountContextHelper::suspendDeferral(ThreadData* td) {
    assert(!(exit_work & EXIT_DEFER_SUSPENDED));
    saved_defer = td->cancel_defer_count;
    saved_dtor_defer = td->dtor_cancel_defer_count;
    td->cancel_defer_count = 0;
    td->dtor_cancel_defer_count = 0;
    exit_work |= EXIT_DEFER_SUSPENDED;
}

void ProgramThreadCountContextHelper::finishExitWork() {
    if (exit_work & EXIT_SCOPE_BARRIER) {
        exit_work &= ~EXIT_SCOPE_BARRIER;
        ThreadData* td = thread_data.get();
        assert(td && td->cancel_scope_call_depth);
        --td->cancel_scope_call_depth;
        // the scopes linked during the call into the sandboxed Program; those linked before it stay
        td->releaseCancelScopesAbove(td->cancel_scope_call_depth);
    }
    if (exit_work & EXIT_DEFER_SUSPENDED) {
        ThreadData* td = thread_data.get();
        // added, not assigned: the deferral pushed for the rest of a thread's life by end_thread_cancellation() can be
        // pushed while the context is active (the thread function returned in its Program), and stays
        assert(!td->dtor_cancel_defer_count);
        td->cancel_defer_count += saved_defer;
        td->dtor_cancel_defer_count += saved_dtor_defer;
    }
    if (exit_work & EXIT_FOREIGN_HOLD) {
        exit_work &= ~EXIT_FOREIGN_HOLD;
        qore_thread_pop_foreign_code_entry(count_pgm);
        // a deletion of the Program that the code made while it held it is completed here (see
        // deferDerefIfRunning()); exceptions of the destructors that it runs go to the context's sink
        qore_program_private::decThreadCount(*count_pgm, count_tid, xsink);
    }
    exit_work = 0;
}

int ProgramThreadCountContextHelper::holdForeignCodeProgram(QoreProgram* code_pgm, ExceptionSink* n_xsink) {
    assert(n_xsink);
    assert(!(exit_work & EXIT_FOREIGN_HOLD));
    // the Program of the code was entered by the call already, so this context neither switched nor counted the
    // thread (fails closed if it did: count_pgm is in use)
    if (restore || thread_count_incremented || module_uncounted) {
        assert(false);
        n_xsink->raiseException("PROGRAM-ERROR", "the Program accessed cannot be held for code that runs in another "
            "Program");
        return -1;
    }
    int tid = q_gettid();
    // the code is on the thread's stack while the hold lasts
    if (qore_thread_push_foreign_code_entry(code_pgm, n_xsink)) {
        return -1;
    }
    // the variant keeps the Program allocated (UserVariantBase::setProgram()); entering it is refused once its
    // deletion has started, also by a thread that is not counted in it
    if (qore_program_private::get(*code_pgm)->incThreadCount(tid, n_xsink)) {
        qore_thread_pop_foreign_code_entry(code_pgm);
        return -1;
    }
    count_pgm = code_pgm;
    count_tid = tid;
    xsink = n_xsink;
    exit_work |= EXIT_FOREIGN_HOLD;
    return 0;
}

void ProgramThreadCountContextHelper::restoreContext() {
    // restore thread stacks
    ThreadData* td = ctx_td;
    assert(td && td == thread_data.get());

    QoreProgram* pgm = td->current_pgm;
    printd(5, "ProgramThreadCountContextHelper::restoreContext() this: %p current_pgm: %p " \
        "pgmid: " QLLD ", restoring old pgm: %p old_pgmid: " QLLD " old tlpd: %p old_ctx: %p savefc: %d oldfc: %d " \
        "init_tlpd: %d\n", this, td->current_pgm, td->current_pgm ? (int64)td->current_pgm->getProgramId() : -1LL,
        old_pgm, old_pgm ? (int64)old_pgm->getProgramId() : -1LL, old_tlpd, old_ctx, save_frameCount, old_frameCount,
        init_tlpd);
    if (td->tlpd->dbgIsAttached()) {
        // find if tlpd is in lower context and if not then notify dbgDetach()
        if (isFirstThreadLocalProgramData(td->tlpd)) {
            td->tlpd->dbgDetach(nullptr);
        }
    }
    // the capability frame of a method of a lent object (qore#7052)
    if (!td->capability_frames.empty() && td->capability_frames.back().ctx == this) {
        td->capability_frames.pop_back();
    }
#ifdef DEBUG
    // contexts are left in the reverse order of their entry, so no frame of this context is left below the innermost
    // (a frame left behind would refer to a context that no longer exists)
    for (const ThreadData::CapabilityFrame& cf : td->capability_frames) {
        assert(cf.ctx != this);
    }
#endif
    // the call budgets started when the Program was entered end with the call
    td->sandbox_budgets.leave(td->tid, this);
    restoreDeferral();
    set_thread_current_pgm(td, old_pgm);
    td->tlpd = old_tlpd;
    td->current_pgm_ctx = old_ctx;
    sync_runtime_config_program(td);

    releaseThreadCount(td, pgm);
    // the thread left Qore code: retired declarations that only it held back can be freed (issue #6419)
    qore_type_retirement_exit_scan(td);
}

void ProgramThreadCountContextHelper::releaseThreadCount(ThreadData* td, QoreProgram* pgm) {
    if (thread_count_incremented) {
        thread_count_incremented = false;
        qore_program_private::decThreadCount(*pgm, td->tid, xsink);
    } else if (module_uncounted) {
        module_uncounted = false;
        qore_module_uncounted_exit(td);
#ifdef DEBUG
        qore_program_private::get(*pgm)->dbgNoteExit();
#endif
    }
}

void ProgramThreadCountContextHelper::takeModuleThreadCount(QoreReferenceProgramEntry& rv) {
    assert(module_uncounted);
    // the Program's teardown cannot have started: the module cleanup stops the uncounted entries, and waits for this
    // one to be left, before it clears the data of the module Programs (see qore_stop_module_uncounted_entries());
    // allow_closed_promotion = true permits an already-held foreign uncounted entry to promote even after
    // qore_close_module_programs() has closed fresh entries (qore#8252)
    bool entered = qore_program_private::get(*count_pgm)->enterWithoutContext(count_tid, true, true);
    assert(entered);
    if (entered) {
        rv.pgm = count_pgm;
        rv.tid = count_tid;
    }
}

QORE_INTERN_ALWAYS_INLINE void ProgramThreadCountContextHelper::setSlow(ExceptionSink* xsink, QoreProgram* pgm,
        bool runtime, bool held, bool allow_existing_tidmap) {
    try {
        setRethrow(xsink, pgm, runtime, held, allow_existing_tidmap);
    } catch (std::exception& e) {
        // the entry left the thread as it was; the code that enters the Program gets a Qore exception instead, which
        // it can catch (issue #6255), as for a Qore exception of the entry handler; an exception already in xsink
        // (one that the handler raised, or one propagating while a destructor runs) is the one reported
        if (!xsink) {
            // nothing can tell the caller that the entry failed but the exception
            throw;
        }
        failed = true;
        if (!*xsink) {
            try {
                if (entry_frame.handlerFailedWithCppException()) {
                    xsink->raiseException("THREAD-ENTRY-HANDLER-ERROR", "the Program's thread entry handler could "
                        "not be completed: out of memory or an internal error (%s)", e.what());
                } else {
                    xsink->raiseException("PROGRAM-ENTRY-ERROR", "the thread could not enter Program " QLLD ": out "
                        "of memory or an internal error (%s)", (int64)pgm->getProgramId(), e.what());
                }
            } catch (...) {
                // nothing more can be recorded
            }
        }
    }
}

void ProgramThreadCountContextHelper::set(ExceptionSink* xsink, QoreProgram* pgm, bool runtime) {
    if (!pgm) {
        return;
    }
    // a call within the Program that the thread has entered, the usual case, has nothing to do (see setRethrow()),
    // and is made without the call that converts a C++ exception
    {
        ThreadData* td = thread_data.get();
        if (thread_program_entry_is_noop(td, pgm)) {
            // the Program's code runs with the thread's local data of the Program (qore#6185, qore#6537; see
            // setRethrow())
            assert(td->tlpd->pgm == pgm);
            assert(!old_pgm);
            assert(!entry_frame.isActive());
            ctx_td = td;
            return;
        }
    }
    setSlow(xsink, pgm, runtime);
}

void ProgramThreadCountContextHelper::setForReference(ExceptionSink* xsink, QoreProgram* pgm, bool runtime) {
    if (!pgm) {
        return;
    }
    {
        ThreadData* td = thread_data.get();
        if (thread_program_entry_is_noop(td, pgm)) {
            assert(td->tlpd->pgm == pgm);
            assert(!old_pgm);
            assert(!entry_frame.isActive());
            ctx_td = td;
            return;
        }
    }
    setSlow(xsink, pgm, runtime, false, true);
}

//! returns true if a call of a method of a lent object from the given Program needs a capability frame (qore#7052)
/** A lent object lends to the code it was handed to: only a call from the code of a Program that is not a module's
    (the restricted code itself, the direct user of the object) is a call of the object as a capability; library code
    that acts on an object it holds or was given (a registry of the host's connections, a helper that restricted code
    passes the object to) is checked against its caller as before.  Such a call needs the frame only if that Program
    can be restricted: the walk from the method stops at it, so if its options never restricted a domain and no
    restriction of a sandboxed caller and no restricted provenance frame is on the thread, it decides as with the frame
    (the host's own calls of the objects that it created)
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_lent_method_call_needs_frame(ThreadData* td,
        const QoreProgram* caller_pgm) {
    if (!caller_pgm) {
        return false;
    }
    unsigned seen = qore_program_private::get(*const_cast<QoreProgram*>(caller_pgm))->pwo.parse_options.optionsSeen();
    // a call from module code (also from a Program that was a module's once) is not a call of the object as a
    // capability
    if (seen & SyncParseOptions::POS_MODULE) {
        return false;
    }
    // (also code compiled in another Program, whose restrictions count for the code that it runs in, qore#7202)
    if ((seen & SyncParseOptions::POS_DOMAIN_RESTRICTED) || td->runtime_po_state.caller_restrictions
            || td->runtime_po_state.code_pgm) {
        return true;
    }
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        if (frame->getContext()->origin_restrictions) {
            return true;
        }
    }
    return false;
}

bool qore_lent_method_fast_call_needs_frame(const QoreProgram* caller_pgm) {
    return qore_lent_method_call_needs_frame(thread_data.get(), caller_pgm);
}

void ProgramThreadCountContextHelper::set(ExceptionSink* xsink, QoreProgram* pgm, bool runtime,
        const QoreObject* obj) {
    if (!pgm) {
        return;
    }
    // as set() without the object: a call within the Program does nothing more
    {
        ThreadData* td = thread_data.get();
        if (thread_program_entry_is_noop(td, pgm)) {
            assert(td->tlpd->pgm == pgm);
            assert(!old_pgm);
            assert(!entry_frame.isActive());
            ctx_td = td;
            return;
        }
    }
    setSlow(xsink, pgm, runtime);
    // a call of a method of a lent object that switched to the Program of its code (qore#7052), if any code can be
    // restricted: in a process where no Program ever had a restriction, nothing can be lent to restricted code (see
    // qore_program_restrictions_seen)
    // (not for the destructor, which the code that releases the last reference, or deletes the object, does not call
    // as a capability)
    if (restore && obj && qore_program_restrictions_seen.load(std::memory_order_relaxed)
            && qore_object_private::get(*obj)->capability_origin
            && qore_object_private::get(*obj)->status.load(std::memory_order_relaxed) == OS_OK
            && qore_lent_method_call_needs_frame(ctx_td, old_pgm)) {
        markCapability(obj);
    }
}

static QoreParseOptions qore_restricting_domain_options();

std::atomic<bool> qore_program_restrictions_seen{false};

//! the domains that a host grant lends: those of the system resources that trusted code uses for a restricted caller
//! (qore#6844)
/** A grant does not lend the other domains: native code (whose loading checks \c UNCONTROLLED_API) is never chosen by
    a restricted caller through a grant, and neither are the processes, threads, databases or other domains of the
    trusted code that it calls
*/
static constexpr int64 QORE_GRANT_LENT_DOMAINS = PO_NO_FILESYSTEM | PO_NO_NETWORK | PO_NO_EXTERNAL_INFO;

bool qore_parse_options_restrict_lent_domain(const QoreParseOptions& po) {
    return po.hasAny(QoreParseOptions(QORE_GRANT_LENT_DOMAINS));
}

bool qore_program_restricts_lent_domain(const QoreProgram* pgm) {
    assert(pgm);
    return qore_parse_options_restrict_lent_domain(qore_program_private::getParseOptions(*pgm));
}

std::shared_ptr<std::atomic<bool>> qore_program_lent_gate(const QoreProgram* pgm) {
    if (!pgm) {
        return nullptr;
    }
    std::shared_ptr<std::atomic<bool>> gate = qore_program_private::getLentGate(*pgm);
    // a class whose code is subject to the owner rules opens their process-wide gate before it can be used
    // (qore#8007)
    if (gate && gate->load(std::memory_order_acquire)) {
        qore_open_owner_rules_gate();
    }
    return gate;
}

void qore_open_owner_rules_gate() {
    if (!qore_owner_rules_present.load(std::memory_order_relaxed)) {
        qore_owner_rules_present.store(true, std::memory_order_release);
    }
}

bool qore_owner_rules_active_for_context() {
    // while code is sandboxed, the rules apply to the code of every class
    if (qore_sandboxed_code_present.load(std::memory_order_relaxed)) {
        return true;
    }
    // else to the code of a class whose source Program restricted a lent domain (qore#8007); no class context has no
    // access to the non-public members and methods of another object, nor has a thread without Qore thread data
    // (whose checks would find no class context either)
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    const qore_class_private* class_ctx = td->current_class;
    if (!class_ctx) {
        return false;
    }
    const std::atomic<bool>* gate = class_ctx->lent_gate.get();
    return gate && gate->load(std::memory_order_relaxed);
}

//! true once a lent Program call was recorded (QoreLentProgramInfoHelper): before, no thread has one to look up
static std::atomic<bool> qore_lent_program_info_used{false};

// only the restricting options are noted, not the absence of a positive option (PO_ALLOW_INJECTION and
// PO_ALLOW_DEBUGGER, the domains that qore_parse_options_allow_domain() requires to be set): the checks that test the
// flag first (qore_thread_carries_program_creation(), the lent-method frames) are for the restrictions that the walk of
// the calling code and of the creation of a Program finds, which are qore_restricting_domain_options() (QDOM_ALL
// without POSITIVE_OPTIONS and PO_IN_MODULE) and so never hold a positive option; a Program does not get the positive
// options that its creator lacks through restrictForCreator(), which reads the creator's own options when the Program is
// created, not through a record or the flag (qore#8023)
bool qore_note_program_parse_options(const QoreParseOptions& po) {
    if (!po.hasAny(qore_restricting_domain_options())) {
        return false;
    }
    if (!qore_program_restrictions_seen.load(std::memory_order_relaxed)) {
        qore_program_restrictions_seen.store(true, std::memory_order_relaxed);
    }
    return true;
}


void ProgramThreadCountContextHelper::markCapability(const QoreObject* obj) {
    ThreadData* td = ctx_td;
    assert(td && td->current_pgm_ctx == this);
    // the code of a Program that can be restricted calls the method (see qore_lent_method_call_needs_frame(), checked by
    // set())
    // a method of a lent object that a reference that restricted code created calls (the reference's frame is the
    // innermost apart from the object's own) runs for that code
    const QoreSandboxProvenanceHelper* frame = td->sandbox_provenance;
    const QoreSandboxContext* own = qore_object_private::get(*obj)->sandbox_provenance;
    // (the object's own frame can be applied more than once: again after a switch between Programs, qore#7302)
    while (frame && own && frame->getContext() == own) {
        frame = frame->getPrevious();
    }
    if (frame) {
        const QoreSandboxContext* ctx = frame->getContext();
        if (ctx->reference && ctx->origin_restrictions) {
            return;
        }
    }
    try {
        td->capability_frames.push_back({this, td->sandbox_provenance,
            {td->runtime_po_state.caller_restrictions_gen, td->thread_caller_restrictions_gen,
            td->call_program_context, ++td->grant_seq, td->foreign_code_entries.size()}, td->current_pgm});
    } catch (std::bad_alloc&) {
        // without the frame, the method runs for the code that calls it (fail closed)
    }
}


void ProgramThreadCountContextHelper::setHeld(ExceptionSink* xsink, QoreProgram* pgm) {
    if (!pgm) {
        return;
    }
    // as set(): a call within the Program that the thread has entered has nothing to do
    {
        ThreadData* td = thread_data.get();
        if (thread_program_entry_is_noop(td, pgm)) {
            assert(td->tlpd->pgm == pgm);
            ctx_td = td;
            return;
        }
    }
    setSlow(xsink, pgm, true, true);
}

void ProgramThreadCountContextHelper::setRethrow(ExceptionSink* xsink, QoreProgram* pgm, bool runtime, bool held,
        bool allow_existing_tidmap) {
    if (!pgm) {
        return;
    }
    assert(!old_pgm);
    assert(!entry_frame.isActive());

    ThreadData* td = thread_data.get();
    ctx_td = td;
    // A thread can have the current program without tlpd (see thread_ensure_local_program_data(); qore#6537).
    // User-code execution still needs tlpd for local and closure variable access, so a runtime entry only skips setup
    // when the current program already has a live thread-local program data frame; a parse-time entry uses no local
    // data, and needs none to stay in the current Program (a call, which has the data, makes the same comparisons as
    // before)
    if (pgm == td->current_pgm && (td->tlpd || !runtime)) {
        // the thread's local data is that of the current Program (qore#6185, qore#6537)
        assert(!td->tlpd || td->tlpd->pgm == pgm);
        // restricted code never runs with cancellation deferred, also when it is called in its own Program from
        // code that defers it (a builtin class's destructor runs in its caller's Program; thread teardown); the code
        // of a trusted (governed) sandbox keeps the deferral of its caller, as other trusted code does (qore#7737)
        if ((td->cancel_defer_count || td->dtor_cancel_defer_count) && qore_program_is_restricted(pgm)) {
            suspendDeferral(td);
        }
        // the current Program is not always the entered one: it is also set to parse or commit a Program, or to
        // look up its metadata, and code that runs then enters the Program here, which runs its entry handler; a
        // call within the entered Program, the usual case, costs only this comparison
        if (td->entry_pgm != pgm) {
            this->xsink = xsink;
            try {
                if (entry_frame.enter(td, pgm, xsink)) {
                    failed = true;
                }
            } catch (...) {
                // the exception propagates from the constructor, whose destructor then does not run (a helper that
                // calls set() later runs it, which finds nothing left to undo: the frame is inactive and the deferral
                // restored; issue #6198)
                restoreDeferral();
                throw;
            }
        }
        return;
    }
    setOtherProgram(td, xsink, pgm, runtime, held, allow_existing_tidmap);
    // the entry, the entry handler or the thread initialization code raised an exception
    if (*xsink) {
        failed = true;
    }
}

QORE_INTERN_NOINLINE void ProgramThreadCountContextHelper::enterSandboxBudgets(ThreadData* td,
        qore_program_private* pp) {
    QoreSandboxManager* own_ptr;
    QoreSandboxManager* creator_ptr;
    pp->getSandboxManagerRefs(own_ptr, creator_ptr);
    ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
    ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
    // the sandbox of the code that created the Program has call budgets in it as well: a call into the Program by
    // trusted code is a call of that sandbox (a call made inside a budget of the manager starts none)
    if (own) {
        td->sandbox_budgets.enter(td->tid, *own, this);
    }
    if (creator) {
        td->sandbox_budgets.enter(td->tid, *creator, this);
    }
}

void ProgramThreadCountContextHelper::setOtherProgram(ThreadData* td, ExceptionSink* xsink, QoreProgram* pgm,
        bool runtime, bool held, bool allow_existing_tidmap) {
    old_pgm = td->current_pgm;
    old_tlpd = td->tlpd;
    old_frameCount = old_tlpd ? old_tlpd->lvstack.getFrameCount() : -1;
    old_ctx = td->current_pgm_ctx;
    // the provenance frames applied from now on are applied while the code of the Program entered runs (qore#7302)
    old_provenance = td->sandbox_provenance;
    // no sandbox lookup has been made in the context yet (see sandboxChainClear())
    sandbox_clear_gen = 0;

    printd(5, "ProgramThreadCountContextHelper::set() this:%p current_pgm:%p "
        "pgmid:" QLLD " new_pgm: %p new_pgmid:" QLLD " cur_tlpd:%p cur_ctx:%p fc:%d\n", this, old_pgm,
        old_pgm ? (int64)old_pgm->getProgramId() : -1LL, pgm, pgm ? (int64)pgm->getProgramId() : -1LL, old_tlpd, old_ctx,
        old_frameCount);
    qore_program_private* pp = qore_program_private::get(*pgm);
    this->xsink = xsink;
    // ProgramRuntimeParseContextHelper locks a program for parsing (with the thread's tlpd there, if it has one, which
    // it does not create). Nested cross-program calls can temporarily switch away
    // from that program while module init is still running; re-entering the
    // same-thread parse-locked program only needs a local frame. Calling
    // incThreadCount() is invalid while parsing_in_progress is set.
    // a call that holds the Program for its whole duration (QoreNativeCallProgramPin, setHeld()) needs no count of its
    // own: the thread is counted in the Program already, or entered it without the count as a module's Program, which
    // the module cleanup waits for; while code is parsed or committed in the Program, the counted entry below decides
    // its refusal of the runtime entry (read without the lock, as for enterWithoutContextIfParseRefused(): a parse that
    // starts after this read can refuse later entries)
    const bool skip_thread_count = (held && !pp->parsing_in_progress.load() && !pp->commit_entry_restricted.load())
        || pp->parsingLocked(td->tid);
    if (!skip_thread_count) {
        if (runtime && td->pending_program_entry && td->pending_program_entry->adopt(pgm, count_pgm, count_tid,
                thread_count_incremented, module_uncounted)) {
            // Adopted the Program entry already acquired during method lookup (qore#8207).
            // If it was a non-uncounted entry into a module Program whose cleanup closed module Programs since
            // lookup, release the adopted thread count and refuse entry as below.
            if (!module_uncounted && pp->module_lifetime.load(std::memory_order_acquire)
                    && qore_module_programs_closed(td)) {
                releaseThreadCount(td, pgm);
                qore_raise_module_programs_closed(td, xsink);
                failed = true;
                return;
            }
        } else if (runtime && pp->module_lifetime.load(std::memory_order_acquire) && qore_module_uncounted_entry(td)) {
            // the Program of a module is deleted only by the module manager's cleanup, which stops these entries first:
            // a call into module code then needs neither the Program's lock nor its thread count, so concurrent calls do
            // not contend for them (see qore_stop_module_uncounted_entries())
            // the checks of incThreadCount() do not apply: the Program is not being torn down while these entries are
            // allowed, and a module's Program is not parsed again once the module is registered
            module_uncounted = true;
            count_pgm = pgm;
            count_tid = td->tid;
#ifdef DEBUG
            pp->dbgNoteEntry();
            // a test can hold the thread here, once it is in the Program, before any of its code runs
            if (qore_dbg_program_entry_hook_t hook = qore_dbg_program_entry_hook.load()) {
                hook(pgm);
            }
#endif
        } else {
#ifdef DEBUG
            // a test can hold the thread here, right before the atomic closed check + counted entry (qore#8252)
            if (qore_dbg_program_entry_hook_t hook = qore_dbg_program_entry_before_count_hook.load()) {
                hook(pgm);
            }
#endif
            // try to increment thread count; incThreadCount() atomically checks whether module cleanup has closed
            // module-lifetime Programs under plock before counting the thread (qore#8252)
            // a refused entry (the Program is closed, deleted or parsed) runs none of the Program's code
            if (pp->incThreadCount(td->tid, xsink, allow_existing_tidmap)) {
                printd(5, "ProgramThreadCountContextHelper::set() failed\n");
                failed = true;
                return;
            }
            thread_count_incremented = true;
            count_pgm = pgm;
            count_tid = td->tid;
#ifdef DEBUG
            // a test can hold the thread here, once it is counted in the Program, before any of its code runs
            if (qore_dbg_program_entry_hook_t hook = qore_dbg_program_entry_hook.load()) {
                hook(pgm);
            }
#endif
        }
    }

    // set up thread stacks; an exception (std::bad_alloc) restores the thread and releases the thread count before it
    // propagates from the constructor, whose destructor does not run (issue #6198)
    restore = true;
#ifdef DEBUG
    pp->dbgNoteContextSwitch();
#endif
    set_thread_current_pgm(td, pgm);
    bool first_entry = false;
    try {
#ifdef DEBUG
        if (qore_dbg_program_entry_fails(QDPES_SWITCH)) {
            throw std::bad_alloc();
        }
#endif
        // the thread's local data in a module's Program stays in place while entries without the thread count are
        // allowed: it is cached in the thread, which then takes no lock of the Program (see findModuleProgramData())
        ThreadLocalProgramData* cached_tlpd = module_uncounted ? td->tpd->findModuleProgramData(pgm) : nullptr;
        if (cached_tlpd) {
            td->tlpd = cached_tlpd;
            init_tlpd = false;
            if (runtime) {
                qore_program_private::instantiateThreadVarData(*pgm, *cached_tlpd);
            }
        } else {
            init_tlpd = td->tpd->saveProgram(runtime, &first_entry); // set new td->tlpd
            if (module_uncounted) {
                td->tpd->cacheModuleProgramData(pgm, td->tlpd);
            }
        }
    } catch (...) {
        // the thread's data was recorded before the failure: the thread initialization code runs on the thread's
        // first entry that succeeds
        if (first_entry && runtime) {
            td->tlpd->thread_init_pending = true;
        }
        restore = false;
        set_thread_current_pgm(td, old_pgm);
        td->tlpd = old_tlpd;
        releaseThreadCount(td, pgm);
        module_uncounted = false;
        throw;
    }
    if (init_tlpd && runtime) {
        // the thread initialization code runs on the thread's first entry that succeeds
        td->tlpd->thread_init_pending = true;
    }
    td->current_pgm_ctx = this;
    sync_runtime_config_program(td);
    save_frameCount = td->tlpd->lvstack.getFrameCount();

    // from here on the context is switched: an exception leaves the entry as the destructor would
    try {
        enterSwitched(td, xsink, pgm, pp, runtime);
    } catch (...) {
        if (restore) {
            if (entry_frame.isActive()) {
                entry_frame.exit(td, xsink);
            }
            restoreContext();
            restore = false;
        }
        throw;
    }
}

bool ProgramThreadCountContextHelper::enterSandboxedProgram(ThreadData* td, ExceptionSink* xsink,
        qore_program_private* pp) {
    enterSandboxBudgets(td, pp);
    // the code of another tenant does not run in a trusted build that a tenant called (qore#6536)
    if (td->sandbox_budgets.isIsolationRefused()) {
        td->sandbox_budgets.raiseIsolation(xsink, "entering a Program");
        restoreContext();
        restore = false;
        return true;
    }
    return false;
}

void ProgramThreadCountContextHelper::enterSwitched(ThreadData* td, ExceptionSink* xsink, QoreProgram* pgm,
        qore_program_private* pp, bool runtime) {
#ifdef DEBUG
    if (qore_dbg_program_entry_fails(QDPES_SWITCHED)) {
        throw std::bad_alloc();
    }
#endif
    // entering a Program with a sandbox manager starts a call budget if the manager has a time limit and the thread
    // is not already running a call of it (see design/sandbox-resource-limits.md)
    // (almost every Program has no manager, which is checked without the call that takes a reference to it)
    if (pp->hasSandboxManager() && enterSandboxedProgram(td, xsink, pp)) {
        return;
    }
    // restricted code never runs with cancellation deferred (a trusted destructor, a cleanup critical section or
    // thread teardown that calls it); a Program that sandboxed code created has no manager of its own, so the flag
    // decides with the sandbox that it keeps of its creator (qore_program_is_restricted()); the code of a trusted
    // (governed) sandbox keeps the deferral, as other trusted code does (qore#7737)
    if ((td->cancel_defer_count || td->dtor_cancel_defer_count) && qore_program_is_restricted(pgm)) {
        suspendDeferral(td);
    }
    // the cancellation scopes that the code of a sandboxed Program links on the thread are released when the call
    // returns: a scope only bounds the code that created it, and never the caller's code that runs after the call
    // (see "Cancellation Scopes" in design/cooperative-cancellation.md)
    if (qore_program_is_sandboxed(pgm)) {
        ++td->cancel_scope_call_depth;
        exit_work |= EXIT_SCOPE_BARRIER;
    }

    // the entry handler runs once the thread is in the Program, and before any of the Program's code, including its
    // thread initialization code; the Program holds the thread count, so it is not being destroyed.  If the handler
    // fails, the Program's code must not run: the switch is undone, and the exception tells the caller not to run it
    if (entry_frame.enter(td, pgm, xsink)) {
        restoreContext();
        restore = false;
        return;
    }
#ifdef DEBUG
    if (qore_dbg_program_entry_fails(QDPES_ENTERED)) {
        throw std::bad_alloc();
    }
#endif

    // the Program's thread initialization code runs on the thread's first entry into the Program that succeeds; a
    // first entry whose entry handler failed left it pending
    if (runtime && td->tlpd->thread_init_pending) {
        td->tlpd->thread_init_pending = false;
        qore_program_private::doThreadInit(*pgm, xsink);
    }

    printd(5, "ProgramThreadCountContextHelper::set() this:%p tlpd:%p savefc:%d oldfc:%d "
        "init_tlpd:%d\n", this, td->tlpd, save_frameCount, old_frameCount, init_tlpd
    );

    // a Program without a debug program attached needs no attach notification: it would find none and leave the
    // thread's data detached (a debug program attached later marks the thread's data for a pending attach)
    if (pp->hasDebuggerAttached() && td->tpd->canRunDebugCallbacks() && !td->tlpd->dbgIsAttached()) {
        // find if tlpd is in lower context and if not then notify dbgAttach()
        if (isFirstThreadLocalProgramData(td->tlpd)) {
            td->tlpd->dbgAttach(xsink);
        }
    }
}

void ProgramThreadCountContextHelper::setTopLevel() {
    // only a context that switched to the Program is on the thread's chain of contexts; init_tlpd is used by set()
    // (which ran already) and then only to count the context's bottom frame (getContextFrame()), so it marks the
    // top-level code's frame too, with no field of its own that every context would initialize
    if (restore && isFirstThreadLocalProgramData(ctx_td->tlpd)) {
        init_tlpd = true;
    }
}

bool ProgramThreadCountContextHelper::isFirstThreadLocalProgramData(const ThreadLocalProgramData* tlpd) const{
    /* find if tlpd is in lower context, i.e. the first usage of particular tlpd
        Not sure if may be substituted with init_tlpd when calling dbgXX event.
        Using isFirstThreadLocalProgramData instead of init_tlpd when looking for context provides
        corrupted frame as there is frame shift at init_tlpd.
    */
    const ProgramThreadCountContextHelper* ch = this;
    do {
        if (ch->old_tlpd == tlpd) {
            break;
        }
        ch = ch->old_ctx;
    } while (ch);
    return !ch;
}

//! Raises AOT-FRAME-ERROR if a frame from the current one to the given one is a call of AOT-compiled code without one
/** A call that AOT-compiled code makes directly to native code of user code pushes no frame on the stack of local
    variables, as the callee keeps its local variables in native code (issue #5890); counted on that stack, the frame
    would be another call's.  Each call of user code has an entry on the thread's call stack, and that of such a call
    has a type of its own (qore_is_aot_native_call_frame()), so the frames are matched with the entries, the newest
    first, from that of the caller of get_local_vars() or set_local_var_value() (below the entry of the builtin
    function itself, if it has one).

    The match ends where a frame can have no entry of its own, so that no frame is matched with the entry of another:
    - at the first entry that is not one of a call of user code: the frame of top-level code (of a Program run with
      Program::run() as well) and of an expression evaluated with Program::evalExpression() has none
    - after the entry of a call made from another Program, which getContextFrame() can count with a frame of the
      called Program that has no entry, that of the context that entered the Program on the thread first (init_tlpd);
      the entry gives the Program of the caller (getProgram()), and a direct call of AOT-compiled code is made in its
      own Program

    The frames from there on are not checked.  The check is made here only, so that calls cost nothing for it.

    The match also gives the location where the requested frame runs (\a frame_loc): that of the entry of the call
    that the frame makes, or, for frame 0, that of the entry of the builtin function, or the runtime location if it
    has none; it is not known (nullptr) for a frame past the end of the match.

    @param pgm the Program of the code that calls the builtin function
    @param frame_loc set to the location where the frame runs, or nullptr if it is not known

    @return 0 if OK, -1 if an exception was raised
*/
static int check_aot_native_frames(ThreadData* td, QoreProgram* pgm, int frame, ExceptionSink* xsink,
        const QoreProgramLocation*& frame_loc) {
    frame_loc = nullptr;
    const QoreStackLocation* loc = td->current_stack_location.load(std::memory_order_relaxed);
    // the location where frame 0 runs: that of the call of the builtin function
    const QoreProgramLocation* run_loc = td->runtime_loc;
    // the entry of the builtin function that looks up the frame
    if (loc && loc->getCallType() == CT_BUILTIN) {
        const std::string& name = loc->getCallName();
        if (name == "get_local_vars" || name == "set_local_var_value") {
            run_loc = &loc->getLocation();
            loc = loc->getNext();
        }
    }
    for (int i = 0; i <= frame; ++i, loc = loc->getNext()) {
        if (i == frame) {
            frame_loc = run_loc;
        }
        if (!loc || loc->getCallType() != CT_USER) {
            break;
        }
        // the location where the caller (frame i + 1) runs: that of the call, or, for a call that a builtin function
        // made (as call_function() does), that of the call of the outermost builtin function of the chain of builtin
        // calls below it, which the caller made; the location of a call that a builtin function makes is that of
        // builtin code, which would make the code of the caller look interpreted (qore#8030)
        run_loc = &loc->getLocation();
        for (const QoreStackLocation* bloc = loc->getNext(); bloc && bloc->getCallType() == CT_BUILTIN;
                bloc = bloc->getNext()) {
            run_loc = &bloc->getLocation();
        }
        if (qore_is_aot_native_call_frame(loc)) {
            if (i == frame) {
                xsink->raiseException("AOT-FRAME-ERROR", "frame %d is a call of '%s' that AOT-compiled code made "
                    "directly to native code, which has no frame of its own: its local variables cannot be accessed",
                    i, loc->getCallName().c_str());
            } else {
                xsink->raiseException("AOT-FRAME-ERROR", "frame %d is a call of '%s' that AOT-compiled code made "
                    "directly to native code, which has no frame of its own: frame %d cannot be found", i,
                    loc->getCallName().c_str(), frame);
            }
            return -1;
        }
        // a call made from another Program
        if (loc->getProgram() != pgm) {
            break;
        }
    }
    return 0;
}

/*
   there is context stack where pgm/tlpd might repeat, in this case we need consider frame value when context
   started
*/
ThreadLocalProgramData* ProgramThreadCountContextHelper::getContextFrame(int& frame, ExceptionSink* xsink,
        bool* aot_code) {
    if (frame < 0)
        return nullptr;

    ThreadData* td = thread_data.get();
    // the frames of calls that AOT-compiled code makes directly are checked once the frame was found or found missing
    // without an exception, so that a frame in or past a Program that does not allow debugging raises DEBUGGING
    const int requested_frame = frame;
    QoreProgram* const current_pgm = td->current_pgm;
    ThreadLocalProgramData* tlpd = td->tlpd;
    int frameCount = tlpd->lvstack.getFrameCount();
    const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx;
    QoreProgram* pgm = td->current_pgm;
    printd(5, "ProgramThreadCountContextHelper::getContextFrame(): frame:%d ch:%p tlpd:%p (%d/%d) pgm:%p pgmid:" QLLD " inst:%d init_tlpd:%d\n",
        frame, ch, tlpd, ch ? ch->save_frameCount : -1, frameCount, pgm, (int64)pgm->getProgramId(), tlpd->inst, ch?ch->init_tlpd:-1
    );
    /*
        ThreadFrameBoundaryHelper increments lvstack.getFrameCount after ProgramThreadCountContextHelper saved current frame count
        because when used together in multi inheritance is put at "righter" position. Starting with
        frameCount = -1, so the first pushFrameBoundary increments to 0.
    */
    while (ch && frame >= frameCount - ch->save_frameCount + (ch->init_tlpd ? 1 : 0) ) {
        frame -= frameCount - ch->save_frameCount;
        // the initial instance has one "frame" beyond frame count (i.e. frame_count is -1), as has the context of the
        // top-level code in the thread's first entry into the Program, whose frame has no frame boundary; the
        // thread's data in the Program is normally created before the top-level code runs (when the Program is
        // parsed, for example), so the context of the top-level code is not always the initial instance; setTopLevel()
        // sets init_tlpd for it
        if (ch->init_tlpd) {
            frame--;
        }
        // The context we are ABOUT to pop past: its `old_pgm` is the
        // Program whose frames become visible once we cross this
        // boundary.  If that Program has `%no-debugging`, crossing it
        // is forbidden even when the final landing Program allows
        // debugging — otherwise a debugger-enabled inner Program
        // could side-step a no-debugging outer Program by walking
        // past an empty frame boundary and landing in a different
        // Program behind it (e.g. a QUnit test-case callback Program
        // that happens to allow debugging).  Check before swapping.
        if (ch->old_pgm && !ch->old_pgm->checkAllowDebugging(xsink)) {
            return nullptr;
        }
        pgm = ch->old_pgm;
        tlpd = ch->old_tlpd;
        frameCount = ch->old_frameCount;
        ch = ch->old_ctx;
        if (!tlpd || !pgm) {
            printd(5, "ProgramThreadCountContextHelper::getContextFrame(): frame:%d ch:%p tlpd:%p\n",
                frame, ch, tlpd);
            const QoreProgramLocation* frame_loc;
            check_aot_native_frames(td, current_pgm, requested_frame, xsink, frame_loc);
            return nullptr;
        }
        printd(5, "ProgramThreadCountContextHelper::getContextFrame() L: frame:%d ch:%p tlpd:%p (%d/%d) pgm:%p " \
            "pgmid:" QLLD ", inst:%d init_tlpd:%d\n", frame, ch, tlpd, ch ? ch->save_frameCount : -1, frameCount, pgm,
            (int64)pgm->getProgramId(), tlpd->inst, ch ? ch->init_tlpd: -1);
    }
    const QoreProgramLocation* frame_loc;
    if (!pgm->checkAllowDebugging(xsink)
            || check_aot_native_frames(td, current_pgm, requested_frame, xsink, frame_loc)) {
        return nullptr;
    }
    if (aot_code) {
        *aot_code = qore_is_aot_code_location(frame_loc);
    }
    /* now we know that desired frame should be in tlpd and we must add frame index to consider frames above */
    frame += tlpd->lvstack.getFrameCount() - frameCount;
    printd(5, "ProgramThreadCountContextHelper::getContextFrame(): frame:%d ch:%p tlpd:%p (%d/%d) pgm:%p " \
        "pgmid:" QLLD " inst:%d\n", frame, ch, tlpd, frameCount, tlpd->lvstack.getFrameCount(), pgm,
        (int64)pgm->getProgramId(),
        tlpd->inst);
    return tlpd;
}

std::atomic<uint64_t> qore_sandbox_manager_generation{1};

namespace {
//! Collects the sandbox managers that a walk of the thread's governing sandboxes visits, and combines them
/** Each visited manager is referenced while it is held; the references are released on every exit.  The managers
    are combined in the order in which they were visited, so the result is the manager or composition that the
    walk resolves.
*/
class QoreSandboxManagerCollector {
public:
    QoreSandboxManagerCollector() = default;

    ~QoreSandboxManagerCollector() {
        if (first) {
            first->deref(nullptr);
        }
        for (auto* m : rest) {
            m->deref(nullptr);
        }
    }

    //! Takes a reference to a visited manager; always continues the walk
    bool operator()(QoreSandboxManager* m) {
        assert(m);
        m->ref();
        if (!first) {
            first = m;
            return true;
        }
        // the reference is released if the vector cannot grow
        ReferenceHolder<QoreSandboxManager> holder(m, nullptr);
        rest.push_back(m);
        holder.release();
        return true;
    }

    //! Returns the combination of the visited managers (the caller owns the reference), or nullptr if none
    QoreSandboxManager* combine() const {
        if (!first) {
            return nullptr;
        }
        if (rest.empty()) {
            first->ref();
            return first;
        }
        std::vector<QoreSandboxManager*> all;
        all.reserve(rest.size() + 1);
        all.push_back(first);
        all.insert(all.end(), rest.begin(), rest.end());
        return QoreSandboxComposition::combine(all);
    }

private:
    //! the first visited manager: most walks visit one at most, which needs no allocation
    QoreSandboxManager* first = nullptr;
    //! the other visited managers
    std::vector<QoreSandboxManager*> rest;

    QoreSandboxManagerCollector(const QoreSandboxManagerCollector&) = delete;
    QoreSandboxManagerCollector& operator=(const QoreSandboxManagerCollector&) = delete;
};
}

//! Returns true if the thread's inherited context is not counted for the creator of a capability scope
/** Only the sandbox inherited from the code that started the thread (not a task's capture applied with
    QoreSandboxCaptureHelper, which continues the submitter's operation) when that code was not sandboxed code itself
    (QoreSandboxContext::capturer_sandboxed: a host's API that starts a thread for a sandboxed caller, not
    call_async() or parallel_map() called by sandboxed code, whose thread runs only the callable's Program), or a
    context that only such a sandbox governed when it was captured (QoreSandboxContext::inherited_only)
*/
static bool skip_inherited_for_creator(const ThreadData* td) {
    const QoreSandboxContext* ctx = td->inherited_sandbox_context;
    return ctx && ((ctx == td->thread_start_sandbox_context && !ctx->capturer_sandboxed) || ctx->inherited_only);
}

//! Returns the innermost sandboxed Program among the thread's entries of code compiled in another Program than the one
//! it runs in from entry \a from on (ThreadData::foreign_code_entries), or nullptr (qore#7202)
/** Such code is on the thread's stack while it runs, also while the code that it called runs, though it enters no
    Program context: the code that it calls is called by sandboxed code, as the code that the code of a sandboxed
    Program calls in another Program is (the Program contexts of the stack)
*/
static QORE_INTERN_ALWAYS_INLINE const QoreProgram* qore_sandboxed_foreign_entry(const ThreadData* td, size_t from) {
    const std::vector<const QoreProgram*>& entries = td->foreign_code_entries;
    for (size_t i = entries.size(); i > from; --i) {
        if (qore_program_is_sandboxed(entries[i - 1])) {
            return entries[i - 1];
        }
    }
    return nullptr;
}

//! As qore_sandboxed_foreign_entry(), for restricted code: the innermost restricted Program among the thread's entries
//! of code compiled in another Program than the one it runs in (qore_program_is_restricted(), which fails closed), or
//! nullptr (qore#7202, qore#7737)
/** @param entry set to the Program found, or nullptr

    @return 1 if a restricted Program is found, 0 if none is, -1 if a Program's sandboxes cannot be resolved for lack of
    memory (\a entry is that Program), so that each caller fails closed in its own direction
*/
static int qore_restricted_foreign_entry_state(const ThreadData* td, size_t from, const QoreProgram*& entry) {
    entry = nullptr;
    const std::vector<const QoreProgram*>& entries = td->foreign_code_entries;
    for (size_t i = entries.size(); i > from; --i) {
        if (int state = qore_program_restricted_state(entries[i - 1])) {
            entry = entries[i - 1];
            return state;
        }
    }
    return 0;
}

//! As qore_restricted_foreign_entry_state(), where a Program whose sandboxes cannot be resolved counts as restricted
//! (fails closed)
static const QoreProgram* qore_restricted_foreign_entry(const ThreadData* td, size_t from) {
    const QoreProgram* entry;
    qore_restricted_foreign_entry_state(td, from, entry);
    return entry;
}

static bool qore_foreign_code_counts(ThreadData* td, const ThreadData::ModuleInitBarrier* mib,
        const ThreadData::GrantSnapshot* grant);

//! Visits the sandbox managers that the Programs and contexts of the current thread contribute
/** The resolution order is: the current Program, then the enclosing caller Programs innermost
    first, then the call-program context fallback, and finally the sandbox the thread inherited from
    the code that started it; the first one found governs.  Inside a sandbox context continued for another thread,
    the context's manager and the managers of the Programs entered inside its scope govern together.  Callers that
    need the Program the manager was found on (ex: get_cancel_scope_pgm_id()) must resolve through this function
    rather than combining a manager lookup with getProgram(): the manager can be found on an enclosing caller Program
    while the current Program has none, which is the normal case for library or module code called from sandboxed
    user code.

    The walk allocates nothing: \a visit is called with each governing manager (non-null, valid for the call) and
    returns false to end the walk; the combination of the visited managers is the governing sandbox
    (QoreSandboxManagerCollector).

    @param td the thread's data
    @param pgm_id if non-null, set to the ID of the Program the manager was found on; must be 0 on entry
    @param policy true to resolve for a policy check (honours a policy barrier and a system-policy capability)
    @param skip_inherited true to leave out the sandbox that the thread inherited from the code that started it and
    contexts that only such a sandbox governed (for the creator of a capability scope; see
    qore_scope_creator_is_sandboxed())
    @param visit called with each governing manager; returns false to end the walk

    @return false if \a visit ended the walk, true otherwise
*/
template <typename V>
static bool visit_thread_sandbox_stack(ThreadData* td, qore_program_id_t* pgm_id, bool policy, bool skip_inherited,
        V& visit) {
    assert(td);
    assert(!pgm_id || !*pgm_id);
    // a module initialization barrier: nothing that the thread had when it was set is used
    // under a lift, resolution ignores the barriers below it
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    // code compiled in another Program than the one it runs in is governed by the sandbox of the Program that compiled
    // it, as if it ran there, in addition to the sandboxes found below; under a policy barrier only if it runs inside
    // the barrier (qore#7202)
    const ThreadData::GrantSnapshot* foreign_grant = (policy && td->sandbox_policy_barrier)
        ? &td->sandbox_policy_barrier_snapshots.back() : nullptr;
    const QoreProgram* visited_code_pgm = nullptr;
    if (QoreProgram* code_pgm = const_cast<QoreProgram*>(td->runtime_po_state.code_pgm)) {
        const ThreadData::GrantSnapshot* grant = foreign_grant;
        if (qore_foreign_code_counts(td, mib, grant)) {
            visited_code_pgm = code_pgm;
            QoreSandboxManager* own_ptr;
            QoreSandboxManager* creator_ptr;
            QoreSandboxManager* pending_ptr;
            qore_program_private::get(*code_pgm)->getSandboxManagerRefs(own_ptr, creator_ptr, policy, nullptr,
                &pending_ptr);
            ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> pending(pending_ptr, nullptr);
            if ((own || creator || pending) && pgm_id && !policy && !*pgm_id) {
                *pgm_id = code_pgm->getProgramId();
            }
            if ((own && !visit(*own)) || (creator && !visit(*creator)) || (pending && !visit(*pending))) {
                return false;
            }
        }
    }
    // and such code of a sandboxed Program that is on the stack below the code that runs, which it called; not that
    // which a module initialization barrier or the policy barrier hides (qore#7202)
    if (!td->foreign_code_entries.empty()) {
        size_t from = mib ? mib->foreign_entries : 0;
        if (foreign_grant && foreign_grant->foreign_entries > from) {
            from = foreign_grant->foreign_entries;
        }
        const QoreProgram* last = visited_code_pgm;
        for (size_t i = td->foreign_code_entries.size(); i > from; --i) {
            QoreProgram* entry = const_cast<QoreProgram*>(td->foreign_code_entries[i - 1]);
            if (entry == last || !qore_program_is_sandboxed(entry)) {
                continue;
            }
            last = entry;
            QoreSandboxManager* own_ptr;
            QoreSandboxManager* creator_ptr;
            QoreSandboxManager* pending_ptr;
            qore_program_private::get(*entry)->getSandboxManagerRefs(own_ptr, creator_ptr, policy, nullptr,
                &pending_ptr);
            ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> pending(pending_ptr, nullptr);
            if ((own || creator || pending) && pgm_id && !policy && !*pgm_id) {
                *pgm_id = entry->getProgramId();
            }
            if ((own && !visit(*own)) || (creator && !visit(*creator)) || (pending && !visit(*pending))) {
                return false;
            }
        }
    }
    // the current Program and the Programs that the thread's contexts left are known to have no manager if a lookup in
    // the current context found none in the same generation: then they are not checked again (see
    // ProgramThreadCountContextHelper::sandboxChainClear()).  Not under a module initialization barrier or a policy
    // barrier, which end the walk of the chain early
    const ProgramThreadCountContextHelper* cur_ctx = td->current_pgm_ctx;
    const bool cacheable = cur_ctx && !mib && !(policy && td->sandbox_policy_barrier);
    const uint64_t gen = cacheable ? qore_sandbox_manager_generation.load(std::memory_order_seq_cst) : 0;
    const bool chain_clear = cacheable && cur_ctx->sandboxChainClear(td->current_pgm, gen);
    // an operation continued for another thread is governed by the sandbox of the thread that started it; the
    // Program of such a manager is only known by its ID (see get_cancel_scope_pgm_id())
    const QoreSandboxContext* continued = (policy && td->trusted_policy_depth
        && td->sandbox_context == td->trusted_policy_context) ? nullptr : td->sandbox_context;
    // a continued operation that only an inherited sandbox governed does not count for the creator of a capability
    // scope, as the inherited sandbox does not (qore_scope_creator_is_sandboxed())
    if (skip_inherited && continued && continued->inherited_only) {
        continued = nullptr;
    }
    if (mib && continued == mib->sandbox_context) {
        continued = nullptr;
    }
    if (const QoreSandboxContext* ctx = continued) {
        QoreSandboxManager* sm = policy ? ctx->policy_manager : ctx->manager;
        if (pgm_id && !policy && sm) {
            *pgm_id = ctx->pgm_id;
        }
        // the Programs entered after the context was applied govern as well, the stricter wins: a context never
        // lowers the sandbox of code that runs inside its scope.  A context captured inside a policy barrier has no
        // policy manager; without this, a sandboxed Program called in the operation (Program::callFunction(), not
        // a closure with provenance) would be unrestricted.  A policy barrier pushed inside the scope stops the walk
        // as below.
        const ProgramThreadCountContextHelper* barrier_ctx = (policy && td->sandbox_policy_barrier)
            ? td->sandbox_policy_barrier_ctx.back()
            : nullptr;
        // without a manager of the context, the Program whose sandbox is reported is the innermost one that
        // contributes a manager, so a manager is never reported with Program ID 0
        auto note_pgm = [&](QoreProgram* p) {
            if (pgm_id && !policy && !*pgm_id) {
                *pgm_id = p->getProgramId();
            }
        };
        // the references of a Program's managers (its own, its creator's sandbox and, in the thread that parses its
        // pending code, the sandbox of the code that added it; qore#8243) are held while they are visited
        auto visit_pgm = [&](QoreProgram* p) -> bool {
            QoreSandboxManager* own_ptr;
            QoreSandboxManager* creator_ptr;
            QoreSandboxManager* pending_ptr;
            qore_program_private::get(*p)->getSandboxManagerRefs(own_ptr, creator_ptr, policy, nullptr, &pending_ptr);
            ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> pending(pending_ptr, nullptr);
            if (!own && !creator && !pending) {
                return true;
            }
            note_pgm(p);
            return (!own || visit(*own)) && (!creator || visit(*creator)) && (!pending || visit(*pending));
        };
        if (td->current_pgm && !chain_clear) {
            if (!visit_pgm(td->current_pgm)) {
                return false;
            }
        }
        for (const ProgramThreadCountContextHelper* ch = chain_clear ? nullptr : td->current_pgm_ctx;
                ch && ch != td->sandbox_context_pgm_ctx && ch != barrier_ctx; ch = ch->getOldContext()) {
            QoreProgram* p = ch->getOldProgram();
            if (p && !visit_pgm(p)) {
                return false;
            }
        }
        // the context's manager is borrowed from the context, which outlives the walk
        return !sm || visit(sm);
    }
    // issue #4285: with a policy barrier active, resolution does not walk out to the callers that
    // established it; see ThreadData::sandbox_policy_barrier and ThreadData::sandbox_policy_barrier_ctx
    const bool barrier = policy && td->sandbox_policy_barrier;
    // the managers of a Program (its own and the sandbox of the code that created it, the policy manager of that code
    // for a policy check) are visited while their references are held.  The first Program found with a manager of its
    // own governs alone, as before, and the walk ends there; the sandbox that a Program keeps of the code that created
    // it, and a manager of its own that code a sandbox governs set, only add to the sandbox of its callers, so the walk
    // goes on (a stricter caller still governs the code that it calls).  Returns true if the walk ends, with its
    // result in \a rv
    //
    // the cache of the thread's context (see sandboxChainClear()) is shared by policy and other lookups, so a Program
    // with a manager for the other kind of lookup counts as well: a Program created for sandboxed code under a
    // system-policy capability keeps a sandbox but no policy manager, and a policy check must not cache that the chain
    // has none for the lookups that follow
    bool visited_any = false;
    // the innermost Program that contributes a manager without ending the walk; reported when no Program's manager
    // governs alone and nothing else sets the ID (a Program-ID report is used to scope cancel_thread())
    qore_program_id_t contrib_id = 0;
    struct ContribReport {
        qore_program_id_t* pgm_id;
        const qore_program_id_t& contrib_id;
        ~ContribReport() {
            if (pgm_id && !*pgm_id && contrib_id) {
                *pgm_id = contrib_id;
            }
        }
    } report_contrib{pgm_id, contrib_id};
    auto try_pgm = [pgm_id, policy, &visit, &visited_any, &contrib_id](QoreProgram* p, bool& rv) -> bool {
        if (!p) {
            return false;
        }
        qore_program_private* pp = qore_program_private::get(*p);
        if (pp->hasSandboxManager()) {
            visited_any = true;
        }
        QoreSandboxManager* own_ptr;
        QoreSandboxManager* creator_ptr;
        QoreSandboxManager* pending_ptr;
        bool own_additive;
        pp->getSandboxManagerRefs(own_ptr, creator_ptr, policy, &own_additive, &pending_ptr);
        ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
        ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
        // the sandbox of the code that added pending code to the Program, in the thread that parses and commits it,
        // adds to the sandbox of the callers as the creator's sandbox does (qore#8243); the chain is then not cached
        // as clear
        ReferenceHolder<QoreSandboxManager> pending(pending_ptr, nullptr);
        if (pending) {
            visited_any = true;
        }
        if (!own && !creator && !pending) {
            return false;
        }
        // a manager that code a sandbox governs set adds to the sandbox of the callers, as a kept sandbox does; only a
        // manager that governs alone ends the walk
        const bool ends = own && !own_additive;
        // the Program whose manager governs alone is reported, as before; otherwise the innermost Program that
        // contributes a manager (see report_contrib)
        if (pgm_id) {
            if (ends) {
                *pgm_id = p->getProgramId();
            } else if (!contrib_id) {
                contrib_id = p->getProgramId();
            }
        }
        if ((own && !visit(*own)) || (creator && !visit(*creator)) || (pending && !visit(*pending))) {
            rv = false;
            return true;
        }
        if (ends) {
            rv = true;
            return true;
        }
        return false;
    };
    bool rv;
    if (!chain_clear) {
        // 1) the current program context; under a module initialization barrier, not the Program that loads the
        // module while no Program has been entered since
        if (!mib || mib->build || td->current_pgm_ctx != mib->ctx || td->current_pgm != mib->pgm) {
            if (try_pgm(td->current_pgm, rv)) {
                return rv;
            }
        }
        // 2) enclosing caller programs via the program-context (call) stack, innermost first
        //
        // a policy barrier stops the walk at the program context that was current when it was pushed: the
        // Programs entered inside the barrier still govern, so a callback that re-enters sandboxed code is
        // checked against its own sandbox, and so is any module code that callback calls, but the caller's
        // sandbox is not inherited by the trusted code running under the barrier
        const ProgramThreadCountContextHelper* barrier_ctx = barrier
            ? td->sandbox_policy_barrier_ctx.back()
            : nullptr;
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
            if (barrier && ch == barrier_ctx) {
                return true;
            }
            // a module initialization barrier: the Program that was current when it was set is the old Program of
            // the first context entered after it
            if (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx)) {
                return true;
            }
            if (try_pgm(ch->getOldProgram(), rv)) {
                return rv;
            }
        }
        // the whole chain was checked: none of its Programs has a manager in this generation
        if (cacheable && !visited_any) {
            cur_ctx->setSandboxChainClear(td->current_pgm, gen);
        }
    }
    if (barrier) {
        return true;
    }
    // 3) call program context fallback: matches getProgram()'s fallback when current_pgm is
    // null (issue #3024), preserving prior single-program resolution in that edge case; not under a module
    // initialization barrier, where it is the context of the code that loads the module
    if (!mib && td->current_pgm != td->call_program_context) {
        if (try_pgm(td->call_program_context, rv)) {
            return rv;
        }
    }
    // 4) the sandbox inherited from the code that started this thread: the outermost caller of everything the
    // thread runs; the Program of its manager is only known by its ID; not the one that the thread had when a module
    // initialization barrier was set
    const QoreSandboxContext* inherited = (skip_inherited && skip_inherited_for_creator(td))
        ? nullptr : td->inherited_sandbox_context;
    if (mib && inherited == mib->inherited_sandbox_context) {
        inherited = nullptr;
    }
    if (const QoreSandboxContext* ctx = inherited) {
        // borrowed from the context, which outlives the walk
        QoreSandboxManager* sm = policy ? ctx->policy_manager : ctx->manager;
        if (sm) {
            if (pgm_id && !policy && !*pgm_id) {
                *pgm_id = ctx->pgm_id;
            }
            return visit(sm);
        }
    }
    return true;
}

//! Resolves the sandbox manager governing the current thread's Programs, optionally reporting the ID of its Program
/** @see visit_thread_sandbox_stack()

    @param pgm_id if non-null, set to the ID of the Program the manager was found on, or 0 if none

    @return the referenced manager (the caller owns the reference), or nullptr if there is none
*/
static QoreSandboxManager* find_thread_sandbox_stack_ref_intern(qore_program_id_t* pgm_id = nullptr,
        bool policy = false) {
    if (pgm_id) {
        *pgm_id = 0;
    }
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    QoreSandboxManagerCollector collect;
    visit_thread_sandbox_stack(td, pgm_id, policy, false, collect);
    return collect.combine();
}

//! Visits the sandbox managers of the provenance of the objects and callbacks that the current thread runs
/** The walk allocates nothing: \a visit is called with each manager (non-null, valid for the call) and returns false
    to end the walk.  With \a skip_inherited, the provenance of host code created where only an inherited sandbox
    governed is left out, as in visit_thread_sandbox_stack()

    @return false if \a visit ended the walk, true otherwise
*/
template <typename V>
static bool visit_thread_provenance(ThreadData* td, bool policy, bool skip_inherited, V& visit,
        const QoreSandboxProvenanceHelper* skip_frame = nullptr) {
    assert(td);
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        if (policy && td->trusted_policy_depth && frame == td->trusted_policy_boundary) {
            break;
        }
        // the frame of the receiver of a builtin method that serializes it (qore_receiver_caller_is_restricted())
        if (frame == skip_frame) {
            continue;
        }
        // the provenance of the code that loads a module is not that of the module's initialization
        if (mib && frame == mib->provenance) {
            break;
        }
        const QoreSandboxContext* ctx = frame->getContext();
        // the provenance of host code created where only an inherited sandbox governed does not count for the
        // creator of a capability scope (qore_scope_creator_is_sandboxed())
        if (skip_inherited && ctx->inherited_only) {
            continue;
        }
        QoreSandboxManager* sm = policy ? ctx->policy_manager : ctx->manager;
        if (sm && !visit(sm)) {
            return false;
        }
    }
    if (!policy || !td->trusted_policy_depth || td->sandbox_context != td->trusted_policy_context) {
        const QoreSandboxContext* ctx = td->sandbox_context ? td->sandbox_context
            : ((skip_inherited && skip_inherited_for_creator(td)) ? nullptr : td->inherited_sandbox_context);
        if (skip_inherited && ctx && ctx->inherited_only) {
            ctx = nullptr;
        }
        if (ctx && !(mib && (ctx == mib->sandbox_context || ctx == mib->inherited_sandbox_context))) {
            QoreSandboxManager* sm = policy ? ctx->provenance_policy_manager : ctx->provenance_manager;
            if (sm && !visit(sm)) {
                return false;
            }
        }
    }
    return true;
}

//! Returns true while no sandbox manager has been created in the process, so that no lookup can find one (qore#7374)
/** The lookups of the managers that govern the calling code return only managers, which exist only once one was
    created: QoreSandboxManager's constructor sets qore_sandbox_seen_flag (release) before the manager can be
    published, so a thread that could find one finds the flag set (acquire); see design/sandbox-trusted-fast-path.md
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_no_sandbox_manager_seen() {
    if (qore_sandbox_seen()) {
        return false;
    }
#ifdef DEBUG
    return qore_dbg_sandbox_fast_path_allowed();
#else
    return true;
#endif
}

static QoreSandboxManager* find_thread_provenance_ref(bool policy,
        const QoreSandboxProvenanceHelper* skip_frame = nullptr) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    QoreSandboxManagerCollector collect;
    visit_thread_provenance(td, policy, false, collect, skip_frame);
    return collect.combine();
}

bool qore_thread_sandbox_allows_uncontrolled_apis(bool policy, bool* found) {
    // no manager exists: none can refuse them (qore#7374); none is found, as a walk that visits no manager reports,
    // so the caller applies the fail-closed rule of policy lookups as it does after a full walk (issue #6942)
    if (qore_no_sandbox_manager_seen()) {
        if (found) {
            *found = false;
        }
        return true;
    }
    ThreadData* td = thread_data.get();
    if (!td) {
        return true;
    }
    // the governing sandbox is the composition of every manager that the walks visit, and a composition allows
    // uncontrolled APIs only if every member does: the first manager that refuses them ends the walk
    auto allows = [found](QoreSandboxManager* sm) -> bool {
        // a manager exists: the fast path above was not taken (qore#7374)
        QORE_ASSERT_SANDBOX_SEEN("uncontrolled API lookup found a manager");
        if (found) {
            *found = true;
        }
        return sm->getUncontrolledApiPolicy();
    };
    return visit_thread_sandbox_stack(td, nullptr, policy, false, allows)
        && visit_thread_provenance(td, policy, false, allows);
}

bool qore_thread_sandbox_governed_by(const QoreSandboxManager* sm) {
    assert(sm);
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the manager, or a composition that it is a member of, governs the code
    auto other = [sm](QoreSandboxManager* governing) -> bool {
        if (governing == sm) {
            return false;
        }
        if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(governing)) {
            return std::find(members->begin(), members->end(), sm) == members->end();
        }
        return true;
    };
    return !(visit_thread_sandbox_stack(td, nullptr, false, false, other)
        && visit_thread_provenance(td, false, false, other));
}

bool qore_caller_tenant_isolated() {
    // trusted code, also under a module initialization barrier for the code that loads library code; fails closed
    // if the governing sandbox cannot be resolved
    if (!qore_caller_is_sandboxed()) {
        return false;
    }
    ThreadData* td = thread_data.get();
    if (!td) {
        return true;
    }
    // the strictest level of the governing sandboxes, as qore_thread_sandbox_allows_uncontrolled_apis() resolves them
    // for QoreSandboxManagerHelper::All: the first manager with tenant isolation ends the walk
    bool governed = false;
    auto code_safety = [&governed](QoreSandboxManager* sm) -> bool {
        governed = true;
        return sm->getEnforcementLevel() == QSEL_CODE_SAFETY;
    };
    if (!visit_thread_sandbox_stack(td, nullptr, false, false, code_safety)
            || !visit_thread_provenance(td, false, false, code_safety)) {
        return true;
    }
    // sandboxed code that no sandbox manager governs: fails closed
    return !governed;
}

static QoreSandboxManager* find_thread_sandbox_manager_ref_intern(qore_program_id_t* pgm_id = nullptr,
        bool policy = false, const QoreSandboxProvenanceHelper* skip_frame = nullptr) {
    // no manager exists: none governs the code (qore#7374)
    if (qore_no_sandbox_manager_seen()) {
        if (pgm_id) {
            *pgm_id = 0;
        }
        return nullptr;
    }
    ReferenceHolder<QoreSandboxManager> base(find_thread_sandbox_stack_ref_intern(pgm_id, policy), nullptr);
    ReferenceHolder<QoreSandboxManager> provenance(find_thread_provenance_ref(policy, skip_frame), nullptr);
#ifdef DEBUG
    // a manager exists: the fast path above was not taken
    if (base || provenance) {
        QORE_ASSERT_SANDBOX_SEEN("manager lookup found a manager");
    }
#endif
    if (!provenance) {
        return base.release();
    }
    if (pgm_id && !*pgm_id) {
        ThreadData* td = thread_data.get();
        // a frame that records only the origin of the code that runs (qore#6520) names no sandbox
        const QoreSandboxProvenanceHelper* frame = td->sandbox_provenance;
        while (frame && !frame->getContext()->manager && !frame->getContext()->policy_manager
                && !frame->getContext()->provenance_manager && !frame->getContext()->provenance_policy_manager) {
            frame = frame->getPrevious();
        }
        if (frame) {
            *pgm_id = frame->getContext()->pgm_id;
        } else {
            const auto* ctx = td->sandbox_context ? td->sandbox_context : td->inherited_sandbox_context;
            if (ctx) {
                *pgm_id = ctx->pgm_id;
            }
        }
    }
    return QoreSandboxComposition::combine({base.operator->(), provenance.operator->()});
}

static QoreSandboxManager* find_thread_base_policy_ref();

QoreSandboxManager* qore_find_thread_sandbox_manager_ref() {
    return find_thread_sandbox_manager_ref_intern();
}

//! Returns true if a Program of the thread's program-context stack is sandboxed by its flag
/** A Program that sandboxed code created is sandboxed for good (qore_program_is_sandboxed()) without a manager of its
    own: the lookups of managers find its sandbox only through its callers, the thread's inherited sandbox and
    provenance.  Every Program of the stack is checked, through any barrier.
*/
static bool thread_stack_has_sandboxed_program(const ThreadData* td) {
    if (qore_program_private::isSandboxed(td->current_pgm)) {
        return true;
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (qore_program_private::isSandboxed(ch->getOldProgram())) {
            return true;
        }
    }
    // and the code of a sandboxed Program that runs in another Program, or the code that it called (qore#7202)
    return qore_program_private::isSandboxed(td->call_program_context) || qore_sandboxed_foreign_entry(td, 0);
}

bool qore_scope_creator_is_sandboxed() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // everything but the sandbox that the thread inherited from the code that started it: the Programs of the
    // calling code and its callers, also those sandboxed by their flag only, a continued operation's or a task's
    // sandbox, and the provenance of objects and callbacks, except contexts that only an inherited sandbox governed
    // when they were captured (QoreSandboxContext::inherited_only)
    if (thread_stack_has_sandboxed_program(td)) {
        return true;
    }
    // any manager that the walks visit governs the creator: the first one ends them
    auto governs = [](QoreSandboxManager*) -> bool {
        return false;
    };
    return !visit_thread_sandbox_stack(td, nullptr, false, true, governs)
        || !visit_thread_provenance(td, false, true, governs);
}

bool qore_scope_creator_is_restricted() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the code of qore_scope_creator_is_sandboxed(), where only restricted code counts (qore#7737): a Program that
    // qore_program_is_restricted() reports restricted, and a sandbox that refuses uncontrolled APIs
    auto restricted = [] (const QoreProgram* pgm) -> bool {
        return qore_program_is_restricted(pgm);
    };
    if (restricted(td->current_pgm)) {
        return true;
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (restricted(ch->getOldProgram())) {
            return true;
        }
    }
    if (restricted(td->call_program_context)) {
        return true;
    }
    // the code of a restricted Program that runs in another Program, or the code that it called (qore#7202)
    // (the compiling Program of the code that runs as its siblings read it, qore_foreign_calling_code_program(): not for
    // module code that it calls, which answers for itself, nor under a module initialization barrier)
    if (qore_restricted_foreign_entry(td, 0) || restricted(qore_foreign_calling_code_program())) {
        return true;
    }
    // the class of restricted code that runs, and a callback, object or continued operation that restricted code (or
    // code acting for it) created, also when it records only a trusted manager (QoreSandboxContext::restricted); not
    // the sandbox that the thread only inherited from the code that started it, as for qore_scope_creator_is_sandboxed()
    if (qore_calling_class_is_restricted()) {
        return true;
    }
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        const QoreSandboxContext* ctx = frame->getContext();
        if (ctx->restricted && !ctx->inherited_only) {
            return true;
        }
    }
    if (td->sandbox_context && td->sandbox_context->restricted && !td->sandbox_context->inherited_only) {
        return true;
    }
    // the first manager that refuses uncontrolled APIs ends the walks
    auto trusts = [](QoreSandboxManager* sm) -> bool {
        return sm->getUncontrolledApiPolicy();
    };
    return !visit_thread_sandbox_stack(td, nullptr, false, true, trusts)
        || !visit_thread_provenance(td, false, true, trusts);
}

bool qore_sandbox_context_is_restricted(const QoreSandboxContext* ctx) {
    assert(ctx);
    // the code that created it was restricted, or acted for restricted code, when it was captured; and the
    // restrictions of the code that created it
    if (ctx->restricted || !ctx->origin_restrictions.empty()) {
        return true;
    }
    bool any = false;
    for (const QoreSandboxManager* sm : {ctx->manager, ctx->policy_manager, ctx->provenance_manager,
            ctx->provenance_policy_manager}) {
        if (!sm) {
            continue;
        }
        any = true;
        // a composition trusts its code only if every member does
        if (!sm->trustsUncontrolledApis()) {
            return true;
        }
    }
    // fails closed: provenance of sandboxed code whose sandbox it did not record cannot be told trusted
    return !any && (ctx->origin_sandboxed || ctx->capturer_sandboxed);
}

//! Returns true if \a caller, the frame below a builtin call's own frame, is the frame of the Qore code that made the
//! call: the frame of user code, or none (the first call of a thread)
/** Another frame (the frame of another builtin, such as call_function() or Program::callFunction(), which can have
    changed the Program context of the call) is not the code that made the call
*/
static bool qore_frame_called_by_code(const QoreStackLocation* caller) {
    return !caller || caller->getCallType() == CT_USER;
}

const char* thread_capability_call_refusal(const char* call_name) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return "it is not called by Qore code";
    }
    // the innermost frame is the call's own builtin frame, whose Program is that of the code that made the call (the
    // Program of a call reference's caller, not of the reference): a missing or other frame fails closed
    const QoreStackLocation* own = td->current_stack_location.load(std::memory_order_relaxed);
    if (!own || own->getCallType() != CT_BUILTIN || own->getCallName() != call_name) {
        return "it is not called directly by Qore code";
    }
    // the code that made the call: Qore code, not another builtin (call_static_method(), call_function(), a call
    // reference to a builtin), whose caller is not the code that runs in the frame below
    if (!qore_frame_called_by_code(own->getNext())) {
        return "it is not called directly by Qore code";
    }
    // the Program of the calling code and the Program running on the thread, restricted by a manager that refuses
    // uncontrolled APIs or by their flag (a Program that sandboxed code created; see qore_program_is_restricted());
    // sandboxed callers further up the stack do not count (qore#6737), nor does a trusted (governed) sandbox
    // (qore#7737)
    // (code compiled in another Program than the one it runs in is that Program's code, qore#7202)
    if (qore_program_is_restricted(own->getProgram()) || qore_program_is_restricted(td->current_pgm)
            || qore_program_is_restricted(qore_foreign_calling_code_program()) || qore_calling_class_is_restricted()) {
        return "a restricting sandbox governs the calling code";
    }
    // the calling code must be allowed to control threads: judged by the options of its own Program, as a call
    // reference that host code created runs the builtin with the options of the reference's Program
    if (own->getProgram() && runtime_get_effective_parse_options_for(own->getProgram())
            .hasAny(QoreParseOptions(PO_NO_THREAD_CONTROL))) {
        return "the calling code may not control threads";
    }
    return nullptr;
}

//! Returns the frame of the builtin call that runs on the thread of \a td, or nullptr
/** The innermost frame of the thread is the frame of a builtin call while the builtin's C++ code runs, and its Program
    is the Program of the code that made the call (CodeEvaluationHelper::initImpl()).  nullptr if the innermost frame
    is another one (a frame that the builtin pushed itself, the frame of Qore code, or none: a thread entry), which
    the callers take as an unknown caller
*/
static const QoreStackLocation* qore_innermost_builtin_frame(ThreadData* td) {
    assert(td);
    const QoreStackLocation* own = td->current_stack_location.load(std::memory_order_relaxed);
    return (own && own->getCallType() == CT_BUILTIN) ? own : nullptr;
}

//! Returns true if \a pred is true for a Program that takes part in the builtin call whose frame is the innermost one
//! on the thread of \a td, or if the code that made the call is not known; defined below
static bool qore_builtin_call_has_program(ThreadData* td, bool (*pred)(const QoreProgram*));

//! Returns true if \a pgm is sandboxed (for qore_builtin_call_has_program())
static bool qore_builtin_call_program_is_sandboxed(const QoreProgram* pgm) {
    return qore_program_private::isSandboxed(pgm);
}

bool qore_builtin_caller_is_sandboxed() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the Programs of the code that made the call: of the builtin's own frame and of the builtins that called it, and
    // of the code that called them (a builtin that another builtin called in another Program, through
    // Program::callFunction() or call_function() through it, records that Program in its frame, which is not the code
    // that made the call, qore#7907), and the Program that compiled foreign calling code (qore#7202); fails closed if
    // the code that made the call is not known
    return qore_builtin_call_has_program(td, qore_builtin_call_program_is_sandboxed)
        || qore_program_private::isSandboxed(td->current_pgm);
}

bool qore_builtin_caller_is_restricted() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // as qore_builtin_caller_is_sandboxed(), where only a restricted Program counts (qore#7737), and the class of the
    // calling code, as for qore_caller_is_restricted()
    return qore_builtin_call_has_program(td, qore_program_is_restricted) || qore_program_is_restricted(td->current_pgm)
        || qore_calling_class_is_restricted();
}

bool qore_builtin_call_has_restricted_program() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    return qore_builtin_call_has_program(td, qore_program_is_restricted);
}

QoreProgram* qore_builtin_caller_program() {
    // the Program of the code that made the call, by the rule of the call-site API (qore#7028, qore#7907); nullptr if
    // it is not established so
    return qore_get_builtin_call_site_program();
}

//! Collects the managers that \a sm is made of: its members if it is a composition, otherwise itself
/** @throw std::bad_alloc
*/
static void qore_collect_sandbox_leaves(const QoreSandboxManager* sm, std::vector<const QoreSandboxManager*>& leaves) {
    if (!sm) {
        return;
    }
    if (const auto* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            leaves.push_back(member);
        }
        return;
    }
    leaves.push_back(sm);
}

//! Returns true if the sandbox provenance \a ctx records a sandbox or restrictions that do not govern \a pgm
/** A manager that \a ctx records must be one that governs \a pgm (its own manager or the sandbox of the code that
    created it, or one of their members), restrictions require a restricted Program, and the record of sandboxed code
    without a manager a sandboxed Program; fails closed (true) if the managers cannot be compared for lack of memory.

    The Program of a library module is not judged by the code that it serves: what its code creates for a sandboxed
    caller (a closure, a call reference, a thread) is the module's code, as a builtin that the module's code calls
    reports the module's Program
*/
static bool qore_provenance_exceeds_program(const QoreSandboxContext& ctx, QoreProgram* pgm) {
    if (pgm && qore_program_is_library_module(pgm)) {
        return false;
    }
    const QoreSandboxManager* recorded[] = {ctx.manager, ctx.policy_manager, ctx.provenance_manager,
        ctx.provenance_policy_manager};
    bool any_manager = false;
    for (const QoreSandboxManager* sm : recorded) {
        if (sm) {
            any_manager = true;
            break;
        }
    }
    bool restricted = ctx.restricted || static_cast<bool>(ctx.origin_restrictions);
    if (!any_manager && !restricted && !ctx.origin_sandboxed && !ctx.capturer_sandboxed) {
        return false;
    }
    if (!pgm || !qore_program_private::isSandboxed(pgm)) {
        return true;
    }
    if (restricted && !qore_program_is_restricted(pgm)) {
        return true;
    }
    if (!any_manager) {
        return false;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    QoreSandboxManager* held[4] = {};
    pp->getSandboxManagerRefs(held[0], held[1]);
    pp->getSandboxManagerRefs(held[2], held[3], true);
    bool rv = true;
    try {
        std::vector<const QoreSandboxManager*> governing;
        for (const QoreSandboxManager* sm : held) {
            qore_collect_sandbox_leaves(sm, governing);
        }
        std::vector<const QoreSandboxManager*> leaves;
        for (const QoreSandboxManager* sm : recorded) {
            qore_collect_sandbox_leaves(sm, leaves);
        }
        rv = false;
        for (const QoreSandboxManager* sm : leaves) {
            if (std::find(governing.begin(), governing.end(), sm) == governing.end()) {
                rv = true;
                break;
            }
        }
    } catch (std::bad_alloc&) {
        rv = true;
    }
    for (QoreSandboxManager* sm : held) {
        if (sm) {
            sm->deref(nullptr);
        }
    }
    return rv;
}

//! Returns true if a frame whose frame below is \a caller_frame was entered by the call of a call reference or
//! closure whose sandbox provenance does not govern \a pgm, the Program that the frame records (qore#7028)
/** A call reference or closure records the Program that its call enters, which is not always the Program of the code
    that made it (Program::getCallReference() and a closure that an expression of another Program creates record that
    Program): it also records the sandbox of the code that made it, and a Program that that sandbox does not govern is
    not the code that made the call
*/
/** A record does not judge a builtin call that reports the Program that the code that made the recorded call runs
    in, when the call enters another Program: the code of a call of user code (and its default argument values) runs
    with the Program that the call enters, whose builtin calls record it, so such a builtin call is not the call's but
    an argument expression's, which the calling code evaluates (inside the call in some execution modes and paths,
    before it in others) and which is that code's call.  A call of a builtin (a reference to a builtin method or static
    method), whose own frame records the calling code's Program, is recorded as entering the calling code's Program,
    so its frame is always judged; so is every builtin call of a call that enters the calling code's own Program, where
    an argument cannot be told from a default argument value of the code of the call (which fails closed).  So a record
    never lets a builtin call report a Program other than the Program that the code that made the recorded call runs
    in.

    @param pgm the Program that the builtin call reports
*/
static bool qore_called_provenance_exceeds_program(const ThreadData* td, const QoreStackLocation* caller_frame,
        QoreProgram* pgm) {
    for (auto i = td->call_site_records.rbegin(), e = td->call_site_records.rend(); i != e; ++i) {
        if (i->caller_frame != caller_frame || (pgm == i->caller_pgm && i->entered != i->caller_pgm)) {
            continue;
        }
        if (qore_provenance_exceeds_program(*i->ctx, pgm)) {
            return true;
        }
    }
    return false;
}

//! Returns true if a record of a call of a call reference or closure with provenance judges a frame of the call of
//! the builtin of frame \a own that reports \a pgm (qore#8025)
/** The frames that qore_get_builtin_call_site_program() judges: the builtin's, those of the builtins below it, and the
    frame of the Qore code below them; for code that runs in another Program than the one that compiled it, whose
    frames record the Program that it runs in
*/
static bool qore_called_provenance_exceeds_program_walk(const ThreadData* td, const QoreStackLocation* own,
        QoreProgram* pgm) {
    const QoreStackLocation* caller = own->getNext();
    if (qore_called_provenance_exceeds_program(td, caller, pgm)) {
        return true;
    }
    for (; caller && caller->getCallType() == CT_BUILTIN; caller = caller->getNext()) {
        if (qore_called_provenance_exceeds_program(td, caller->getNext(), pgm)) {
            return true;
        }
    }
    return caller && caller->getCallType() == CT_USER
        && qore_called_provenance_exceeds_program(td, caller->getNext(), pgm);
}

QoreProgram* qore_get_builtin_call_site_program() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    // fails closed without the builtin's own frame
    const QoreStackLocation* own = qore_innermost_builtin_frame(td);
    if (!own) {
        return nullptr;
    }
    // code compiled in another Program than the one that it runs in is the code of the Program that compiled it
    // (qore#7202); the frame records the Program that it runs in.  The calls of call references and closures with
    // provenance that entered the frames of the call judge it as well: a variant of a method that a subclass of
    // another Program inherited runs as such code, for the call of the subclass's method (qore#8025)
    if (const QoreProgram* code_pgm = qore_foreign_calling_code_program()) {
        if (td->call_site_lost) {
            return nullptr;
        }
        QoreProgram* cpgm = const_cast<QoreProgram*>(code_pgm);
        if (!td->call_site_records.empty() && qore_called_provenance_exceeds_program_walk(td, own, cpgm)) {
            return nullptr;
        }
        return cpgm;
    }
    // the Program of the code that made the call, which the frame records (a function, closure or method body runs with
    // its own Program as the Program context of the calls that it makes, qore#7394), if the builtin was called by
    // Qore code, directly or through builtins that that code called (call_function() with a name), which record the
    // same Program: a builtin that changed the Program context of the calls that it makes (Program::callFunction() of
    // another Program) records that Program in the frames below it, which is not the code that made the call, and fails
    // closed (qore#7028)
    QoreProgram* pgm = own->getProgram();
    const QoreStackLocation* caller = own->getNext();
    // a frame entered by the call of a call reference or closure whose sandbox provenance does not govern the Program
    // that the frame records fails closed as well, for each builtin frame and the frame of the calling code: the
    // Program of the reference or closure is not the code that made it (qore#7028)
    if (td->call_site_lost) {
        return nullptr;
    }
    bool records = !td->call_site_records.empty();
    if (records && qore_called_provenance_exceeds_program(td, caller, pgm)) {
        return nullptr;
    }
    for (; caller && caller->getCallType() == CT_BUILTIN; caller = caller->getNext()) {
        if (caller->getProgram() != pgm) {
            return nullptr;
        }
        if (records && qore_called_provenance_exceeds_program(td, caller->getNext(), pgm)) {
            return nullptr;
        }
    }
    if (records && caller && caller->getCallType() == CT_USER
            && qore_called_provenance_exceeds_program(td, caller->getNext(), pgm)) {
        return nullptr;
    }
    // the frame of the expression of a background operator is the first frame of its thread: a builtin that the
    // expression calls has no caller frame of Qore code, and is the code of the Program that the expression runs in,
    // unless the sandbox that the thread inherited from the code that started it does not govern that Program (a
    // background expression of a closure that sandboxed code made in another Program)
    if (caller && caller == td->bg_expr_frame) {
        if (caller->getProgram() != pgm) {
            return nullptr;
        }
        const QoreSandboxContext* start = td->thread_start_sandbox_context;
        return (start && qore_provenance_exceeds_program(*start, pgm)) ? nullptr : pgm;
    }
    return qore_frame_called_by_code(caller) ? pgm : nullptr;
}

//! Returns true if the frame \a f ends a run of builtin frames as the frame of the code that made the call: the
//! frame of user code, the frame of the expression of a background operator, or none (the first call of a thread)
static bool qore_builtin_run_ends_in_code(const ThreadData* td, const QoreStackLocation* f) {
    return !f || f == td->bg_expr_frame || f->getCallType() == CT_USER;
}

//! Returns true if \a pred is true for a Program that takes part in the builtin call whose frame is the innermost one
//! on the thread of \a td, or if the code that made the call is not known (qore#7907)
/** The Programs that take part in the call: the Program that each frame of the run of builtin frames from the
    builtin's own frame records (a builtin that another builtin called in another Program, through
    Program::callFunction() or call_function() through it, records that Program; the outermost builtin frame of the
    run records the Program of the code that called the run), the Program of the expression of a background operator
    that called the run, and the Program that compiled foreign calling code (qore#7202).  Each of them counts, so the
    code that made the call counts in any case; the frame of the user code that called the run records the Program of
    the code that called it, which does not count (qore#6737).

    Fails closed (true) as qore_get_builtin_call_site_program() does: without the builtin's own frame, when the call
    site is lost, when the sandbox provenance of a call reference or closure that a frame of the run or of the calling
    code entered does not govern a Program of the call, when the background thread inherited a sandbox from the code
    that started it that does not govern one, and when the run ends in a frame of another type (qore#7028)
*/
static bool qore_builtin_call_has_program(ThreadData* td, bool (*pred)(const QoreProgram*)) {
    assert(td);
    const QoreStackLocation* own = qore_innermost_builtin_frame(td);
    if (!own || td->call_site_lost) {
        return true;
    }
    if (pred(qore_foreign_calling_code_program())) {
        return true;
    }
    // the run of builtin frames, and the frame that called it
    const QoreStackLocation* end = own;
    while (true) {
        if (pred(end->getProgram())) {
            return true;
        }
        const QoreStackLocation* next = end->getNext();
        if (!next || next->getCallType() != CT_BUILTIN || next == td->bg_expr_frame) {
            break;
        }
        end = next;
    }
    // the frame of the code that called the run: the outermost builtin frame of the run records the Program of that
    // code; the
    // frame of user code records the Program of the code that called it, which does not count (qore#6737)
    const QoreStackLocation* code = end->getNext();
    if (!qore_builtin_run_ends_in_code(td, code)) {
        return true;
    }
    bool bg = code && code == td->bg_expr_frame;
    // the frame of the expression of a background operator records the Program that the expression runs in
    if (bg && pred(code->getProgram())) {
        return true;
    }
    const QoreStackLocation* pgm_stop = bg ? code->getNext() : code;
    // the provenance of the call references and closures that the frames of the run and of the calling code entered,
    // for every Program of the call
    if (!td->call_site_records.empty()) {
        const QoreStackLocation* stop = code ? code->getNext() : nullptr;
        // (the Program of the builtin's own frame once for the frames that record it, as most frames of a run do)
        for (const QoreStackLocation* p = own; p != pgm_stop; p = p->getNext()) {
            if (p != own && p->getProgram() == own->getProgram()) {
                continue;
            }
            for (const QoreStackLocation* c = own; c != stop; c = c->getNext()) {
                if (qore_called_provenance_exceeds_program(td, c->getNext(), p->getProgram())) {
                    return true;
                }
            }
        }
    }
    // and the sandbox that a background thread inherited from the code that started it
    if (bg) {
        if (const QoreSandboxContext* start = td->thread_start_sandbox_context) {
            for (const QoreStackLocation* p = own; p != pgm_stop; p = p->getNext()) {
                if (qore_provenance_exceeds_program(*start, p->getProgram())) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool qore_caller_of_builtin_caller_is_library_code() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the frame of the builtin, which records the Program of the code that calls it: the method that checks, which
    // must be library code itself
    const QoreStackLocation* own = qore_innermost_builtin_frame(td);
    if (!own) {
        return false;
    }
    const QoreProgram* method_pgm = own->getProgram();
    if (!qore_program_is_library_module(method_pgm)) {
        return false;
    }
    // the call of the method, whose frame records the Program of its call site: the code that called the method, which
    // must be the user code of a library module's Program (a builtin that calls the method, such as
    // call_object_method(), records the Program of the code that called it, so it is the borrower's when the
    // borrower called it)
    const QoreStackLocation* method_call = own->getNext();
    if (!method_call || method_call->getCallType() != CT_USER
        || !qore_program_is_library_module(method_call->getProgram())) {
        return false;
    }
    // not code that restricted code created and that runs here, nor a class that restricted code declared
    // (qore#7202): such code is restricted wherever its code runs
    if (qore_foreign_calling_code_program() || qore_calling_class_is_restricted()) {
        return false;
    }
    return true;
}

bool qore_innermost_frame_is_builtin() {
    ThreadData* td = thread_data.get();
    return td && qore_innermost_builtin_frame(td);
}

void qore_thread_program_stack(std::vector<QoreProgram*>& pgms) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    auto add = [&pgms] (QoreProgram* pgm) {
        if (pgm && std::find(pgms.begin(), pgms.end(), pgm) == pgms.end()) {
            pgms.push_back(pgm);
        }
    };
    add(td->current_pgm);
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        add(ch->getOldProgram());
    }
}

bool qore_caller_in_untrusted_module_init() {
    ThreadData* td = thread_data.get();
    if (!td || td->module_init_barriers.empty()) {
        return false;
    }
    const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    return !mib.lift && mib.loader_untrusted;
}

//! returns true if a parse or module load in another Program hid a caller with functional-domain restrictions
//! (QoreCallerSandboxHelper), not one that called library code whose initialization runs now (qore#7860)
/** The barrier rule of qore_caller_program_creation_restrictions() and of the walk of the sandbox of the calling code;
    the record holds every restriction if the caller could not be resolved (fails closed)
*/
static bool qore_hidden_caller_is_restricted(const ThreadData* td) {
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    for (const QoreCallerSandboxHelper* h = td->restricted_caller; h; h = h->getPreviousRestricted()) {
        if (mib && h->getBarrierDepth() < td->module_init_barriers.size()) {
            return false;
        }
        if (h->getCallerRestrictions()) {
            return true;
        }
    }
    return false;
}

bool qore_caller_is_untrusted() {
    // the in-module domain only marks the Programs of modules
    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return false;
    }
    if (!!(td->runtime_po_state.po & restricting)) {
        return true;
    }
    // restricted code that a parse or module load in another Program hid (qore#7860)
    if (qore_hidden_caller_is_restricted(td)) {
        return true;
    }
    // library code that code that is not trusted loaded, while it is initialized
    if (!td->module_init_barriers.empty()) {
        const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
        if (!mib.lift && mib.loader_untrusted) {
            return true;
        }
    }
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::All);
    return static_cast<bool>(governing);
}

static int qore_caller_program_creation_restrictions_intern(QoreParseOptions& restrictions, bool& lock,
        bool loader_decision, bool lock_state = true, QoreProgramCreationExemptionList* exempt = nullptr,
        bool module_code = false, QoreParseOptions* full = nullptr, QoreParseOptions* positive = nullptr);

bool qore_caller_is_untrusted_module_loader() {
    // code with functional-domain restrictions on the call stack, also below module or library code that loads a
    // module for it, and a caller that a parse or module load in another Program hid: the walk of the creation of a
    // Program, which the Program of the module takes, without the load's own target (qore#7860); fails closed
    {
        QoreParseOptions restrictions;
        bool lock;
        if (qore_caller_program_creation_restrictions_intern(restrictions, lock, true) || restrictions) {
            return true;
        }
    }
    // any sandbox manager, also a trusted (governed) one: choosing or replacing a module for later users is a
    // process-wide registration (qore#7745); fails closed
    return qore_caller_is_untrusted();
}

bool qore_switch_target_is_untrusted_module_loader() {
    ThreadData* td = thread_data.get();
    // only the target that the walk of the module loader's decisions leaves out (see
    // qore_caller_program_creation_restrictions_intern())
    if (!td || !td->switch_helper || !td->switch_helper->isSwitchTarget(td->current_pgm, td->current_pgm_ctx)) {
        return false;
    }
    // the walk with the target counted, as for the restrictions that the Program of a module takes; fails closed
    QoreParseOptions restrictions;
    bool lock;
    return qore_caller_program_creation_restrictions_intern(restrictions, lock, false) || restrictions;
}

bool qore_caller_or_switch_target_is_untrusted_module_loader() {
    return qore_caller_is_untrusted_module_loader() || qore_switch_target_is_untrusted_module_loader();
}

bool qore_caller_is_restricted_or_untrusted() {
    // the in-module domain only marks the Programs of modules
    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return false;
    }
    if (!!(td->runtime_po_state.po & restricting)) {
        return true;
    }
    // restricted code that a parse or module load in another Program hid (qore#7860)
    if (qore_hidden_caller_is_restricted(td)) {
        return true;
    }
    // library code that restricted code loaded, while it is initialized; library code that code that a trusted
    // (governed) sandbox governs loaded is governed by that sandbox, but not restricted (qore#7737): the code entered
    // since the barrier (a restricted Program, or a callback that restricted code created) is then looked at below,
    // where the walk stops at the barrier
    if (!td->module_init_barriers.empty()) {
        const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
        if (!mib.lift && mib.loader_untrusted && mib.loader_restricted) {
            return true;
        }
    }
    // the code that qore_caller_is_untrusted() looks at, where only a restricting sandbox counts (fails closed), and
    // a Program sandboxed without a manager (see qore_caller_is_restricted())
    return !qore_thread_sandbox_allows_uncontrolled_apis(false) || qore_caller_is_restricted();
}

void qore_caller_sandbox_refs(QoreSandboxManager*& sm, QoreSandboxManager*& policy_sm) {
    sm = nullptr;
    policy_sm = nullptr;
    ReferenceHolder<QoreSandboxManager> all(qore_caller_sandbox_ref(), nullptr);
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    // library code that code that is not trusted loaded, while it is initialized: that code's sandbox, as for all
    // purposes (see qore_caller_sandbox_ref())
    if (!td->module_init_barriers.empty()) {
        const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
        if (!mib.lift && mib.loader_untrusted) {
            if (mib.loader_manager) {
                mib.loader_manager->ref();
            }
            policy_sm = mib.loader_manager;
            sm = all.release();
            return;
        }
    }
    // fails closed (issue #6942): the Program of code that a policy governs whose policy cannot be resolved gets a
    // creator policy that denies every access
    policy_sm = qore_sandbox_policy_fail_closed(find_thread_base_policy_ref());
    sm = all.release();
}

QoreSandboxManager* qore_caller_sandbox_ref() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    // library code that code that is not trusted loaded, while it is initialized, has the sandbox of that code
    if (!td->module_init_barriers.empty()) {
        const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
        if (!mib.lift && mib.loader_untrusted) {
            if (mib.loader_manager) {
                mib.loader_manager->ref();
            }
            return mib.loader_manager;
        }
    }
    return find_thread_sandbox_manager_ref_intern();
}

//! returns true if the code of \a pgm is untrusted: \a pgm is sandboxed or has restrictions
bool qore_program_code_is_untrusted(const QoreProgram* pgm) {
    if (!pgm) {
        return false;
    }
    if (qore_program_is_sandboxed(pgm)) {
        return true;
    }
    // the in-module domain only marks the Programs of modules
    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    return !!(qore_program_private::getParseOptions(*pgm) & restricting);
}

const QoreProgram* qore_foreign_calling_code_program() {
    ThreadData* td = thread_data.get();
    if (!td || !td->runtime_po_state.code_pgm) {
        return nullptr;
    }
    // only while the code itself is current: module code that it calls is the module's, which answers for itself in
    // these tests (the caller walk still counts the code through it, see qore_foreign_code_counts()); and the
    // initialization of library module code is not a call by the code that loads it
    if (qore_program_is_module_inline(td->current_pgm)) {
        return nullptr;
    }
    return (td->module_init_barriers.empty() || td->module_init_barriers.back().lift)
        ? td->runtime_po_state.code_pgm : nullptr;
}

bool qore_program_code_is_restricted_or_untrusted(const QoreProgram* pgm) {
    if (!pgm) {
        return false;
    }
    if (qore_program_is_restricted(pgm)) {
        return true;
    }
    // the in-module domain only marks the Programs of modules
    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    return !!(pgm->getParseOptions() & restricting);
}

bool qore_calling_code_is_untrusted() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // code compiled in another Program than the one it runs in is that Program's code (qore#7202)
    if (const QoreProgram* code_pgm = qore_foreign_calling_code_program()) {
        if (qore_program_code_is_untrusted(code_pgm)) {
            return true;
        }
    }
    return td->current_pgm && qore_program_code_is_untrusted(td->current_pgm);
}

#ifdef DEBUG
//! the number of sandbox resolutions in qore_caller_sandbox_state() that fail as if no memory could be allocated
static std::atomic<int> dbg_fail_sandbox_resolutions{0};

void qore_dbg_fail_next_sandbox_resolutions(int count) {
    dbg_fail_sandbox_resolutions.store(count > 0 ? count : 0);
}

//! Returns true if a sandbox resolution must fail (debug builds, for tests)
static bool qore_dbg_fail_sandbox_resolution() {
    int count = dbg_fail_sandbox_resolutions.load();
    while (count > 0) {
        if (dbg_fail_sandbox_resolutions.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}
#endif

bool qore_calling_code_is_sandboxed() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // code compiled in another Program than the one it runs in is that Program's code (qore#7202)
    return qore_program_is_sandboxed(qore_foreign_calling_code_program())
        || (td->current_pgm && qore_program_is_sandboxed(td->current_pgm));
}

//! qore_caller_sandbox_state() and qore_caller_restricted_state(), also giving the ID of the sandboxed Program found
//! (see qore_caller_is_sandboxed())
/** @param restricted_only if true, only restricted code counts (qore#7737): a Program that qore_program_is_restricted()
    reports restricted, a hidden sandboxed caller that was restricted, and a governing sandbox that refuses uncontrolled
    APIs (for a composition: any member that refuses them); the walk is the same, so that both classifications see
    the same code
    @param skip_frame a provenance frame that does not count (the frame that the call of a builtin method of
    Serializable applied for the object that it serializes; qore#7146)
*/
static int qore_caller_sandbox_state_intern(qore_program_id_t* pgm_id, bool restricted_only,
        const QoreSandboxProvenanceHelper* skip_frame = nullptr) {
    // the ID is 0 unless a sandboxed (or restricted) Program is found
    if (pgm_id) {
        *pgm_id = 0;
    }
    // no sandbox manager has been created and no Program has been marked sandboxed in the process (qore#7374): every
    // result below that is not 0 needs one of them (a sandboxed Program, a governing manager, or a record or mark
    // that code that was sandboxed then made), so the code is trusted, as the walk would find; the flag is read with
    // acquire ordering, so a thread that runs sandboxed code, which found its Program or manager after the flag was
    // set, finds it set (see design/sandbox-trusted-fast-path.md)
    if (!qore_sandbox_seen()) {
#ifdef DEBUG
        // a forced resolution failure (qore_dbg_fail_next_sandbox_resolutions()) is made by the walk only
        if (qore_dbg_sandbox_fast_path_allowed() && dbg_fail_sandbox_resolutions.load() <= 0) {
            qore_dbg_sandbox_fast_path_taken();
            return 0;
        }
#else
        return 0;
#endif
    }
#ifdef DEBUG
    qore_dbg_sandbox_full_check_taken();
#endif
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return 0;
    }
    // the ID of the sandboxed Program found, for the mark of the reports of the exceptions of its code (qore#7139)
    auto found = [pgm_id] (const QoreProgram* pgm) -> bool {
        if (pgm_id) {
            *pgm_id = pgm ? pgm->getProgramId() : 0;
        }
        return true;
    };
    // under a module initialization barrier, the code that loads library code does not create what the
    // initialization of the library code creates (see QoreModuleInitSandboxBarrierHelper); under a lift it does
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    // a sandboxed caller that a parse or module load in another Program hid from the walk below; not one that called
    // library code whose initialization runs now (see QoreCallerSandboxHelper); one that was not restricted when the
    // parse or load started does not end the walk for restricted code: the sandbox that governed it is applied as
    // provenance and found below
    if (td->sandboxed_caller && (!mib || td->sandboxed_caller->getBarrierDepth() >= td->module_init_barriers.size())
            && (!restricted_only || td->sandboxed_caller->isRestricted())) {
        if (pgm_id) {
            *pgm_id = td->sandboxed_caller->getSandboxedProgramId();
        }
        return 1;
    }
    // the Program test: 1 if sandboxed, or for restricted code, sandboxed and restricted; -1 if it cannot be told for
    // lack of memory (each caller fails closed in its own direction); the flag is checked first, as it is cheap and
    // every restricted Program is sandboxed
    auto counts = [restricted_only] (const QoreProgram* pgm) -> int {
        if (!qore_program_is_sandboxed(pgm)) {
            return 0;
        }
        // a sandboxed Program: the fast path above, which answers that the code is trusted while the flag is not
        // set, was not taken (qore#7374)
        QORE_ASSERT_SANDBOX_SEEN("caller classification found a sandboxed Program");
        return restricted_only ? qore_program_restricted_state(pgm) : 1;
    };
    // the result for a Program found: its ID, or -1 (and no ID) if it cannot be told
    auto found_state = [&found, pgm_id] (const QoreProgram* pgm, int state) -> int {
        if (state < 0) {
            if (pgm_id) {
                *pgm_id = 0;
            }
            return -1;
        }
        found(pgm);
        return 1;
    };
    // code compiled in a sandboxed (for restricted code: restricted) Program that runs in another Program is that
    // Program's code (qore#7202, qore#7737)
    if (!mib) {
        if (int state = counts(td->runtime_po_state.code_pgm)) {
            return found_state(td->runtime_po_state.code_pgm, state);
        }
    }
    // and so is the code that such code called, which runs while the code is on the stack below it; under a module
    // initialization barrier, only such code entered under it
    if (restricted_only) {
        // an allocation failure gives the unknown state, so that each caller fails closed in its own direction (see
        // qore_caller_creates_shared_objects())
        const QoreProgram* entry;
        if (int state = qore_restricted_foreign_entry_state(td, mib ? mib->foreign_entries : 0, entry)) {
            return found_state(entry, state);
        }
    } else if (const QoreProgram* entry = qore_sandboxed_foreign_entry(td, mib ? mib->foreign_entries : 0)) {
        return found(entry);
    }
    // the code of a sandboxed Program that has no manager of its own (one that sandboxed code created) is sandboxed
    // also where no sandbox governs it, and so is the code that it calls: the Programs on the thread's call stack
    // are walked as in find_thread_sandbox_stack_ref_intern()
    if (!mib || mib->build || td->current_pgm_ctx != mib->ctx || td->current_pgm != mib->pgm) {
        if (int state = counts(td->current_pgm)) {
            return found_state(td->current_pgm, state);
        }
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx)) {
            break;
        }
        if (int state = counts(ch->getOldProgram())) {
            return found_state(ch->getOldProgram(), state);
        }
    }
    if (!mib && td->current_pgm != td->call_program_context) {
        if (int state = counts(td->call_program_context)) {
            return found_state(td->call_program_context, state);
        }
    }
    // a sandbox that governs the thread: through the Programs on the call stack, the provenance of the code that
    // runs and the sandbox inherited by the thread, as for interrupts and resource limits
    try {
#ifdef DEBUG
        if (qore_dbg_fail_sandbox_resolution()) {
            throw std::bad_alloc();
        }
#endif
        qore_program_id_t sm_pgm_id = 0;
        ReferenceHolder<QoreSandboxManager> sm(find_thread_sandbox_manager_ref_intern(pgm_id ? &sm_pgm_id : nullptr,
            false, skip_frame), nullptr);
        // a composition trusts its code only if every member does (QoreSandboxManager::trustsUncontrolledApis())
        if (!sm || (restricted_only && sm->trustsUncontrolledApis())) {
            // the walk above ends at the first Program whose own manager governs alone, so a trusting one hides the
            // sandbox that the thread carries for the code that started it or whose operation it continues: a
            // restricting one makes the code restricted, whatever trusted Program it runs in (qore#7730).  Not the
            // contexts that the thread had when a module initialization barrier (or a trusted build) was set.  A
            // context or a provenance frame that restricted code, or code acting for it, captured is restricted as well,
            // also when it records only a trusted manager (QoreSandboxContext::restricted; qore#7737)
            if (restricted_only) {
                for (const QoreSandboxContext* ctx : {td->sandbox_context, td->inherited_sandbox_context}) {
                    if (!ctx || (mib && (ctx == mib->sandbox_context || ctx == mib->inherited_sandbox_context))) {
                        continue;
                    }
                    if (ctx->restricted || (ctx->manager && !ctx->manager->trustsUncontrolledApis())) {
                        if (pgm_id) {
                            *pgm_id = ctx->pgm_id;
                        }
                        return 1;
                    }
                }
                for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
                    // the provenance of the code that loads a module is not that of the module's initialization
                    if (mib && frame == mib->provenance) {
                        break;
                    }
                    // the frame that the call of a builtin method of Serializable applied for its object (qore#7146)
                    if (frame == skip_frame) {
                        continue;
                    }
                    if (frame->getContext()->restricted) {
                        if (pgm_id) {
                            *pgm_id = frame->getContext()->pgm_id;
                        }
                        return 1;
                    }
                }
            }
            // the code that runs is the code of a class that restricted code declared (qore#7737): it is restricted
            // wherever it runs, also where no restricted Program is on the stack (code that restricted code committed
            // into a Program that a trusted sandbox governs, called by trusted code); looked at last, so that the
            // restricted Program found above gives its ID
            return restricted_only && qore_calling_class_is_restricted() ? 1 : 0;
        }
        if (pgm_id) {
            *pgm_id = sm_pgm_id;
        }
        return 1;
    } catch (std::bad_alloc&) {
        // the sandbox cannot be resolved: each caller fails closed in its own direction
        if (pgm_id) {
            *pgm_id = 0;
        }
        return -1;
    }
}

int qore_caller_sandbox_state() {
    return qore_caller_sandbox_state_intern(nullptr, false);
}

int qore_caller_restricted_state(qore_program_id_t* pgm_id) {
    return qore_caller_sandbox_state_intern(pgm_id, true);
}

bool qore_caller_is_restricted(qore_program_id_t* pgm_id) {
    // fails closed: code whose governing sandbox cannot be resolved is restricted
    return qore_caller_sandbox_state_intern(pgm_id, true) != 0;
}

bool qore_calling_code_is_restricted() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the calling Program, and the class of the calling code, as for qore_caller_is_restricted() (qore#7737); code
    // compiled in another Program than the one it runs in is that Program's code (qore#7202)
    return qore_program_is_restricted(qore_foreign_calling_code_program())
        || (td->current_pgm && qore_program_is_restricted(td->current_pgm)) || qore_calling_class_is_restricted();
}

bool qore_caller_has_restricted_code() {
    // the full restricted classification (qore#7737): restricted Programs on the stack and a restricted caller that a
    // parse or module load hid, and also a restricting sandbox that governs the code, the contexts of a thread, task or
    // continued operation and the provenance of callbacks and objects that restricted code (or code acting for it)
    // captured, and the class of restricted code that runs; it decides the marks of the Programs that such code creates
    // or commits code in and of the classes that it declares, which must not depend on the path that it took; fails
    // closed
    return qore_caller_is_restricted();
}

bool qore_caller_is_sandboxed(qore_program_id_t* pgm_id) {
    // fails closed: code whose governing sandbox cannot be resolved is not trusted
    return qore_caller_sandbox_state_intern(pgm_id, false) != 0;
}

QoreThreadProgramMarker qore_thread_program_marker() {
    QoreThreadProgramMarker marker;
    ThreadData* td = thread_data.get();
    if (td) {
        marker.ctx = td->current_pgm_ctx;
        marker.sandboxed_caller = td->sandboxed_caller;
        marker.foreign_entries = td->foreign_code_entries.size();
        marker.code_pgm = td->runtime_po_state.code_pgm;
        marker.sandbox_context = td->sandbox_context;
        marker.inherited_sandbox_context = td->inherited_sandbox_context;
        marker.class_frames = td->scope_class_frames.size();
    }
    return marker;
}

int qore_thread_push_foreign_code_entry(const QoreProgram* code_pgm, ExceptionSink* xsink) {
    assert(code_pgm);
    ThreadData* td = thread_data.get();
    if (!td) {
        return 0;
    }
    try {
        // both or neither: the record of the switch is pushed first and removed again if the entry cannot be pushed
        td->foreign_code_entry_switches.push_back({td->current_pgm_ctx, td->programContextSaveCount()});
        try {
            td->foreign_code_entries.push_back(code_pgm);
        } catch (std::bad_alloc&) {
            td->foreign_code_entry_switches.pop_back();
            throw;
        }
    } catch (std::bad_alloc&) {
        // fails closed: the code does not run
        if (xsink) {
            xsink->outOfMemory();
        }
        return -1;
    }
    // the code of a sandboxed Program that runs in another Program enters no Program context, so the barrier of the
    // cancellation scopes that a Program switch into it sets (ProgramThreadCountContextHelper::enterSwitched()) is set
    // here: the scopes that the code links are released when its entry is removed
    if (qore_program_is_sandboxed(code_pgm)) {
        td->foreign_code_entry_switches.back().scope_barrier = true;
        ++td->cancel_scope_call_depth;
    }
    return 0;
}

void qore_thread_pop_foreign_code_entry(const QoreProgram* code_pgm) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    std::vector<const QoreProgram*>& entries = td->foreign_code_entries;
    // the holds are released in the reverse order of their creation; the innermost entry of the Program otherwise
    for (size_t i = entries.size(); i; --i) {
        if (entries[i - 1] == code_pgm) {
            assert(i == entries.size());
            entries.erase(entries.begin() + (i - 1));
            assert(td->foreign_code_entry_switches.size() == entries.size() + 1);
            bool scope_barrier = td->foreign_code_entry_switches[i - 1].scope_barrier;
            td->foreign_code_entry_switches.erase(td->foreign_code_entry_switches.begin() + (i - 1));
            if (scope_barrier) {
                assert(td->cancel_scope_call_depth);
                --td->cancel_scope_call_depth;
                td->releaseCancelScopesAbove(td->cancel_scope_call_depth);
            }
            return;
        }
    }
    assert(false);
}

bool qore_thread_sandboxed_entered_since(const QoreThreadProgramMarker& marker) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // only restricted code counts (qore#7737): code that a trusted (governed) sandbox governs changes shared objects
    // as trusted code.  Only the Programs and the contexts entered since the marker are looked at, and the class of
    // the code that runs: a callback with the provenance of restricted code that runs in the code of the scope's own
    // Program (called inside a scope that the host or the code of a trusted sandbox opened) counts as the scope's
    // code, as it did before qore#7737 for the host's scopes (the code of a trusted library's objects that were built
    // for restricted code, and the scope's own closure when restricted code called the class)
    auto restricted = [] (const QoreProgram* pgm) -> bool {
        return qore_program_is_restricted(pgm);
    };
    // a restricted caller that a parse or module load started since hides from the walk below
    if (td->sandboxed_caller && td->sandboxed_caller != marker.sandboxed_caller
            && td->sandboxed_caller->isRestricted()) {
        return true;
    }
    if (restricted(td->current_pgm)) {
        return true;
    }
    // the code of a class that restricted code declared (qore#7737), which is restricted wherever it runs: also in the
    // Program of the scope when no restricted Program is on the stack, as after its sandbox was relaxed to trust its
    // code (see qore_calling_class_is_restricted()); the code of the scope runs in a class that is not (see
    // qore_object_private::runSharedUpdate())
    if (qore_calling_class_is_restricted()) {
        return true;
    }
    // and such code lower on the stack, in a frame entered since the marker (qore#7795): the code that it called acts
    // for it, also a trusted method of the object's own class; the frames that the thread had when the marker was
    // taken are the frames of the code that opened the scope.  Fails closed: a frame entered in an open scope could
    // not be recorded, or the marker's frames are not on the thread's stack
    if (td->scope_class_frames_lost || td->scope_class_frames.size() < marker.class_frames) {
        return true;
    }
    {
        const qore_class_private* last = nullptr;
        for (size_t i = marker.class_frames, e = td->scope_class_frames.size(); i < e; ++i) {
            const qore_class_private* cls = td->scope_class_frames[i].cls;
            // a class entered again, as in a recursion, is looked at once in a row
            if (cls == last) {
                continue;
            }
            last = cls;
            // as qore_calling_class_is_restricted(); a builtin class is not recorded
            assert(!cls->sys);
            if (cls->sandbox_ctx || cls->isRestrictedCode()) {
                return true;
            }
        }
    }
    // a context of a thread, task or continued operation that records restricted code, applied since the marker
    // (qore#7737): the code runs for restricted code; a context that the thread had when the marker was taken is the
    // context of the code that opened the scope
    auto restricted_ctx = [] (const QoreSandboxContext* ctx) -> bool {
        return ctx && (ctx->restricted || (ctx->manager && !ctx->manager->trustsUncontrolledApis()));
    };
    if ((td->sandbox_context != marker.sandbox_context && restricted_ctx(td->sandbox_context))
            || (td->inherited_sandbox_context != marker.inherited_sandbox_context
                && restricted_ctx(td->inherited_sandbox_context))) {
        return true;
    }
    // code compiled in a restricted Program that runs in another Program, entered since the marker and not left yet,
    // also while it runs other code that it called (qore#7202, qore#7737); fails closed: the marker is not on the stack
    const std::vector<const QoreProgram*>& entries = td->foreign_code_entries;
    if (entries.size() < marker.foreign_entries) {
        return true;
    }
    for (size_t i = marker.foreign_entries, e = entries.size(); i < e; ++i) {
        if (restricted(entries[i])) {
            return true;
        }
    }
    // and such code that runs now, if it is not the code that ran when the marker was taken: module code that the
    // code of the scope calls runs for it with its Program (fails closed for any other path that sets it)
    if (td->runtime_po_state.code_pgm != marker.code_pgm && restricted(td->runtime_po_state.code_pgm)) {
        return true;
    }
    // each Program context entered since the marker: the Program of each but the innermost is the Program that the
    // next one left, and the Program of the innermost is the current Program, checked above
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch != marker.ctx; ch = ch->getOldContext()) {
        // fails closed: the marker is not on the stack
        if (!ch) {
            return true;
        }
        if (ch->getOldContext() != marker.ctx && restricted(ch->getOldProgram())) {
            return true;
        }
    }
    return false;
}

QoreProgram* qore_caller_cache_program() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    // code compiled in a restricted Program that runs in another Program is that Program's code, as is the module code
    // that it calls, unless a module initialization barrier hides it (qore#7202; see qore_caller_sandbox_state()); only
    // restricted code has a cache of its own Program: code that a trusted (governed) sandbox governs uses the cache of
    // the outermost Program, as other trusted code does (qore#7737)
    if ((td->module_init_barriers.empty() || td->module_init_barriers.back().lift)
            && qore_program_is_restricted(td->runtime_po_state.code_pgm)) {
        return const_cast<QoreProgram*>(td->runtime_po_state.code_pgm);
    }
    // such code of a restricted Program that called the code that runs (qore#7202): its position among the Program
    // contexts is not known, so if one of them holds another restricted Program, the innermost of the two is not known
    // and nothing is cached (fails closed)
    const QoreProgram* foreign = qore_restricted_foreign_entry(td, 0);
    if (qore_program_is_restricted(td->current_pgm)) {
        return (!foreign || foreign == td->current_pgm) ? td->current_pgm : nullptr;
    }
    QoreProgram* outer = td->current_pgm;
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        QoreProgram* pgm = ch->getOldProgram();
        if (!pgm) {
            continue;
        }
        if (qore_program_is_restricted(pgm)) {
            return (!foreign || foreign == pgm) ? pgm : nullptr;
        }
        outer = pgm;
    }
    if (foreign) {
        return const_cast<QoreProgram*>(foreign);
    }
    // fails closed: restricted code whose restricted Program is not on the stack has no cache
    if (qore_caller_is_restricted()) {
        return nullptr;
    }
    return outer;
}

namespace {
//! the result of a step of the walk of qore_find_caller_program()
enum class CallerWalkStep {
    //! the Program is a module's Program: the walk continues to its caller
    Skip,
    //! the Program is the caller Program
    Found,
};

//! classifies a Program on the walk of qore_find_caller_program()
CallerWalkStep qore_caller_walk_step(const QoreProgram* pgm) {
    if (!pgm) {
        return CallerWalkStep::Skip;
    }
    const qore_program_private* priv = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    // the Program of a module, library code or not, serves the code that calls it, also one that a trusted build
    // loaded first, and also while the module is initialized, before it is registered and has the lifetime of a
    // module: the module manager marks the Program that it creates or takes for a module before its code runs
    // (qore#7077); any other Program's code is its own: one that module code creates (it is not a module's,
    // qore#7067) and one that a trusted build created (its code may be any code that ran in the build, so it
    // identifies no other Program; qore#6852)
    return (priv->module_lifetime.load(std::memory_order_acquire) || priv->module_program.load(std::memory_order_acquire))
        ? CallerWalkStep::Skip : CallerWalkStep::Found;
}
}

int qore_find_caller_program(QoreProgram*& pgm, qore_program_id_t& id) {
    pgm = nullptr;
    id = QORE_NO_PROGRAM_ID;
    ThreadData* td = thread_data.get();
    if (!td) {
        return -1;
    }
    auto found = [&pgm, &id](QoreProgram* p) -> int {
        pgm = p;
        id = p->getProgramId();
        return 0;
    };
    // the innermost module initialization barrier: the walk reaches it through module code only, where the caller is
    // unknown (see at_barrier below)
    const ThreadData::ModuleInitBarrier* mib = td->module_init_barriers.empty()
        ? nullptr : &td->module_init_barriers.back();
    // the walk reaches a barrier through module code only: the initialization of library code (or of a module that
    // its initialization loads), or the module code of a trusted build; the state that it creates is shared by the
    // whole process, so the code that loaded or entered it first is not its caller, which would own that state: the
    // caller is unknown (qore#7077, qore#6852)
    auto at_barrier = [&]() -> int {
        return -1;
    };
    const QoreCallerProgramScope* scope = td->caller_scope;
    // the end of the walk at a scope: the caller Program of the code that submitted the work
    auto at_scope = [&]() -> int {
        const QoreCallerProgramCapture* capture = scope->getCapture();
        if (capture->getProgramId() == QORE_NO_PROGRAM_ID) {
            return -1;
        }
        pgm = capture->getProgram();
        id = capture->getProgramId();
        return 0;
    };

    // the code that runs now, unless nothing switched since the barrier was set (its Program is the loader's)
    if (!(mib && td->current_pgm_ctx == mib->ctx && td->current_pgm == mib->pgm)) {
        switch (qore_caller_walk_step(td->current_pgm)) {
            case CallerWalkStep::Found: return found(td->current_pgm);
            case CallerWalkStep::Skip: break;
        }
    } else {
        return at_barrier();
    }

    // the Programs that the switches replaced, innermost first: those of the program context helpers, and those of
    // QoreProgramContextHelper, which switches without a helper of the chain: the ones made while a helper was
    // current replaced Programs that are more inner than the one that helper replaced
    size_t save = td->programContextSaveCount();
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ; ch = ch->getOldContext()) {
        while (save && td->programContextSave(save - 1).ctx == ch) {
            switch (qore_caller_walk_step(td->programContextSave(--save).pgm)) {
                case CallerWalkStep::Found: return found(td->programContextSave(save).pgm);
                case CallerWalkStep::Skip: break;
            }
        }
        if (scope && ch == scope->getContext()) {
            return at_scope();
        }
        if (mib && (ch == mib->ctx || (ch && ch->getOldContext() == mib->ctx))) {
            return at_barrier();
        }
        if (!ch) {
            // the start of the thread, with no caller of the code that started it
            return -1;
        }
        QoreProgram* p = ch->getOldProgram();
        switch (qore_caller_walk_step(p)) {
            case CallerWalkStep::Found: return found(p);
            case CallerWalkStep::Skip: break;
        }
    }
}

int qore_get_caller_program_id(qore_program_id_t& id) {
    QoreProgram* pgm;
    return qore_find_caller_program(pgm, id);
}

QoreProgram* qore_get_caller_program() {
    QoreProgram* pgm;
    qore_program_id_t id;
    qore_find_caller_program(pgm, id);
    return pgm;
}

QoreCallerProgramCapture::QoreCallerProgramCapture() {
    QoreProgram* p;
    if (!qore_find_caller_program(p, pgm_id) && p) {
        p->depRef();
        pgm = p;
    }
}

QoreCallerProgramCapture::~QoreCallerProgramCapture() {
    if (pgm) {
        pgm->depDeref();
    }
}

QoreCallerProgramScope::QoreCallerProgramScope(const QoreCallerProgramCapture* capture) : capture(capture) {
    if (!capture) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (td) {
        ctx = td->current_pgm_ctx;
        pch_count = td->programContextSaveCount();
        old_scope = td->caller_scope;
        td->caller_scope = this;
        active = true;
    }
}

QoreCallerProgramScope::~QoreCallerProgramScope() {
    reset();
}

void QoreCallerProgramScope::reset() {
    if (active) {
        thread_data.get()->caller_scope = old_scope;
        active = false;
    }
}

bool qore_program_is_library_module(const QoreProgram* pgm) {
    return pgm && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module;
}

//! the parse options that are functional-domain restrictions: not the positive options (PO_ALLOW_*) or PO_IN_MODULE
static QoreParseOptions qore_restricting_domain_options() {
    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(PO_IN_MODULE);
    return restricting;
}

//! returns true if the nearest code on the stack that is not a module's was compiled in another Program than the one
//! it runs in, and is not hidden from the walk of the calling code (qore#7202)
/** Such code is never the code of the Program it runs in (see QoreRuntimePoState::code_pgm): it counts as
    the code of the Program that compiled it.  Under a module initialization barrier, the code that loads the module is
    not the calling code; under a host grant, only code that runs inside the grant is, as for the restrictions of a
    sandboxed caller, except when the code itself is current (no module code is on the stack above it), as the current
    Program is never hidden by a grant
*/
static bool qore_foreign_code_counts(ThreadData* td, const ThreadData::ModuleInitBarrier* mib,
        const ThreadData::GrantSnapshot* grant) {
    const QoreRuntimePoState& st = td->runtime_po_state;
    if (!st.code_pgm || mib) {
        return false;
    }
    return !grant || st.caller_restrictions_gen != grant->caller_restrictions_gen
        || !qore_program_is_module_inline(td->current_pgm);
}

//! returns the functional-domain restrictions of the nearest code that is not a module's when it was compiled in
//! another Program than the one it runs in (see qore_foreign_code_counts()), otherwise none (qore#7202)
static QoreParseOptions qore_get_foreign_code_restrictions(ThreadData* td, const ThreadData::ModuleInitBarrier* mib,
        const ThreadData::GrantSnapshot* grant) {
    return qore_foreign_code_counts(td, mib, grant)
        ? qore_program_authored_restrictions_po(td->runtime_po_state.code_pgm) : QoreParseOptions();
}

//! returns the functional-domain restrictions of the code that calls the module code running on the thread
/** @param td the current thread's data
    @param mib a module initialization barrier that the walk stops at: the code that loads library module code does
    not call the module's initialization, or nullptr
    @param grant the snapshot of the innermost host grant (a policy barrier of SandboxManager::callWithSystemPolicy() or
    of a capability of SandboxManager::createSystemPolicyCall()), or nullptr: the walk stops at \a grant_ctx, the
    program context that was current when its barrier was pushed, as the code below it established the grant, and the
    sources that are not on the call stack count only if they were set inside it (qore#6844)
    @param grant_ctx see \a grant
*/
static QoreParseOptions qore_get_caller_domain_restrictions(ThreadData* td,
        const ThreadData::ModuleInitBarrier* mib = nullptr, const ThreadData::GrantSnapshot* grant = nullptr,
        const ProgramThreadCountContextHelper* grant_ctx = nullptr) {
    // the calling code is the nearest Program on the call stack that is not a module's: a library module's own options
    // are those of the Program that loaded it first, which say nothing about the code that calls it now; a module that
    // is not library code (one loaded by its path) has the restrictions of the Program that loaded it, but it is
    // shared by every Program that loads it and has the options of the first one: its restrictions are added, and the
    // walk goes on to the code that called it (qore#6337)
    const QoreParseOptions restricting = qore_restricting_domain_options();
    QoreParseOptions rv = qore_get_foreign_code_restrictions(td, mib, grant);
    const QoreProgram* pgm = td->current_pgm;
    // the Program current under the barrier of a trusted build is the one that created the capability, whose code
    // calls it: it is never hidden (see ThreadData::ModuleInitBarrier::build)
    if (pgm && (!mib || mib->build || td->current_pgm_ctx != mib->ctx || pgm != mib->pgm)) {
        if (!qore_program_is_module_inline(pgm)) {
            return rv | (qore_program_private::getParseOptions(*pgm) & restricting);
        }
        if (!qore_program_is_library_module(pgm)) {
            rv |= qore_program_private::getParseOptions(*pgm) & restricting;
        }
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx)) {
            // the code of a trusted build runs for the Program that created the capability: the walk stops at the
            // barrier, where that Program is the calling code (also when its own code called the capability, which
            // entered no context for it)
            if (mib->build && mib->build_creator && !qore_program_is_library_module(mib->build_creator)) {
                rv |= qore_program_private::getParseOptions(*mib->build_creator) & restricting;
            }
            return rv;
        }
        // (for a capability frame, the context entered for the method: the caller of the lent object's method is its
        // old Program)
        if (grant && ch == grant_ctx) {
            return rv;
        }
        const QoreProgram* old_pgm = ch->getOldProgram();
        if (!old_pgm) {
            continue;
        }
        if (!qore_program_is_module_inline(old_pgm)) {
            return rv | (qore_program_private::getParseOptions(*old_pgm) & restricting);
        }
        if (!qore_program_is_library_module(old_pgm)) {
            rv |= qore_program_private::getParseOptions(*old_pgm) & restricting;
        }
    }
    // a builtin call of a module function made for another Program (QoreProgram::callFunction()): the Program of the
    // call; under a host grant, only one made inside it, as one made before is the call of the code that established
    // the grant
    if (!mib && td->call_program_context && (!grant || td->call_program_context != grant->call_program_context)) {
        if (!qore_program_is_module_inline(td->call_program_context)) {
            return rv | (qore_program_private::getParseOptions(*td->call_program_context) & restricting);
        }
        if (!qore_program_is_library_module(td->call_program_context)) {
            rv |= qore_program_private::getParseOptions(*td->call_program_context) & restricting;
        }
    }
    // no code of a Program that is not a module's is on the stack: the code that started the thread, if module code
    // started it (qore#6337), or the embedding application calls the module code; under a host grant, only if they
    // were set inside it (work run there for other code, such as a task of a pool)
    if (mib || (grant && td->thread_caller_restrictions_gen == grant->thread_caller_restrictions_gen)) {
        return rv;
    }
    return rv | td->thread_caller_restrictions;
}

//! returns the module initialization barrier that the calling code of module code is not looked up past, or nullptr
/** The initialization of library module code that another Program loads is not a call by that Program (see
    QoreModuleInitSandboxBarrierHelper); under a lift it is
*/
static const ThreadData::ModuleInitBarrier* qore_get_caller_module_init_barrier(ThreadData* td) {
    return (td->module_init_barriers.empty() || td->module_init_barriers.back().lift)
        ? nullptr : &td->module_init_barriers.back();
}

bool qore_runtime_in_library_trusted_build() {
    ThreadData* td = thread_data.get();
    const ThreadData::ModuleInitBarrier* mib = td ? qore_get_caller_module_init_barrier(td) : nullptr;
    return mib && mib->build && mib->build_creator && qore_program_is_library_module(mib->build_creator);
}

bool qore_runtime_under_library_init_barrier() {
    ThreadData* td = thread_data.get();
    return td && qore_get_caller_module_init_barrier(td);
}

//! returns the functional-domain restrictions of the calling code with the given barrier and grant
/** @param td the current thread's data
    @param mib the module initialization barrier that the walk stops at, or nullptr
    @param grant the snapshot of the innermost host grant, or nullptr (see qore_get_caller_domain_restrictions())
    @param grant_ctx the program context of the innermost host grant, with \a grant
    @param runtime true to include the restrictions of a sandboxed caller that the module code runs with
*/
static QoreParseOptions qore_get_calling_code_restrictions_intern(ThreadData* td,
        const ThreadData::ModuleInitBarrier* mib, const ThreadData::GrantSnapshot* grant,
        const ProgramThreadCountContextHelper* grant_ctx, bool runtime,
        const QoreSandboxProvenanceHelper* provenance_boundary = nullptr) {
    QoreParseOptions rv;
    // the restrictions of a sandboxed caller that the module code runs with (see
    // qore_set_module_call_runtime_po_override()); the module code passes them on to the module code it calls; under a
    // host grant, only if they were set inside it
    // restrictions of a sandboxed caller always have a generation of their own: the generation 0 of the default and
    // the cleared state (see RuntimeParseOptionsOverrideHelper::setCleared()) never goes with restrictions, so that a
    // grant established in such a state counts the restrictions set inside it
    assert(td->runtime_po_state.caller_restrictions_gen || !td->runtime_po_state.caller_restrictions);
    if (runtime && !mib
            && (!grant || td->runtime_po_state.caller_restrictions_gen != grant->caller_restrictions_gen)) {
        rv |= td->runtime_po_state.caller_restrictions;
    }
    // the code of an object or call reference that restricted code created (qore#6520); a capability's boundary hides
    // the frames before it from what the grant lends
    const QoreSandboxProvenanceHelper* boundary = provenance_boundary ? provenance_boundary
        : (grant && td->trusted_policy_depth ? td->trusted_policy_boundary : nullptr);
    // the innermost frame when the thread last switched between the code of different Programs: it and the frames
    // before it were applied before the switch (qore#7302)
    const QoreSandboxProvenanceHelper* switch_frame = td->latestSwitchProvenance();
    bool before_switch = false;
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        if ((mib && frame == mib->provenance) || (boundary && frame == boundary)) {
            break;
        }
        if (frame == switch_frame) {
            before_switch = true;
        }
        const QoreSandboxContext* ctx = frame->getContext();
        // the builtin origin of an object counts for the builtin code of the call that applied it only: not for code
        // that runs after a switch to another Program since, such as the object's own user methods that the builtin
        // method calls back, which run with their Program, which decides for them (qore#7039)
        if (ctx->builtin_origin && before_switch) {
            continue;
        }
        rv |= ctx->origin_restrictions;
    }
    rv |= qore_get_caller_domain_restrictions(td, mib, grant, grant_ctx);
    return rv & qore_restricting_domain_options();
}

//! returns the functional-domain restrictions of the code that calls the library: the one rule of every check of a
//! caller's domains (SandboxManager::isCallerRestricted(), declared domains of user module code, the restrictions that
//! objects, call references and threads record; qore#6844, qore#6982)
/** - the parse options of the calling code decide (see qore_get_caller_domain_restrictions()), with the restrictions
      of a sandboxed caller that the module code runs with, and of the objects and call references that restricted
      code created (their provenance, qore#6520)
    - the initialization of library module code is not a call by the code that loads it: under a module
      initialization barrier that is not lifted, the walk and the restrictions of a sandboxed caller stop at the
      barrier; the provenance of objects and call references created under it still applies (qore#6982)
    - a host grant lends the file system, network and external information domains (QORE_GRANT_LENT_DOMAINS): under a
      policy barrier (SandboxManager::callWithSystemPolicy()) or a capability (SandboxManager::createSystemPolicyCall(),
      which pushes one as well), only the code that runs inside the innermost grant counts for them: the Programs
      entered after it, the restrictions of a sandboxed caller, of the code that started the thread and the Program of
      a builtin call set after it, and the provenance of objects and callbacks (all of it under a barrier, the frames
      inside a capability's boundary); the other domains are decided as without the grant

    @param td the current thread's data
    @param runtime true to include the restrictions of a sandboxed caller that the module code runs with (false for
    the restrictions that a thread or callback records next to them, see QoreThreadRuntimeParseOptions::capture())
*/
//! returns the innermost capability frame if it is the innermost grant (set after the innermost policy barrier), or
//! nullptr (qore#7052)
static const ThreadData::CapabilityFrame* qore_get_innermost_capability_frame(ThreadData* td) {
    if (td->capability_frames.empty()) {
        return nullptr;
    }
    const ThreadData::CapabilityFrame& cf = td->capability_frames.back();
    if (!td->sandbox_policy_barrier_snapshots.empty()
            && td->sandbox_policy_barrier_snapshots.back().seq > cf.snapshot.seq) {
        return nullptr;
    }
    return &cf;
}

static const ThreadData::LentProgramInfo* qore_lent_program_record(ThreadData* td);

static QoreParseOptions qore_get_calling_code_restrictions_by_walk(ThreadData* td, bool runtime);

static QoreParseOptions qore_get_calling_code_restrictions(ThreadData* td, bool runtime = true) {
    QoreParseOptions rv = qore_get_calling_code_restrictions_by_walk(td, runtime);
    // the code of a host Program called for a borrower restricted from external information answers as the borrower
    // would in every check of the external-information domain, not only in the predicates of information: the
    // generic checks of a caller's domains, the declared domains of user code, and the restrictions that threads and
    // callbacks record; only that domain (qore#7693)
    if (qore_lent_program_record(td)) {
        rv |= QoreParseOptions(PO_NO_EXTERNAL_INFO);
    }
    return rv;
}

static QoreParseOptions qore_get_calling_code_restrictions_by_walk(ThreadData* td, bool runtime) {
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    assert(td->sandbox_policy_barrier_snapshots.size() == td->sandbox_policy_barrier_ctx.size());
    const QoreParseOptions lent = QoreParseOptions(QORE_GRANT_LENT_DOMAINS);
    // the innermost grant: a capability frame (a method of a lent object) lends what a policy barrier lends (qore#7052)
    if (const ThreadData::CapabilityFrame* cf = qore_get_innermost_capability_frame(td)) {
        return (qore_get_calling_code_restrictions_intern(td, mib, &cf->snapshot, cf->ctx, runtime, cf->provenance)
                & lent)
            | (qore_get_calling_code_restrictions_intern(td, mib, nullptr, nullptr, runtime) & ~lent);
    }
    if (td->sandbox_policy_barrier_ctx.empty()) {
        return qore_get_calling_code_restrictions_intern(td, mib, nullptr, nullptr, runtime);
    }
    return (qore_get_calling_code_restrictions_intern(td, mib, &td->sandbox_policy_barrier_snapshots.back(),
            td->sandbox_policy_barrier_ctx.back(), runtime) & lent)
        | (qore_get_calling_code_restrictions_intern(td, mib, nullptr, nullptr, runtime) & ~lent);
}

bool qore_caller_restricts_process_control() {
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return false;
    }
    // a governing sandbox that refuses uncontrolled APIs, resolved as for a policy check: through the Programs on the
    // stack, the provenance of the code that runs and the sandbox that the thread carries, inside the innermost
    // policy barrier or capability of trusted code
    if (!qore_thread_sandbox_allows_uncontrolled_apis(true)) {
        return true;
    }
    // the innermost grant of trusted code: a policy barrier (SandboxManager::callWithSystemPolicy(), also pushed for a
    // capability of SandboxManager::createSystemPolicyCall()) or a capability frame (a method of a lent object)
    const ThreadData::CapabilityFrame* cf = qore_get_innermost_capability_frame(td);
    if (!cf && !td->sandbox_policy_barrier) {
        // without a grant, restricted code as the rules that restrict what code may do classify it (qore#7737): also
        // a Program restricted without a manager, a restricted context or provenance frame that records only a
        // trusting manager, a hidden restricted caller and the class of restricted code; fails closed
        return qore_caller_is_restricted();
    }
    // under a grant, trusted code acts for its sandboxed callers: the restricted code that the grant does not hide
    // counts, as for the policy walk above: what was entered inside the grant (Programs, code compiled in another
    // Program), the class of the code that runs, the contexts and provenance frames that the policy walk visits under
    // the grant, and the code that calls the builtin
    if (qore_calling_code_is_restricted()) {
        return true;
    }
    QoreThreadProgramMarker marker;
    const ThreadData::GrantSnapshot* grant;
    if (cf) {
        marker.ctx = cf->ctx;
        grant = &cf->snapshot;
    } else {
        assert(!td->sandbox_policy_barrier_ctx.empty());
        marker.ctx = td->sandbox_policy_barrier_ctx.back();
        grant = &td->sandbox_policy_barrier_snapshots.back();
    }
    marker.foreign_entries = grant->foreign_entries;
    // the code compiled in another Program that runs now counts if the policy walk counts it under the grant
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    if (qore_foreign_code_counts(td, mib, grant) && qore_program_is_restricted(td->runtime_po_state.code_pgm)) {
        return true;
    }
    marker.code_pgm = td->runtime_po_state.code_pgm;
    // the thread's contexts count where the policy walk visits them: not under the trusted policy of a capability
    if (td->trusted_policy_depth || cf) {
        marker.sandbox_context = td->sandbox_context;
        marker.inherited_sandbox_context = td->inherited_sandbox_context;
    }
    // a restricted caller that a parse or module load hid is below the grant
    marker.sandboxed_caller = td->sandboxed_caller;
    if (qore_thread_sandboxed_entered_since(marker)) {
        return true;
    }
    // a provenance frame of restricted code that the policy walk visits under the grant: inside the boundary of a
    // capability's trusted policy or of a capability frame, every frame under a plain policy barrier
    const QoreSandboxProvenanceHelper* boundary = cf ? cf->provenance
        : (td->trusted_policy_depth ? td->trusted_policy_boundary : nullptr);
    for (const auto* frame = td->sandbox_provenance; frame && frame != boundary; frame = frame->getPrevious()) {
        if (mib && frame == mib->provenance) {
            break;
        }
        if (frame->getContext()->restricted) {
            return true;
        }
    }
    return false;
}

int qore_check_process_control(const char* what, ExceptionSink* xsink) {
    assert(what);
    assert(xsink);
    if (!qore_caller_restricts_process_control()) {
        return 0;
    }
    xsink->raiseException("PROCESS-ACCESS-DENIED", "%s() cannot be called by code that a restricting sandbox "
        "governs, or by code acting for it: the sandbox controls what the code may do to the process only through "
        "its policies (see SandboxManager::setUncontrolledApiPolicy())", what);
    return -1;
}

bool qore_caller_restricts_domain(int64 domain) {
    // only the restricting options are domains; the positive options (PO_ALLOW_*) and PO_IN_MODULE are not
    const QoreParseOptions dom = QoreParseOptions(domain) & qore_restricting_domain_options();
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!dom || !td) {
        return false;
    }
    return qore_get_calling_code_restrictions(td).hasAny(dom);
}

QoreParseOptions qore_get_caller_restricted_domains() {
    ThreadData* td = thread_data.get();
    // before the library is initialized, or on a thread that Qore does not know, only the embedding application runs
    if (!td) {
        return QoreParseOptions();
    }
    return qore_get_calling_code_restrictions(td) & qore_restricting_domain_options();
}

//! returns the restrictions of the calling code as qore_get_calling_code_restrictions() does, except that a capability
//! frame (a method of a lent object, qore#7052) lends nothing: the code that the object was lent to counts
/** Fails closed: without the capability frame's boundary, the walk counts every Program and provenance frame down to
    the host's innermost policy barrier (or to the module initialization barrier), which include the borrower's, so the
    result is never less restricted than qore_get_calling_code_restrictions() (qore#7262)
*/
static const QoreProgram* qore_get_nearest_non_module_program(ThreadData* td,
        const ThreadData::ModuleInitBarrier* mib);

//! returns the lent-to restrictions of the code that submitted the work that the thread runs for it (qore#6844)
/** Work continued on another thread (QoreSandboxCaptureHelper) runs with the calling code's restrictions of its
    submitter, in which a lent object's method lends what it lends; for the checks that do not lend, the submitter's
    lent-to restrictions count as well, where the submitter's restrictions count: when no code of a Program that is not
    a module's is on the stack, and not under a host grant established inside the work
*/
static QoreParseOptions qore_get_captured_lent_to_restrictions(ThreadData* td,
        const ThreadData::ModuleInitBarrier* mib) {
    if (mib || !td->thread_lent_to_restrictions.hasAny(qore_restricting_domain_options())) {
        return QoreParseOptions();
    }
    if (!td->sandbox_policy_barrier_snapshots.empty()
            && td->sandbox_policy_barrier_snapshots.back().thread_caller_restrictions_gen
                == td->thread_caller_restrictions_gen) {
        return QoreParseOptions();
    }
    if (qore_get_nearest_non_module_program(td, mib)) {
        return QoreParseOptions();
    }
    return td->thread_lent_to_restrictions & qore_restricting_domain_options();
}

static QoreParseOptions qore_get_lent_to_restrictions(ThreadData* td) {
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    assert(td->sandbox_policy_barrier_snapshots.size() == td->sandbox_policy_barrier_ctx.size());
    const QoreParseOptions captured = qore_get_captured_lent_to_restrictions(td, mib);
    if (td->sandbox_policy_barrier_ctx.empty()) {
        return qore_get_calling_code_restrictions_intern(td, mib, nullptr, nullptr, true) | captured;
    }
    // the host's policy barrier (also of a system-policy capability) lends what it lends, as for the calling code
    const QoreParseOptions lent = QoreParseOptions(QORE_GRANT_LENT_DOMAINS);
    return (qore_get_calling_code_restrictions_intern(td, mib, &td->sandbox_policy_barrier_snapshots.back(),
            td->sandbox_policy_barrier_ctx.back(), true) & lent)
        | (qore_get_calling_code_restrictions_intern(td, mib, nullptr, nullptr, true) & ~lent) | captured;
}

bool qore_caller_lent_to_restricts_domain(int64 domain) {
    const QoreParseOptions dom = QoreParseOptions(domain) & qore_restricting_domain_options();
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!dom || !td) {
        return false;
    }
    // the calling code's own restrictions count in any case, so the answer is never less restricted than theirs
    return qore_get_calling_code_restrictions(td).hasAny(dom) || qore_get_lent_to_restrictions(td).hasAny(dom);
}

bool qore_caller_restricts_lent_domain() {
    // no code can be restricted in a process where no Program ever restricted a domain
    if (!qore_program_restrictions_seen.load(std::memory_order_relaxed)) {
        return false;
    }
    return qore_caller_lent_to_restricts_domain(QORE_GRANT_LENT_DOMAINS);
}

//! returns the record of the innermost active lent Program call whose target is \a pgm, or nullptr
static const ThreadData::LentProgramInfo* qore_find_lent_program_info(ThreadData* td, const QoreProgram* pgm) {
    if (!pgm) {
        return nullptr;
    }
    for (auto i = td->lent_program_info.rbegin(), e = td->lent_program_info.rend(); i != e; ++i) {
        if (i->target == pgm) {
            return &*i;
        }
    }
    return nullptr;
}

//! returns the record if the code that calls the library runs in a host Program called for a borrower restricted
//! from external information (qore#7678), or nullptr
/** The calling code's Program is the nearest Program that is not a module's (module code acts for its caller), and
    it is the target of the innermost active lent Program call that names it; the record's borrower can be nullptr
    when no Program of the borrower was on the stack (module code that ran for it): the call is lent all the same
*/
//! the record of a lent Program call that work on the thread could not push: no host Program and no borrower is known,
//! so the code answers as for a borrower that is not known (fails closed; qore#7693)
static const ThreadData::LentProgramInfo qore_lent_program_failed_record = {nullptr, nullptr};

static const ThreadData::LentProgramInfo* qore_lent_program_record(ThreadData* td) {
    if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    if (td->lent_program_info_failed) {
        return &qore_lent_program_failed_record;
    }
    if (td->lent_program_info.empty()) {
        return nullptr;
    }
    return qore_find_lent_program_info(td,
        qore_get_nearest_non_module_program(td, qore_get_caller_module_init_barrier(td)));
}

bool qore_lent_program_refuses_external_info() {
    if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
        return false;
    }
    ThreadData* td = thread_data.get();
    return td && qore_lent_program_record(td);
}

bool qore_lent_program_refuses_external_info_builtin() {
    if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
        return false;
    }
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // a record that could not be pushed: no host Program is known, so every Program's code is refused (fails closed)
    if (td->lent_program_info_failed) {
        const QoreProgram* pgm = td->current_pgm;
        return pgm && !qore_program_is_module_inline(pgm);
    }
    if (td->lent_program_info.empty()) {
        return false;
    }
    // the code of the host Program itself, not module code that it calls: such code answers as it does when the
    // borrower calls it directly (qore#7678)
    const QoreProgram* pgm = td->current_pgm;
    return pgm && !qore_program_is_module_inline(pgm) && qore_find_lent_program_info(td, pgm);
}

bool qore_caller_may_read_external_info() {
    // the code of a host Program called for a borrower restricted from external information answers as the borrower
    // would (qore#7678)
    if (qore_lent_program_refuses_external_info()) {
        return false;
    }
    // a lent object's capability frame lends nothing: the code that it was lent to counts (fails closed)
    return !qore_caller_lent_to_restricts_domain(QDOM_EXTERNAL_INFO);
}

#ifdef DEBUG
//! the number of the next resolutions of qore_caller_program_creation_restrictions() that fail as if no memory could
//! be allocated
static std::atomic<int> dbg_fail_program_creation_restrictions{0};

void qore_dbg_fail_next_program_creation_restrictions(int count) {
    dbg_fail_program_creation_restrictions.store(count > 0 ? count : 0);
}

//! the number of the next resolutions of the restrictions that an object records for the Programs that its builtin
//! methods create that fail as if no memory could be allocated (qore#7039)
static std::atomic<int> dbg_fail_program_creation_records{0};

int qore_dbg_fail_next_program_creation_records(int count) {
    // the failures still pending before: a test tells from it whether those it injected were taken
    return dbg_fail_program_creation_records.exchange(count > 0 ? count : 0);
}

//! the number of the next merges of records of the restrictions for the creation of Programs
//! (QoreProgramCreationRecord::merge()) that fail as if no memory could be allocated (qore#8023)
static std::atomic<int> dbg_fail_program_creation_merges{0};

int qore_dbg_fail_next_program_creation_merges(int count) {
    // the failures still pending before: a test tells from it whether those it injected were taken
    return dbg_fail_program_creation_merges.exchange(count > 0 ? count : 0);
}

//! the number of the next checks of the records that leave out the restrictions of a Program that fail as if the
//! Program could not be looked up (qore#7039)
static std::atomic<int> dbg_fail_program_creation_checks{0};

int qore_dbg_fail_next_program_creation_checks(int count) {
    // the failures still pending before: a test tells from it whether those it injected were taken (qore#8023)
    return dbg_fail_program_creation_checks.exchange(count > 0 ? count : 0);
}

//! returns true if one of the next resolutions counted by \a counter must fail, and counts it
static bool qore_dbg_take_failure(std::atomic<int>& counter) {
    int count = counter.load();
    while (count > 0) {
        if (counter.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}

//! returns true if a resolution of qore_caller_program_creation_restrictions() must fail (debug builds, for tests)
/** @param lock_state false for the recording of qore_record_program_creation_restrictions(), whose failures are
    injected separately: the creation of the object of a Program comes first, so it would take the failure that a
    test injects for the creation of the Program (qore#7039)
*/
static bool qore_dbg_fail_program_creation_restriction(bool lock_state) {
    return qore_dbg_take_failure(lock_state ? dbg_fail_program_creation_restrictions
        : dbg_fail_program_creation_records);
}
#endif

//! qore_caller_program_creation_restrictions(), and for the decisions of the module loader about the code that loads
//! a module (qore_caller_is_untrusted_module_loader())
/** @param loader_decision true to leave out the target Program of the innermost parse or module load in another
    Program while it is the current Program in the same Program context: the load's own target is not the code that
    loads the module (trusted code that loads a module into a restricted Program); never for the restrictions that a
    Program, a module's Program or parsed code takes, as the target's own code can run there (the initializers that a
    commit runs, and the code of the Program that they call)
    @param lock_state false if the caller needs only \a restrictions: \a lock then tells only whether there are any,
    without the restricted state of the calling code (qore_record_program_creation_restrictions(), which records no
    lock; qore#7039)
    @param exempt if not nullptr, for a record (qore_resolve_program_creation_record()): the Programs whose restrictions
    \a restrictions leaves out are added to it, also those of the records that it counts (qore#7039)
    @param module_code for a record of module code (see qore_resolve_program_creation_record()): the restrictions of a
    Program whose calls of module code pass its restrictions on count also if it may lift the restrictions of its
    children
    @param full if not nullptr, for a record (\a lock_state false): set to every restriction found, also those of the
    Programs left out and those that the records counted leave out (QoreProgramCreationRecord::full; qore#8023); without
    \a exempt, for a record whose resolution failed, nothing is left out and nothing is looked up: \a restrictions is
    then \a full, and the walk cannot fail
    @param positive if not nullptr, set to the positive options that every Program whose restrictions count has (all
    of them if none counts); a Program on the call stack without restrictions, or whose restrictions do not count
    (an exempt one), does not take part, as restrictForCreator() looks only at the options of the restricted code
    that creates a Program; a restriction that comes from code that is not one Program (a record, the provenance of
    an object or call reference, a caller that a parse hid, the restrictions that module code runs with) gives none,
    as the positive options of its code are not known (fails closed; qore#8119); this includes what such a source
    gives \a full only (the restrictions that a record that holds leaves out): a Program that a record exempts does
    not narrow \a positive, but its record is not one Program
*/
static int qore_caller_program_creation_restrictions_intern(QoreParseOptions& restrictions, bool& lock,
        bool loader_decision, bool lock_state, QoreProgramCreationExemptionList* exempt, bool module_code,
        QoreParseOptions* full, QoreParseOptions* positive) {
    restrictions = QoreParseOptions();
    lock = false;
    if (full) {
        *full = QoreParseOptions();
    }
    if (positive) {
        *positive = QoreParseOptions::POSITIVE_OPTIONS;
    }
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return 0;
    }
    // the walk for a record whose resolution failed: nothing is left out, and the records counted give all that they
    // found (QoreProgramCreationRecord::full)
    const bool leave_out_none = full && !exempt;
    assert(!full || !lock_state);
    try {
#ifdef DEBUG
        if (!leave_out_none && qore_dbg_fail_program_creation_restriction(lock_state)) {
            throw std::bad_alloc();
        }
#endif
        const QoreParseOptions restricting = qore_restricting_domain_options();
        // the initialization of library module code is not a call by the code that loads it, as for the sandbox of
        // the calling code (see qore_caller_sandbox_state_intern()); the code of a trusted build runs for the Program
        // that created the capability (ThreadData::ModuleInitBarrier::build)
        const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
        QoreParseOptions rv;
        int rc = 0;
        // the restrictions of a Program on the call stack: the code of a Program with PO_NO_CHILD_PO_RESTRICTIONS
        // may create Programs with fewer restrictions than its own unless it is restricted sandboxed code (see
        // qore_program_private_base::restrictForCreator()); a library module's own options are its own (qore#6874),
        // which say nothing about the code that calls it now (see qore_get_caller_domain_restrictions())
        // (for a record, a Program whose restrictions are left out is recorded with it, so that the record holds only
        // while that Program still may lift the restrictions of its children: its sandbox can be tightened, or one
        // added, later; and for a record of module code, the restrictions of a Program whose calls of module code
        // pass them on count, as for the module code that it calls itself; qore#7039)
        // (and for a record, the restrictions left out are added to \a full, which counts them when the record does
        // not hold; qore#8023; a Program whose restrictions are left out does not narrow \a positive; qore#8119)
        auto add = [&rv, &rc, &restricting, td, exempt, module_code, full, leave_out_none, positive] (
                const QoreProgram* pgm,
                const QoreParseOptions& pgm_restrictions) {
            if (!pgm || rc < 0 || qore_program_is_library_module(pgm)) {
                return;
            }
            QoreParseOptions dom = pgm_restrictions & restricting;
            if (!dom) {
                return;
            }
            if (!leave_out_none && (qore_program_private::getParseOptions(*pgm) & PO_NO_CHILD_PO_RESTRICTIONS)
                    && !(module_code && runtime_module_call_inherits_caller_restrictions(td, pgm))) {
                int state = qore_program_restricted_state(pgm);
                if (state < 0) {
                    rc = -1;
                    return;
                }
                if (!state) {
                    if (full) {
                        *full |= dom;
                    }
                    if (exempt) {
                        exempt->push_back({pgm->getProgramId(), module_code});
                    }
                    return;
                }
            }
            rv |= dom;
            if (positive) {
                *positive &= qore_program_private::getParseOptions(*pgm) & QoreParseOptions::POSITIVE_OPTIONS;
            }
        };
        // restrictions that come from code that is not one Program: the positive options of its code are not known
        auto add_unknown = [&rv, &restricting, positive] (const QoreParseOptions& r) {
            if (positive && (r & restricting)) {
                *positive = QoreParseOptions();
            }
            rv |= r;
        };
        // the restrictions that a record gives (its own if it holds, otherwise \a fallback and all that it found); for
        // a record, the exemptions of a record that holds are added to the new record's, and all that it found to
        // \a full (qore#8023); a record whose resolution failed counts all of them; a record is not one Program, so
        // whatever it gives, also to \a full only, gives no positive option (qore#8119)
        auto add_record = [&add_unknown, &restricting, exempt, full, leave_out_none, positive] (
                const QoreProgramCreationRecord& rec, const QoreParseOptions& fallback) {
            if (leave_out_none) {
                add_unknown(fallback | rec.full | rec.restrictions);
            } else if (rec.holds()) {
                add_unknown(rec.restrictions);
                if (full) {
                    *full |= fallback | rec.full;
                }
                if (positive && ((fallback | rec.full) & restricting)) {
                    *positive = QoreParseOptions();
                }
                if (exempt && rec.exempt) {
                    exempt->insert(exempt->end(), rec.exempt->begin(), rec.exempt->end());
                }
            } else {
                add_unknown(fallback | rec.full);
            }
        };
        auto add_pgm = [&add] (const QoreProgram* pgm) {
            if (pgm) {
                add(pgm, qore_program_private::getParseOptions(*pgm));
            }
        };
        // code compiled in another Program than the one it runs in is the code of the Program that compiled it
        // (qore#7202): the nearest, and the entries of such code on the thread (under a barrier, those made since)
        if (!mib && td->runtime_po_state.code_pgm) {
            add(td->runtime_po_state.code_pgm, qore_program_authored_restrictions_po(td->runtime_po_state.code_pgm));
        }
        {
            const std::vector<const QoreProgram*>& entries = td->foreign_code_entries;
            for (size_t i = mib ? mib->foreign_entries : 0, e = entries.size(); i < e; ++i) {
                add(entries[i], qore_program_authored_restrictions_po(entries[i]));
            }
        }
        // every Program on the call stack, as walked for the sandbox of the calling code: not only the innermost one;
        // for a decision of the module loader, not the target Program of the load itself (see loader_decision)
        const bool switched_target = loader_decision && td->switch_helper
            && td->switch_helper->isSwitchTarget(td->current_pgm, td->current_pgm_ctx);
        if (!switched_target
                && (!mib || mib->build || td->current_pgm_ctx != mib->ctx || td->current_pgm != mib->pgm)) {
            add_pgm(td->current_pgm);
        }
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
            if (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx)) {
                break;
            }
            add_pgm(ch->getOldProgram());
        }
        if (mib) {
            // the Program that created the capability of a trusted build is the calling code of the build
            if (mib->build) {
                add_pgm(mib->build_creator);
            }
        } else {
            if (td->current_pgm != td->call_program_context) {
                add_pgm(td->call_program_context);
            }
            // the restrictions of a sandboxed caller that module code runs with, and those of the code that started
            // the thread or submitted the work that it runs, when module code started it (qore#6337, qore#6844):
            // those that a Program that that code would create takes, if recorded, as for that code itself (the
            // code of a Program that may lift the restrictions of its children keeps that in the threads that it
            // starts; qore#7039), otherwise all of its restrictions (fails closed)
            add_unknown(td->runtime_po_state.caller_restrictions);
            add_record(td->thread_program_creation, td->thread_caller_restrictions | td->thread_lent_to_restrictions);
        }
        // the code of an object or call reference that restricted code created (qore#6520); not that of the code that
        // loads library module code; for an object of a builtin class, the restrictions that a Program that its
        // creating code created would take (qore#7039)
        for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
            if (mib && frame == mib->provenance) {
                break;
            }
            const QoreSandboxContext* ctx = frame->getContext();
            add_record(ctx->program_creation, ctx->origin_restrictions);
        }
        // the callers that a parse or module load in another Program hid from the walk above, as for a sandboxed
        // caller (see QoreCallerSandboxHelper); not one that called library code whose initialization runs now
        for (const QoreCallerSandboxHelper* h = td->restricted_caller; h; h = h->getPreviousRestricted()) {
            if (mib && h->getBarrierDepth() < td->module_init_barriers.size()) {
                break;
            }
            add_unknown(h->getCallerRestrictions());
        }
        if (rc < 0) {
            return -1;
        }
        if (!lock_state) {
            restrictions = rv & restricting;
            if (full) {
                *full = (*full | rv) & restricting;
            }
            lock = !!restrictions;
            return 0;
        }
        // restricted sandboxed code (and code acting for it) creates no Program that its own children could leave
        // its restrictions with (see qore_program_private_base::restrictForCreator())
        int state = qore_caller_restricted_state();
        if (state < 0) {
            return -1;
        }
        restrictions = rv & restricting;
        lock = state || !!restrictions;
        return 0;
    } catch (std::bad_alloc&) {
        return -1;
    }
}

int qore_caller_program_creation_restrictions(QoreParseOptions& restrictions, bool& lock) {
    return qore_caller_program_creation_restrictions_intern(restrictions, lock, false);
}

int qore_caller_program_creation_restrictions(QoreParseOptions& restrictions, bool& lock,
        QoreParseOptions& positive) {
    return qore_caller_program_creation_restrictions_intern(restrictions, lock, false, true, nullptr, false, nullptr,
        &positive);
}

//! returns true if the calling code is sandboxed, as qore_caller_is_sandboxed() resolves it, but under a host grant
//! only the code that runs inside the innermost one counts (qore#6844)
/** The Programs entered inside the grant, the Program of a builtin call made inside it, the provenance of the objects
    and callbacks whose code runs (all of it under a policy barrier, the frames inside a capability's boundary) and
    the sandbox that governs the code inside it (as the policy checks resolve it); without a grant, as
    qore_caller_is_sandboxed(), and in addition the provenance of the objects and callbacks that sandboxed code
    created.  Capability frames of lent objects are not looked at: they lend nothing here.  Fails closed
*/
static bool qore_granted_caller_is_sandboxed(ThreadData* td) {
    assert(td);
    assert(td->sandbox_policy_barrier_snapshots.size() == td->sandbox_policy_barrier_ctx.size());
    const bool granted = !td->sandbox_policy_barrier_ctx.empty();
    if (!granted && qore_caller_is_sandboxed()) {
        return true;
    }
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    const ProgramThreadCountContextHelper* grant_ctx = granted ? td->sandbox_policy_barrier_ctx.back() : nullptr;
    const ThreadData::GrantSnapshot* grant = granted ? &td->sandbox_policy_barrier_snapshots.back() : nullptr;
    // code compiled in a sandboxed Program that runs in another Program, inside the grant if there is one (qore#7202)
    if (qore_program_is_sandboxed(td->runtime_po_state.code_pgm) && qore_foreign_code_counts(td, mib, grant)) {
        return true;
    }
    if (granted) {
        // a sandboxed caller that a parse or module load in another Program hid from the walk (fails closed: it is
        // not known whether it was set inside the grant)
        if (td->sandboxed_caller
                && (!mib || td->sandboxed_caller->getBarrierDepth() >= td->module_init_barriers.size())) {
            return true;
        }
        if (!mib || mib->build || td->current_pgm_ctx != mib->ctx || td->current_pgm != mib->pgm) {
            if (qore_program_is_sandboxed(td->current_pgm)) {
                return true;
            }
        }
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
            if (ch == grant_ctx || (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx))) {
                break;
            }
            if (qore_program_is_sandboxed(ch->getOldProgram())) {
                return true;
            }
        }
        // the code of a sandboxed Program that runs in another Program, entered inside the grant, which called the
        // code that runs (qore#7202)
        size_t from = grant->foreign_entries;
        if (mib && mib->foreign_entries > from) {
            from = mib->foreign_entries;
        }
        if (qore_sandboxed_foreign_entry(td, from)) {
            return true;
        }
        if (!mib && td->current_pgm != td->call_program_context
                && td->call_program_context != grant->call_program_context
                && qore_program_is_sandboxed(td->call_program_context)) {
            return true;
        }
    }
    // the objects and callbacks that sandboxed code created; a capability's boundary hides the frames before it
    const QoreSandboxProvenanceHelper* boundary = (granted && td->trusted_policy_depth)
        ? td->trusted_policy_boundary : nullptr;
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        if ((mib && frame == mib->provenance) || (boundary && frame == boundary)) {
            break;
        }
        // under a grant, the sandboxes that govern the policy of the code (the managers for all other purposes, such
        // as interrupts, also govern the code that trusted code runs inside the grant)
        const QoreSandboxContext* ctx = frame->getContext();
        if (ctx->capturer_sandboxed || ctx->policy_manager || ctx->provenance_policy_manager
                || (!granted && (ctx->manager || ctx->provenance_manager))) {
            return true;
        }
    }
    if (!granted) {
        return false;
    }
    // a sandbox that governs the code inside the grant; fails closed (issue #6942)
    try {
        ReferenceHolder<QoreSandboxManager> sm(qore_sandbox_policy_fail_closed(find_thread_base_policy_ref()), nullptr);
        return static_cast<bool>(sm);
    } catch (std::bad_alloc&) {
        // the sandbox cannot be resolved: fail closed
        return true;
    }
}

bool qore_caller_may_receive_host_secrets() {
    if (!qore_caller_may_read_external_info()) {
        return false;
    }
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return true;
    }
    return !qore_granted_caller_is_sandboxed(td);
}

//! returns the nearest Program on the call stack that is not a module's, as qore_get_caller_domain_restrictions()
//! walks to it, or nullptr if there is none (only module code is on the stack, or the walk stops at the barrier of
//! the initialization of library code, or of a trusted build)
static const QoreProgram* qore_get_nearest_non_module_program(ThreadData* td,
        const ThreadData::ModuleInitBarrier* mib) {
    const QoreProgram* pgm = td->current_pgm;
    if (pgm && (!mib || mib->build || td->current_pgm_ctx != mib->ctx || pgm != mib->pgm)) {
        if (!qore_program_is_module_inline(pgm)) {
            return pgm;
        }
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (mib && (ch == mib->ctx || ch->getOldContext() == mib->ctx)) {
            return nullptr;
        }
        const QoreProgram* old_pgm = ch->getOldProgram();
        if (old_pgm && !qore_program_is_module_inline(old_pgm)) {
            return old_pgm;
        }
    }
    if (!mib && td->call_program_context && !qore_program_is_module_inline(td->call_program_context)) {
        return td->call_program_context;
    }
    return nullptr;
}

//! returns true if a provenance frame taints the frame of the code that applied it (qore#7302)
/** A closure or call reference that restricted or sandboxed code created: the code reached through it was chosen by
    that code.  An object runs its class's code, whoever created it, but an object that code restricted from a domain
    that a host grant lends (file system, network, external information) created was created outside any grant: the
    objects that a lent method creates for its borrower do not have those restrictions (they are lent), so only an
    object of restricted code that runs meanwhile (a callback) has them
*/
static bool qore_provenance_taints(const QoreSandboxProvenanceHelper* frame) {
    const QoreSandboxContext* ctx = frame->getContext();
    if (!ctx) {
        return false;
    }
    if (!ctx->reference) {
        return ctx->origin_restrictions.hasAny(QoreParseOptions(QORE_GRANT_LENT_DOMAINS));
    }
    return ctx->origin_restrictions.hasAny(qore_restricting_domain_options()) || ctx->manager || ctx->policy_manager
        || ctx->provenance_manager || ctx->provenance_policy_manager;
}

//! returns true if a Program is a module's Program, as the module manager marks it (see qore_caller_walk_step())
static bool qore_immediate_caller_is_module_pgm(const QoreProgram* pgm) {
    const qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    return pp->module_lifetime.load(std::memory_order_acquire) || pp->module_program.load(std::memory_order_acquire);
}

//! returns true if the code of a Program on the walk of qore_get_immediate_caller() is restricted code (qore#7302)
/** The code of a library module is trusted, whoever calls it; the code of any other Program (one that is not a
    module's, or of a module loaded by its path, which has the options of the Program that loaded it) is restricted if
    the Program is sandboxed or has a restriction; code compiled in another Program than the one that it runs in
    (\a foreign) is never trusted (qore#7202)

    @param pgm the Program of the frame
    @param foreign true if code compiled in another Program runs in the nearest Program that is not a module's
*/
static bool qore_immediate_caller_pgm_restricted(const QoreProgram* pgm, bool foreign) {
    if (!pgm) {
        return true;
    }
    if (qore_immediate_caller_is_module_pgm(pgm)) {
        if (qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module) {
            return false;
        }
    } else if (foreign) {
        return true;
    }
    return qore_program_code_is_untrusted(pgm);
}

//! returns true if \a pgm is the Program of library module code (a module loaded by name from a trusted directory)
static bool qore_immediate_caller_pgm_is_library_module(const QoreProgram* pgm) {
    return qore_immediate_caller_is_module_pgm(pgm)
        && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module;
}

bool qore_sandbox_context_is_untrusted(const QoreSandboxContext* ctx) {
    assert(ctx);
    const QoreParseOptions restricting = qore_restricting_domain_options();
    return ctx->restricted || !!(ctx->origin_restrictions & restricting) || ctx->origin_sandboxed
        || ctx->capturer_sandboxed || !ctx->program_ids.empty() || ctx->manager || ctx->provenance_manager;
}

void qore_get_thread_origin_facts(QoreThreadOriginFacts& facts) {
    facts = QoreThreadOriginFacts();
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    const QoreParseOptions restricting = qore_restricting_domain_options();
    // not what the thread had when a module initialization barrier was set: the code that loads library code is not
    // the caller of its initialization (see qore_caller_sandbox_state_intern())
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    for (const QoreSandboxContext* ctx : {td->sandbox_context, td->inherited_sandbox_context}) {
        if (!ctx) {
            continue;
        }
        if (mib && (ctx == mib->sandbox_context || ctx == mib->inherited_sandbox_context)) {
            facts.under_barrier = true;
            continue;
        }
        if (qore_sandbox_context_is_untrusted(ctx)) {
            facts.untrusted_context = true;
        }
    }
    QoreParseOptions restrictions = td->thread_caller_restrictions & restricting;
    if (mib) {
        if (restrictions) {
            facts.under_barrier = true;
        }
    } else {
        facts.caller_restrictions = restrictions;
    }
}

int qore_get_immediate_caller(QoreImmediateCallerInfo& info) {
    info = QoreImmediateCallerInfo();
    ThreadData* td = thread_data.get();
    if (!td || !td->current_pgm) {
        return -1;
    }
    // the innermost module initialization barrier, also one that is lifted: the code below it is not known as the
    // caller of the code above it (see qore_find_caller_program())
    const ThreadData::ModuleInitBarrier* mib = td->module_init_barriers.empty()
        ? nullptr : &td->module_init_barriers.back();
    const QoreCallerProgramScope* scope = td->caller_scope;

    // the switches between the code of different Programs, innermost first: switch i entered frame i (frame 0 is the
    // running code) from the code of frame i + 1, which was the Program \a old_pgm; \a head is the innermost provenance
    // frame when it switched
    struct Switch {
        const QoreProgram* old_pgm;
        const QoreSandboxProvenanceHelper* head;
        //! the program context helper of the switch, or the one current when a QoreProgramContextHelper switched
        const ProgramThreadCountContextHelper* ctx;
        //! the index of a QoreProgramContextHelper switch, or -1 for the switch of a program context helper
        ssize_t pch;
    };
    std::vector<Switch> sw;
    // the number of switches whose old Program is known as the caller of the frame above it: the walk of the caller
    // stops at a barrier or the scope of work, while the frames below are still counted, so that a frame's number
    // does not depend on them
    size_t visible = static_cast<size_t>(-1);
    try {
        sw.reserve(16);
        // nothing switched since the barrier was set: the running code is the loader's, under the barrier
        if (mib && td->current_pgm_ctx == mib->ctx && td->current_pgm == mib->pgm) {
            visible = 0;
        }
        size_t save = td->programContextSaveCount();
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ; ch = ch->getOldContext()) {
            // the switches of QoreProgramContextHelper made while the helper was current are more inner than its own
            while (save && td->programContextSave(save - 1).ctx == ch) {
                // a switch made before the barrier was set while its context was current is below the barrier: the
                // Program that it replaced is not known as the caller of the code above it (it is still counted)
                if (visible == static_cast<size_t>(-1) && ((mib && ch == mib->ctx && save <= mib->pch_count)
                        || (scope && ch == scope->getContext() && save <= scope->getProgramContextSaveCount()))) {
                    visible = sw.size();
                }
                const auto& pcs = td->programContextSave(--save);
                sw.push_back({pcs.pgm, pcs.provenance, ch, static_cast<ssize_t>(save)});
            }
            if (visible == static_cast<size_t>(-1) && ((scope && ch == scope->getContext())
                    || (mib && (ch == mib->ctx || (ch && ch->getOldContext() == mib->ctx))))) {
                visible = sw.size();
            }
            if (!ch) {
                break;
            }
            sw.push_back({ch->getOldProgram(), ch->getOldProvenance(), ch, -1});
        }
        // every QoreProgramContextHelper switch was made while a helper of the chain (or none) was current; one that
        // was not is a broken nesting: fail closed
        if (save) {
            return -1;
        }
    } catch (std::bad_alloc&) {
        // fail closed: the immediate caller is unknown
        return -1;
    }
    const size_t n = sw.size();
    if (visible > n) {
        visible = n;
    }
    // the Program of frame i (0 .. n)
    auto frame_pgm = [&](size_t i) -> const QoreProgram* {
        return i ? sw[i - 1].old_pgm : td->current_pgm;
    };

    // the frames in which a closure or call reference that restricted code created was called: the provenance frames
    // applied after frame i was entered (sw[i].head) and before frame i - 1 was entered (sw[i - 1].head) were applied
    // while the code of frame i ran; those of the bottom frame are all that are older (fail closed)
    // (not std::vector<bool>: its out-of-line fill would be shared with the interpreter's inlined uses in the single
    // compilation unit, which then call it)
    std::vector<unsigned char> tainted;
    try {
        tainted.resize(n + 1, 0);
    } catch (std::bad_alloc&) {
        return -1;
    }
    {
        const QoreSandboxProvenanceHelper* p = td->sandbox_provenance;
        for (size_t i = 0; i <= n; ++i) {
            const QoreSandboxProvenanceHelper* stop = i < n ? sw[i].head : nullptr;
            while (p && p != stop) {
                if (qore_provenance_taints(p)) {
                    tainted[i] = 1;
                }
                p = p->getPrevious();
            }
            if (p != stop) {
                // the frame at the switch is not on the thread's chain of provenance frames: fail closed
                for (size_t j = i; j <= n; ++j) {
                    tainted[j] = 1;
                }
                break;
            }
        }
    }
    // the frames in which code compiled in a restricted or sandboxed Program runs in another Program
    // (ThreadData::foreign_code_entries, qore#7202): such code enters no Program context, so the entry records the
    // switch that entered the frame of the code that made it: the innermost QoreProgramContextHelper switch made
    // before it while its program context helper was current, else that helper's own switch, else the bottom frame
    assert(td->foreign_code_entry_switches.size() == td->foreign_code_entries.size());
    for (size_t e = 0, ne = td->foreign_code_entries.size(); e < ne; ++e) {
        if (!qore_program_code_is_untrusted(td->foreign_code_entries[e])) {
            continue;
        }
        const ThreadData::ForeignCodeEntrySwitch& fs = td->foreign_code_entry_switches[e];
        // the frame entered by switch i is frame i: the innermost switch of the entry's helper (also none: the
        // QoreProgramContextHelper switches made with no helper current) made before the entry; with no helper and
        // no such switch, the bottom frame (n)
        size_t frame = static_cast<size_t>(-1);
        for (size_t i = 0; i < n; ++i) {
            if (sw[i].ctx == fs.ctx && sw[i].pch < static_cast<ssize_t>(fs.pch_count)) {
                frame = i;
                break;
            }
        }
        if (frame == static_cast<size_t>(-1) && !fs.ctx) {
            frame = n;
        }
        if (frame == static_cast<size_t>(-1)) {
            // the switch is not on the thread's stack: fail closed
            for (size_t i = 0; i <= n; ++i) {
                tainted[i] = 1;
            }
            break;
        }
        tainted[frame] = 1;
    }

    // the immediate caller: the first frame below the running code whose Program is another one
    const QoreProgram* self_pgm = td->current_pgm;
    size_t j = 1;
    while (j <= visible && frame_pgm(j) == self_pgm) {
        ++j;
    }
    if (j > visible || !frame_pgm(j)) {
        return -1;
    }
    const QoreProgram* pgm = frame_pgm(j);
    const qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    const bool module = qore_immediate_caller_is_module_pgm(pgm);
    // code compiled in another Program that runs in the nearest Program that is not a module's: such code is never
    // trusted, and it is the code of the Program that compiled it (qore#7202); the state is positional (the module
    // code that it calls passes it on, see QoreRuntimePoState::code_pgm), so it is counted for every frame of a
    // Program that is not a module's (fail closed)
    const QoreProgram* code_pgm = td->runtime_po_state.code_pgm;
    const bool foreign = code_pgm && qore_foreign_code_counts(td, qore_get_caller_module_init_barrier(td), nullptr);
    bool restricted = qore_immediate_caller_pgm_restricted(pgm, foreign);
    // the running code and the immediate caller were not called through code that restricted code chose
    for (size_t i = 0; i <= j && !restricted; ++i) {
        restricted = tainted[i] != 0;
    }
    // nor, for an immediate caller that is not library module code, do they run for code that is not trusted that
    // started the thread or submitted the work that it runs, below the start of the thread or of the work, where the
    // walk stops (qore#8256): the thread's sandbox contexts and the restrictions of that code.  Library module code
    // is the same code whatever thread it runs on, as when it is called synchronously by restricted code: the answer
    // is per frame (a library-to-library handover, such as a grant of HttpClientCreatorProof, works in a thread or a
    // task of a tenant as it does in the tenant's own calls)
    QoreThreadOriginFacts facts;
    qore_get_thread_origin_facts(facts);
    const bool origin_untrusted = facts.untrusted_context || !!facts.caller_restrictions;
    if (!restricted && !(module && pp->library_module)) {
        restricted = origin_untrusted;
    }
    info.pgm = pgm;
    info.pgm_id = pgm->getProgramId();
    if (!module && foreign && code_pgm != pgm && qore_immediate_caller_is_module_pgm(self_pgm)) {
        info.pgm = code_pgm;
        info.pgm_id = code_pgm->getProgramId();
    }
    if (module) {
        info.library_module = pp->library_module;
        if (pp->module_name_set.load(std::memory_order_acquire)) {
            info.module_name = &pp->module_name;
        }
    }
    info.restricted = restricted;
    info.frame = static_cast<int64>(n - j);
    if (!restricted) {
        // the unbroken run of trusted code below it, as far as the caller is known; where the thread runs for code
        // that is not trusted, only library module code is trusted below it, as any other code there is restricted
        // as an immediate caller (qore#8256)
        size_t k = j;
        while (k + 1 <= visible && frame_pgm(k + 1) && !tainted[k + 1]
                && !qore_immediate_caller_pgm_restricted(frame_pgm(k + 1), foreign)
                && (!origin_untrusted || qore_immediate_caller_pgm_is_library_module(frame_pgm(k + 1)))) {
            ++k;
        }
        info.trusted_frame = static_cast<int64>(n - k);
    }
    return 0;
}

QoreProgram* qore_get_calling_program() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    // code compiled in another Program than the one it runs in is the code of the Program that compiled it, also for
    // the module code that it calls: it is the nearest code that is not a module's (qore#7202)
    if (qore_foreign_code_counts(td, mib, nullptr)) {
        return const_cast<QoreProgram*>(td->runtime_po_state.code_pgm);
    }
    return const_cast<QoreProgram*>(qore_get_nearest_non_module_program(td, mib));
}

QoreProgram* qore_get_information_calling_program() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return nullptr;
    }
    // the borrower of a host Program called for it (qore#7678); none if no Program of the borrower was identified, so
    // that no Program's information is given (fails closed)
    if (const ThreadData::LentProgramInfo* lpi = qore_lent_program_record(td)) {
        return const_cast<QoreProgram*>(lpi->borrower);
    }
    return const_cast<QoreProgram*>(qore_get_nearest_non_module_program(td, qore_get_caller_module_init_barrier(td)));
}

void QoreLentProgramInfoHelper::init(QoreProgram* target, ExceptionSink* xsink) {
    ThreadData* t = thread_data.get();
    if (!t) {
        return;
    }
    // the code of a Program that is not a module's and is not restricted from external information, with no other
    // source of restrictions on the thread, may read external information: decided on the Program alone, as
    // qore_caller_may_read_external_info() would decide it, without the walk (the common case of trusted code
    // calling a Program; see runtime_no_external_info())
    {
        const QoreProgram* cur = t->current_pgm;
        if (cur && !qore_program_is_module_inline(cur) && !t->runtime_po_state.caller_restrictions
                && !t->runtime_po_state.code_pgm && !t->sandbox_provenance && t->capability_frames.empty()
                && t->sandbox_policy_barrier_ctx.empty() && t->lent_program_info.empty()
                && !qore_program_private::getParseOptions(*cur).hasAny(QoreParseOptions(PO_NO_EXTERNAL_INFO))) {
            // the predicate above is a copy of what qore_caller_may_read_external_info() decides for such code
            assert(qore_caller_may_read_external_info());
            return;
        }
    }
    // decided in the context of the code that calls the Program, before the call switches to it
    if (qore_caller_may_read_external_info()) {
        return;
    }
    // a Program restricted from external information answers for itself as restricted, with its own temporary
    // directory; one that has none (a Program that module code created for restricted code, which took its
    // restrictions, but no directory, as the module may keep it for all of its callers; qore#7860) gives the
    // borrower's directory, as a host Program does, so that code cannot go back to the platform default through it
    if (qore_program_private::getParseOptions(*target).hasAny(QoreParseOptions(PO_NO_EXTERNAL_INFO))
            && qore_program_private::get(*target)->hasTempDir()) {
        return;
    }
    // the borrower's Program, or nullptr if none is on the stack (module code that runs for the borrower): the call is
    // recorded all the same, and gives no Program's information (fails closed)
    const QoreProgram* borrower = qore_get_information_calling_program();
    if (borrower && borrower == target) {
        return;
    }
    try {
        t->lent_program_info.push_back({target, borrower});
    } catch (std::bad_alloc&) {
        // the call is refused: without the record, the Program would answer for the host (fails closed)
        xsink->outOfMemory();
        return;
    }
    if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
        qore_lent_program_info_used.store(true, std::memory_order_relaxed);
    }
    td = t;
    tgt = target;
}

void QoreLentProgramInfoHelper::pop() {
    assert(td && !td->lent_program_info.empty() && td->lent_program_info.back().target == tgt);
    td->lent_program_info.pop_back();
}

bool qore_caller_restricts_terminal_io() {
    ThreadData* td = thread_data.get();
    // before the library is initialized, only the embedding application runs
    if (!td) {
        return false;
    }
    // the terminal is the host's: when trusted host code (a Program that is not sandboxed and may use the terminal) is
    // the nearest code that is not a module's, the output is the host's choice, also under an object or callback that
    // restricted code created, whose provenance does not apply then; the restrictions of the modules on the way still
    // do; otherwise the caller is checked as for any domain, provenance included (qore#7140)
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(td);
    const QoreProgram* host = qore_get_nearest_non_module_program(td, mib);
    // code compiled in another Program than the one it runs in is never trusted host code (qore#7202)
    if (host && !qore_foreign_code_counts(td, mib, nullptr) && !qore_program_is_sandboxed(host)
            && !qore_program_private::getParseOptions(*host).hasAny(QoreParseOptions(PO_NO_TERMINAL_IO))) {
        return qore_get_caller_domain_restrictions(td, mib).hasAny(QoreParseOptions(PO_NO_TERMINAL_IO));
    }
    return qore_caller_restricts_domain(QDOM_TERMINAL_IO);
}

int64 qore_caller_denied_user_domains(int64 domain) {
    const QoreParseOptions dom = QoreParseOptions(domain) & qore_restricting_domain_options();
    ThreadData* td = thread_data.get();
    if (!dom || !td) {
        return QDOM_DEFAULT;
    }
    return (qore_get_calling_code_restrictions(td) & dom).getLo();
}

bool qore_caller_may_load_native_code() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return true;
    }
    // A library initialization barrier changes who owns the module's state. It does not authorize a native file
    // selected by an outer caller. A trusted host build is the boundary for both loader and Program-switch records.
    size_t depth = td->module_init_barriers.size();
    for (; depth; --depth) {
        const auto& barrier = td->module_init_barriers[depth - 1];
        if (barrier.build) {
            break;
        }
        if (!barrier.caller_may_select_native_file
                || (barrier.native_file_policy && !barrier.native_file_policy->getUncontrolledApiPolicy())) {
            return false;
        }
    }
    if (td->native_load_restriction && td->native_load_restriction->getBarrierDepth() >= depth) {
        return false;
    }
    // a host grant does not lend the loading of native code (UNCONTROLLED_API is not among the domains that it lends,
    // see qore_get_calling_code_restrictions()), and the initialization of library module code does not either (the
    // loader's decision is recorded with its barrier above) (qore#6844)
    return !qore_caller_denied_user_domains(QDOM_UNCONTROLLED_API)
        && qore_thread_sandbox_allows_uncontrolled_apis(false);
}

//! returns the functional-domain restrictions of the code that creates an object or call reference now (qore#6520)
/** The restrictions that a check of a declared domain would apply to the creating code: those of a sandboxed caller,
    of the calling code, and of the objects and call references whose code runs; not looked up past a module
    initialization barrier, as the initialization of a library module creates its state for nobody
*/
static QoreParseOptions qore_get_creation_origin_restrictions(ThreadData* td) {
    // the same rule as a check of the creating code's domains: trusted code that creates an object inside a host grant
    // does not record the lent restrictions of the code that established it (qore#6844); an object created by the
    // code of a host Program called for a borrower restricted from external information is the host's: the marker of
    // the call is not recorded with it (qore#7693)
    return qore_get_calling_code_restrictions_by_walk(td, true);
}

//! returns the ID of the current Program of the thread, or QORE_NO_PROGRAM_ID
static qore_program_id_t qore_current_program_id(ThreadData* td) {
    QoreProgram* pgm = td->current_pgm ? td->current_pgm : td->call_program_context;
    return pgm ? pgm->getProgramId() : QORE_NO_PROGRAM_ID;
}

qore_program_id_t qore_caller_owner_program_id() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return QORE_NO_PROGRAM_ID;
    }
    // library code that code that is not trusted loaded, while it is initialized, and a module that it loads under a
    // lift: the Program of that code
    if (!td->module_init_barriers.empty()) {
        const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
        if (mib.lift || mib.loader_untrusted) {
            return mib.loader_pgm_id;
        }
    }
    return qore_current_program_id(td);
}

bool qore_module_init_untrusted_loader() {
    ThreadData* td = thread_data.get();
    if (!td || td->module_init_barriers.empty()) {
        return false;
    }
    const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    return !mib.lift && mib.loader_untrusted;
}

bool qore_module_init_library() {
    // the initialization of a compiled module whose own load is not library code is not that of library code, also
    // when library code that loads it is initialized (qore#7361)
    if (qore_module_load_untrusted_aot_init()) {
        return false;
    }
    ThreadData* td = thread_data.get();
    return td && !td->module_init_barriers.empty() && !td->module_init_barriers.back().lift;
}

void qore_module_init_set_program(const QoreProgram* pgm) {
    // nor is its Program that of the library module whose initialization the thread is in (qore#7361)
    if (qore_module_load_untrusted_aot_init()) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (!td || td->module_init_barriers.empty()) {
        return;
    }
    ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    // the first library Program created under the barrier is the module's; a trusted build's barrier is not a module
    // initialization, so a Program created directly under it is not a module's
    if (!mib.lift && !mib.build && !mib.module_pgm) {
        mib.module_pgm = pgm;
    }
}

//! returns true if only module code runs on the thread above the module initialization barrier \a mib
/** That is, no code of a Program that is not a module's was called while the module is initialized (code that the
    module's initialization calls back, such as a listener or an object of the caller's): the walk of
    qore_get_caller_domain_restrictions() reaches the barrier without finding such a Program
*/
static bool qore_module_init_runs_only_module_code(ThreadData* td, const ThreadData::ModuleInitBarrier& mib) {
    const QoreProgram* pgm = td->current_pgm;
    if (pgm && !qore_program_is_library_module(pgm) && (td->current_pgm_ctx != mib.ctx || pgm != mib.pgm)) {
        return false;
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (ch == mib.ctx || ch->getOldContext() == mib.ctx) {
            return true;
        }
        const QoreProgram* old_pgm = ch->getOldProgram();
        if (old_pgm && !qore_program_is_library_module(old_pgm)) {
            return false;
        }
    }
    // the barrier was set with no program context on the stack
    return !mib.ctx;
}

void qore_module_init_unset_program(const QoreProgram* pgm) {
    ThreadData* td = thread_data.get();
    if (!pgm || !td || td->module_init_barriers.empty()) {
        return;
    }
    ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    if (mib.module_pgm == pgm) {
        mib.module_pgm = nullptr;
    }
}

bool qore_module_init_closure_creation(const QoreProgram* pgm) {
    ThreadData* td = thread_data.get();
    if (!pgm || !td || td->module_init_barriers.empty()) {
        return false;
    }
    const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    // only the code of the library module that is being initialized, not code of another Program that runs while it
    // is initialized (the loader's, or another module's), and only if no such code called the module's code that
    // creates the closure: code that the initialization calls back must not get closures of the module made for it
    return !mib.lift && mib.module_pgm == pgm
        && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module
        && qore_module_init_runs_only_module_code(td, mib);
}

QoreSandboxManager* qore_module_init_lift_manager_ref() {
    ThreadData* td = thread_data.get();
    if (!td || td->module_init_barriers.empty()) {
        return nullptr;
    }
    const ThreadData::ModuleInitBarrier& mib = td->module_init_barriers.back();
    if (!mib.lift || !mib.loader_manager) {
        return nullptr;
    }
    mib.loader_manager->ref();
    return mib.loader_manager;
}

int qore_sandbox_check_program_isolation(QoreProgram* pgm, ExceptionSink* xsink, const char* operation) {
    ThreadData* td = thread_data.get();
    if (!td || !td->sandbox_budgets.currentIsolation()) {
        return 0;
    }
    QoreSandboxManager* own_ptr;
    QoreSandboxManager* creator_ptr;
    qore_program_private::get(*pgm)->getSandboxManagerRefs(own_ptr, creator_ptr);
    ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
    ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
    for (const QoreSandboxManager* sm : {*own, *creator}) {
        if (!sm) {
            continue;
        }
        if (const std::string* domain = td->sandbox_budgets.isolationRefuses(sm)) {
            const std::string* caller = td->sandbox_budgets.currentIsolation()->callerDomain();
            // the operation names what is refused (parsing, committing, accessing a Program); a mixed value is named
            // as such (see qore_isolation_domain_is_mixed())
            auto name = [] (const std::string* d) -> const char* {
                return !d ? "" : (qore_isolation_domain_is_mixed(*d) ? "(more than one)" : d->c_str());
            };
            if (xsink) {
                xsink->raiseException("SANDBOX-ISOLATION-ERROR", "%s: a Program of isolation domain '%s' cannot be "
                    "used in a trusted build that sandboxed code of isolation domain '%s' called", operation,
                    name(domain), name(caller));
            }
            return -1;
        }
    }
    return 0;
}

bool qore_sandbox_isolation_active() {
    ThreadData* td = thread_data.get();
    return td && td->sandbox_budgets.currentIsolation();
}

QoreProgram* qore_take_module_container(const QoreObject* obj, QoreProgram* pgm, ExceptionSink* xsink) {
    assert(obj && pgm);
    // another tenant's Program is not used as the container of a module in a trusted build that a tenant called;
    // checked before the container is taken from its object, which deletes the object (qore#6536)
    if (qore_sandbox_check_program_isolation(pgm, xsink, "accessing a Program")) {
        return nullptr;
    }
    // taking the container deletes the object: refused for an object that the current code may not delete (qore#6842)
    if (qore_check_object_delete(*obj, "take over", xsink)) {
        return nullptr;
    }
    QoreObject* o = const_cast<QoreObject*>(obj);
#ifdef DEBUG
    // tests hold the take-over here, after the binding of the arguments, to delete the object meanwhile
    if (qore_dbg_program_take_over_hook_t hook = qore_dbg_program_take_over_hook.load(std::memory_order_acquire)) {
        hook(*o, 2);
    }
#endif
    // the reference that the object held is the caller's now; held here until the object is deleted, so that it is
    // released if the deletion throws
    ReferenceHolder<QoreProgram> rv(reinterpret_cast<QoreProgram*>(o->getAndClearPrivateData(CID_PROGRAM, xsink)),
        xsink);
    if (!rv) {
        if (!*xsink) {
            xsink->raiseException("OBJECT-ALREADY-DELETED", "the Program object given as the container of a module "
                "has already been deleted");
        }
        return nullptr;
    }
    o->doDelete(xsink);
    return rv.release();
}

const std::string* qore_sandbox_build_caller_domain() {
    ThreadData* td = thread_data.get();
    const QoreSandboxIsolation* iso = td ? td->sandbox_budgets.currentIsolation() : nullptr;
    return iso ? iso->callerDomain() : nullptr;
}

bool qore_sandbox_isolation_refused_slow() {
    return qore_sandbox_check_isolation(nullptr, "") != 0;
}

int qore_sandbox_check_isolation(ExceptionSink* xsink, const char* operation) {
    return qore_sandbox_check_isolation(thread_data.get(), xsink, operation);
}

int qore_sandbox_check_isolation(void* thread_data_ptr, ExceptionSink* xsink, const char* operation) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    if (!td || !td->sandbox_budgets.isIsolationRefused()) {
        return 0;
    }
    if (xsink) {
        td->sandbox_budgets.raiseIsolation(xsink, operation);
    }
    return -1;
}

QoreTrustedBuildChargeHelper::QoreTrustedBuildChargeHelper(QoreProgram* creator, QoreSandboxManager* callers)
        : callers(callers) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    QoreSandboxManager* own_ptr = nullptr;
    QoreSandboxManager* creator_ptr = nullptr;
    if (creator) {
        qore_program_private::get(*creator)->getSandboxManagerRefs(own_ptr, creator_ptr);
    }
    ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
    ReferenceHolder<QoreSandboxManager> creator_sm(creator_ptr, nullptr);
    try {
        td->sandbox_budgets.suspendCharge(callers);
    } catch (std::bad_alloc&) {
        return;
    }
    // the code of other tenants does not run in the build (qore#6536); a build whose isolation cannot be recorded is
    // not established, and the call fails
    try {
        td->sandbox_budgets.setIsolation(callers, *own, *creator_sm);
    } catch (std::bad_alloc&) {
        td->sandbox_budgets.resumeCharge();
        return;
    }
    started = true;
    tid = td->tid;
    // the creator's sandboxes, entered as ProgramThreadCountContextHelper enters them: a budget of the creator's
    // call below the floor (its own code called the capability) is charged again, else a budget is started; a budget
    // that cannot be recorded fails the build at its next cancellation point (see QoreSandboxBudgetStack::lose())
    if (own) {
        td->sandbox_budgets.enterBuildOwn(tid, *own, this);
    }
    if (creator_sm) {
        td->sandbox_budgets.enterBuildOwn(tid, *creator_sm, this);
    }
}

QoreTrustedBuildChargeHelper::~QoreTrustedBuildChargeHelper() {
    if (started) {
        ThreadData* td = thread_data.get();
        // the frames entered for the creator are above the floor and on the top of the stack again
        td->sandbox_budgets.leave(tid, this);
        td->sandbox_budgets.resumeCharge();
    }
    if (callers) {
        callers->deref(nullptr);
    }
}

QoreModuleInitSandboxBarrierHelper::QoreModuleInitSandboxBarrierHelper(const QoreTrustedBuildTag& tag) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    // a trusted loader: nothing below the barrier is the loader's, as for library code that trusted code loads
    try {
        td->module_init_barriers.push_back({td->current_pgm_ctx, td->current_pgm, td->sandbox_provenance,
            td->sandbox_context, td->inherited_sandbox_context, false, false, nullptr, QORE_NO_PROGRAM_ID, true,
            nullptr, tag.creator});
        td->module_init_barriers.back().seq = ++td->grant_seq;
        td->module_init_barriers.back().pch_count = td->programContextSaveCount();
        td->module_init_barriers.back().foreign_entries = td->foreign_code_entries.size();
        pushed = true;
    } catch (std::bad_alloc&) {
        // fail closed: no application Program is found for module code while it is active
        ++td->module_init_barrier_unrecorded;
        unrecorded = true;
    }
}

QoreModuleStateInitMarker::QoreModuleStateInitMarker() : td(thread_data.get()) {
    if (td) {
        prev_seq = td->module_init_seq;
        td->module_init_seq = ++td->grant_seq;
    }
}

QoreModuleStateInitMarker::~QoreModuleStateInitMarker() {
    if (td) {
        assert(td == thread_data.get());
        assert(td->module_init_seq > prev_seq);
        td->module_init_seq = prev_seq;
    }
}

QoreModuleInitSandboxBarrierHelper::QoreModuleInitSandboxBarrierHelper(bool active, bool library_dependency) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    if (active) {
        // the code that loads the library module, which nested loads are checked for (see
        // qore_caller_is_untrusted_module_loader(): any sandbox, qore#7745, and restricted code below module code,
        // qore#7860)
        const bool caller_untrusted = qore_caller_is_untrusted_module_loader();
        // and trusted code that loads it for a restricted target Program of a parse or module load in another Program,
        // whose restrictions the walk counted (qore#7908): the module is loaded for that Program's code
        const bool target_untrusted = !caller_untrusted && qore_switch_target_is_untrusted_module_loader();
        const bool untrusted = caller_untrusted || target_untrusted;
        // and whether it is restricted as well, for the rules that restrict what code may do (qore#7737): also when
        // only the walk of the restrictions of the calling code finds restricted code (below module code, qore#7860),
        // so that the loads that the initialization makes see it behind the barrier; fails closed
        bool restricted = target_untrusted;
        if (caller_untrusted) {
            restricted = qore_caller_is_restricted_or_untrusted();
            if (!restricted) {
                QoreParseOptions restrictions;
                bool lock;
                restricted = qore_caller_program_creation_restrictions_intern(restrictions, lock, true)
                    || !!restrictions;
            }
        }
        try {
            ReferenceHolder<QoreSandboxManager> owner(untrusted ? qore_caller_sandbox_ref() : nullptr, nullptr);
            // A nested initializer can have additional managers of its own. Keep their live composition as well
            // as the original denial, so a later decision observes revocations during initialization.
            ReferenceHolder<QoreSandboxManager> policy(find_thread_sandbox_manager_ref_intern(), nullptr);
#ifdef DEBUG
            // the allocation of the record fails here: the references above are released while unwinding
            if (td->dbg_module_init_barrier_record_failures > 0) {
                --td->dbg_module_init_barrier_record_failures;
                throw std::bad_alloc();
            }
#endif
            td->module_init_barriers.push_back({td->current_pgm_ctx, td->current_pgm, td->sandbox_provenance,
                td->sandbox_context, td->inherited_sandbox_context, false, untrusted, owner.operator->(),
                untrusted ? qore_caller_owner_program_id() : QORE_NO_PROGRAM_ID, false, nullptr, nullptr,
                qore_caller_may_load_native_code(), policy.operator->()});
            td->module_init_barriers.back().seq = ++td->grant_seq;
            td->module_init_barriers.back().loader_restricted = restricted;
            td->module_init_barriers.back().pch_count = td->programContextSaveCount();
            td->module_init_barriers.back().foreign_entries = td->foreign_code_entries.size();
            owner.release();
            policy.release();
            pushed = true;
        } catch (std::bad_alloc&) {
            record_failed = true;
            // fail closed: no application Program is found for module code while it is active
            ++td->module_init_barrier_unrecorded;
            unrecorded = true;
        }
        return;
    }
    // a module that is not library code, loaded while library code that code that is not trusted loaded is
    // initialized: it is governed by the sandbox of that code; not a dependency of a library AOT module that its
    // compiled code requires before its initialization, which the library module's barrier covers (qore#6874)
    if (td->module_init_barriers.empty() || library_dependency) {
        return;
    }
    const ThreadData::ModuleInitBarrier& top = td->module_init_barriers.back();
    if (top.lift || !top.loader_untrusted) {
        return;
    }
    QoreSandboxManager* sm = top.loader_manager;
    if (sm) {
        sm->ref();
    }
    const qore_program_id_t pgm_id = top.loader_pgm_id;
    const bool loader_restricted = top.loader_restricted;
    try {
        td->module_init_barriers.push_back({td->current_pgm_ctx, td->current_pgm, td->sandbox_provenance,
            td->sandbox_context, td->inherited_sandbox_context, true, true, sm, pgm_id, false, nullptr, nullptr,
            top.caller_may_select_native_file});
        td->module_init_barriers.back().seq = ++td->grant_seq;
        td->module_init_barriers.back().loader_restricted = loader_restricted;
        td->module_init_barriers.back().pch_count = td->programContextSaveCount();
        td->module_init_barriers.back().foreign_entries = td->foreign_code_entries.size();
        pushed = true;
    } catch (std::bad_alloc&) {
        if (sm) {
            sm->deref(nullptr);
        }
        // without the lift, the module would be initialized as library code
        record_failed = true;
    }
}

QoreModuleInitSandboxBarrierHelper::~QoreModuleInitSandboxBarrierHelper() {
    if (unrecorded) {
        ThreadData* td = thread_data.get();
        assert(td && td->module_init_barrier_unrecorded);
        --td->module_init_barrier_unrecorded;
        return;
    }
    if (!pushed) {
        return;
    }
    ThreadData* td = thread_data.get();
    assert(td && !td->module_init_barriers.empty());
    ReferenceHolder<QoreSandboxManager> owner(td->module_init_barriers.back().loader_manager, nullptr);
    ReferenceHolder<QoreSandboxManager> policy(td->module_init_barriers.back().native_file_policy, nullptr);
    td->module_init_barriers.pop_back();
}

#ifdef DEBUG
QoreSandboxManager* qore_dbg_find_thread_sandbox_manager_ref(qore_program_id_t* pgm_id) {
    return find_thread_sandbox_manager_ref_intern(pgm_id);
}

void qore_dbg_fail_next_module_init_barrier_records(int count) {
    ThreadData* td = thread_data.get();
    if (td) {
        td->dbg_module_init_barrier_record_failures = count > 0 ? count : 0;
    }
}

unsigned qore_dbg_module_init_barrier_unrecorded() {
    ThreadData* td = thread_data.get();
    return td ? td->module_init_barrier_unrecorded : 0;
}
#endif

QoreModuleLifecycleBarrierHelper::QoreModuleLifecycleBarrierHelper() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    try {
        td->module_lifecycle_barrier_ctx.push_back(td->current_pgm_ctx);
        pushed = true;
    } catch (std::bad_alloc&) {
        // fail closed: no application frame is used while it is active
        ++td->module_lifecycle_unrecorded;
    }
}

QoreModuleLifecycleBarrierHelper::~QoreModuleLifecycleBarrierHelper() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    if (pushed) {
        assert(!td->module_lifecycle_barrier_ctx.empty());
        td->module_lifecycle_barrier_ctx.pop_back();
    } else {
        assert(td->module_lifecycle_unrecorded);
        --td->module_lifecycle_unrecorded;
    }
}

bool qore_reflection_has_module_caller(const QoreProgram* caller, const QoreProgram* target,
        ExceptionSink* xsink, const QoreClass* cls) {
    ThreadData* td = thread_data.get();
    if (!td || td->module_lifecycle_unrecorded) {
        return false;
    }
    // the walk does not look beyond the innermost module lifecycle barrier
    const ProgramThreadCountContextHelper* barrier_ctx = td->module_lifecycle_barrier_ctx.empty()
        ? nullptr : td->module_lifecycle_barrier_ctx.back();
    bool found_caller = td->current_pgm == caller;
    unsigned iterations = 0;
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (++iterations % 100 == 0 && qore_check_cancel(xsink, "checking reflection module callers")) {
            return false;
        }
        if (barrier_ctx && ch == barrier_ctx) {
            return false;
        }
        const QoreProgram* pgm = ch->getOldProgram();
        if (!pgm) {
            continue;
        }
        if (!found_caller) {
            found_caller = pgm == caller;
            continue;
        }
        if (pgm == target) {
            return true;
        }
        if (!pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
            QoreParseOptions restricting = QoreParseOptions(QDOM_ALL)
                & ~QoreParseOptions::POSITIVE_OPTIONS & ~QoreParseOptions(QDOM_IN_MODULE);
            QoreParseOptions positive = QoreParseOptions(QDOM_ALL) & QoreParseOptions::POSITIVE_OPTIONS;
            QoreParseOptions app_po = pgm->getParseOptions();
            QoreParseOptions target_po = target->getParseOptions();
            // The module chain runs for this application Program: if it restricts no domain that the target user
            // module allows and allows every explicitly-allowed domain that the target allows, the modules act with
            // its privileges.  A module Program inherits the options of the Program that loaded it first, so a
            // library module loaded before its application enabled injection (DataProvider in Qorus) lacks
            // explicitly-allowed domains that a module loaded afterwards has; its application has them
            if (target_po.hasAny(QoreParseOptions(PO_IN_MODULE)) && !((app_po & restricting) & ~target_po)
                    && !((target_po & positive) & ~app_po)) {
                return true;
            }
            // Importing a public module class authorizes calls to that class, not arbitrary execution in the
            // module's Program. Builtins and classes merely handed over from unrelated Programs do not qualify.
            if (!cls || cls->isSystem() || !cls->isModulePublic() || cls->getSourceProgram() != target
                    || !target_po.hasAny(QoreParseOptions(PO_IN_MODULE))) {
                return false;
            }
            if ((app_po & restricting) & ~target_po) {
                return false;
            }
            const QoreClass* imported = pgm->findClass(cls->getPath(), xsink);
            return !*xsink && imported && imported->getID() == cls->getID()
                && imported->getSourceProgram() == target;
        }
    }
    return false;
}

const QoreProgram* qore_reflection_get_module_application_program(const QoreProgram* caller,
        ExceptionSink* xsink) {
    // fail closed: nullptr (no application Program) unless library module code is called by an application Program
    // on this thread now
    ThreadData* td = thread_data.get();
    if (!td || !caller) {
        return nullptr;
    }
    // module code that runs for no application: a module's init or del closure (module lifecycle barrier), or the
    // initialization of library module code (module initialization barrier), also if a barrier could not be
    // recorded; the Program that loads a module does not call its initialization on its own behalf
    if (td->module_lifecycle_unrecorded || td->module_init_barrier_unrecorded
            || !td->module_init_barriers.empty()) {
        return nullptr;
    }
    // only library module code acts for its caller: a module that is not library code (one loaded by its path) is
    // calling code itself (see qore_program_is_library_module())
    if (!qore_program_is_library_module(caller)
            || !caller->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
        return nullptr;
    }
    // the same walk as qore_reflection_has_module_caller(): from the captured caller outwards through the contexts
    // of library module code only, never beyond the innermost module lifecycle barrier; the application is the
    // nearest Program that is not a module's, and is taken from the thread's call chain only, never from a value
    const ProgramThreadCountContextHelper* barrier_ctx = td->module_lifecycle_barrier_ctx.empty()
        ? nullptr : td->module_lifecycle_barrier_ctx.back();
    bool found_caller = td->current_pgm == caller;
    unsigned iterations = 0;
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (++iterations % 100 == 0 && qore_check_cancel(xsink, "checking reflection module callers")) {
            return nullptr;
        }
        if (barrier_ctx && ch == barrier_ctx) {
            return nullptr;
        }
        const QoreProgram* pgm = ch->getOldProgram();
        if (!pgm) {
            continue;
        }
        if (!found_caller) {
            found_caller = pgm == caller;
            continue;
        }
        if (!pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
            return pgm;
        }
        // module code between the caller and the application that is not library code is calling code
        if (!qore_program_is_library_module(pgm)) {
            return nullptr;
        }
    }
    // no application Program on the thread's call chain: module code that a thread that module code started runs,
    // or that the embedding application calls
    return nullptr;
}

//! Returns the policy manager of the code (referenced), without the confinements of the thread, or nullptr
/** In debug builds, nullptr while a debug hook drops the policy of the thread (dbg_sandbox_drop_policy(), #6942)
*/
static QoreSandboxManager* find_thread_base_policy_ref() {
    QoreSandboxManager* sm = find_thread_sandbox_manager_ref_intern(nullptr, true);
#ifdef DEBUG
    sm = qore_sandbox_dbg_filter_policy(sm);
#endif
    return sm;
}

QoreSandboxManager* qore_find_thread_sandbox_base_policy_manager_ref() {
    return find_thread_base_policy_ref();
}

QoreSandboxManager* qore_find_thread_sandbox_policy_manager_ref() {
    // no manager exists, also no confinement: none governs the code (qore#7374); the caller's fail-closed rule
    // (issue #6942) refuses only the code of a Program that has a manager, which none has yet
    if (qore_no_sandbox_manager_seen()) {
        return nullptr;
    }
    ReferenceHolder<QoreSandboxManager> base(find_thread_base_policy_ref(), nullptr);
    ThreadData* td = thread_data.get();
    if (!td || td->fs_confinements.empty()) {
        return base.release();
    }
    // the policy of the code fails closed before the confinements are combined with it (issue #6942): a confinement
    // restricts only the file system, so on its own it would allow the rest to code whose policy cannot be resolved
    if (!base) {
        base = qore_sandbox_policy_fail_closed(nullptr);
    }
    // the confinements of the calls on the thread restrict every policy check made in them (qore#7821), except under
    // a barrier established inside the call (see ThreadData::fs_confinements)
    std::vector<QoreSandboxManager*> managers;
    managers.reserve(td->fs_confinements.size() + 1);
    managers.push_back(base.operator->());
    for (const ThreadData::FsConfinement& c : td->fs_confinements) {
        if (c.policy_barriers == td->sandbox_policy_barrier && c.trusted_policy_depth == td->trusted_policy_depth
                && c.module_init_barriers == td->module_init_barriers.size()) {
            managers.push_back(c.sm);
        }
    }
    if (managers.size() == 1) {
        return base.release();
    }
    return QoreSandboxComposition::combine(managers);
}

int qore_push_fs_confinement(QoreSandboxManager* sm) {
    assert(sm);
    ThreadData* td = thread_data.get();
    if (!td) {
        return -1;
    }
    try {
        td->fs_confinements.push_back({sm, td->sandbox_policy_barrier, td->trusted_policy_depth,
            td->module_init_barriers.size()});
    } catch (std::bad_alloc&) {
        return -1;
    }
    sm->ref();
    return 0;
}

void qore_pop_fs_confinement() {
    ThreadData* td = thread_data.get();
    assert(td && !td->fs_confinements.empty());
    QoreSandboxManager* sm = td->fs_confinements.back().sm;
    td->fs_confinements.pop_back();
    sm->deref(nullptr);
}

int qore_push_sandbox_policy_barrier() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return -1;
    }
    // record the boundary first: if it cannot be recorded, no barrier is established, and the caller's policy
    // continues to apply
    try {
        td->sandbox_policy_barrier_ctx.push_back(td->current_pgm_ctx);
    } catch (std::bad_alloc&) {
        return -1;
    }
    try {
        td->sandbox_policy_barrier_snapshots.push_back({td->runtime_po_state.caller_restrictions_gen,
            td->thread_caller_restrictions_gen, td->call_program_context, ++td->grant_seq,
            td->foreign_code_entries.size()});
    } catch (std::bad_alloc&) {
        td->sandbox_policy_barrier_ctx.pop_back();
        return -1;
    }
    ++td->sandbox_policy_barrier;
    assert(td->sandbox_policy_barrier == td->sandbox_policy_barrier_ctx.size());
    return 0;
}

//! Returns true if a sandboxed Program was entered on the thread, innermost first; sets \a pgm_id to its ID if given
static bool thread_has_sandboxed_program(ThreadData* td, qore_program_id_t* pgm_id = nullptr) {
    if (qore_program_is_sandboxed(td->current_pgm)) {
        if (pgm_id) {
            *pgm_id = td->current_pgm->getProgramId();
        }
        return true;
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        if (qore_program_is_sandboxed(ch->getOldProgram())) {
            if (pgm_id) {
                *pgm_id = ch->getOldProgram()->getProgramId();
            }
            return true;
        }
    }
    return false;
}

//! Returns true if the thread's work that no sandboxed code on its call stack runs for runs for no application
/** The work of a thread that module code started can serve every caller of the module, so it runs for no application
    (qore#7010), as does the host code that it calls, and the work that it hands off: a thread that it starts, a task
    that it submits, an operation that it submits (QoreSandboxContext::app_id, qore#7148).  The work of an operation or
    a task that the thread continues has the context of its submitter instead.
*/
static bool thread_work_for_no_app(ThreadData* td) {
    // a continued context decides only if it has a sandbox: one that keeps only the isolation of a trusted build does
    // not hide the context that the thread started with
    if (td->sandbox_context && (td->sandbox_context->manager || td->sandbox_context->policy_manager)) {
        return td->sandbox_context->app_id == QORE_NO_PROGRAM_ID;
    }
    const QoreSandboxContext* ctx = td->inherited_sandbox_context;
    return ctx && (ctx->app_id == QORE_NO_PROGRAM_ID
        || (ctx == td->thread_start_sandbox_context && ctx->capturer_module));
}

QoreSandboxContext::QoreSandboxContext(bool capture_budgets) {
    ThreadData* td = thread_data.get();
    // a continuation of work that the module cleanup runs is part of the cleanup (see qore_close_module_programs())
    module_cleanup_delegate = capture_budgets && qore_module_cleanup_delegation();
    ReferenceHolder<QoreSandboxManager> current(find_thread_sandbox_manager_ref_intern(&pgm_id), nullptr);
    assert(!current || pgm_id);
    // fails closed (issue #6942): a capture of code that a policy governs whose policy cannot be resolved has a policy
    // that denies every access
    ReferenceHolder<QoreSandboxManager> policy(
        qore_sandbox_policy_fail_closed(find_thread_base_policy_ref()), nullptr);
    ReferenceHolder<QoreSandboxManager> provenance(find_thread_provenance_ref(false), nullptr);
    ReferenceHolder<QoreSandboxManager> provenance_policy(find_thread_provenance_ref(true), nullptr);
    if (pgm_id) {
        program_ids.push_back(pgm_id);
    }
    if (td) {
        for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
            const auto& ids = frame->getContext()->program_ids;
            program_ids.insert(program_ids.end(), ids.begin(), ids.end());
        }
        const auto* ctx = td->sandbox_context ? td->sandbox_context : td->inherited_sandbox_context;
        if (ctx) {
            program_ids.insert(program_ids.end(), ctx->program_ids.begin(), ctx->program_ids.end());
        }
    }
    std::sort(program_ids.begin(), program_ids.end());
    program_ids.erase(std::unique(program_ids.begin(), program_ids.end()), program_ids.end());
    // the code that captures the context runs in a sandboxed Program (see skip_inherited_for_creator())
    capturer_sandboxed = td && qore_program_private::isSandboxed(td->current_pgm);
    capturer_module = td && td->current_pgm && qore_program_is_module(td->current_pgm);
    // the application that the capturing code acts for, which the work that continues the context acts for
    // (qore#7148); only where a sandbox governs the code, as only such work is restricted to an application
    if (td && (current || policy || provenance || provenance_policy)) {
        app_id = qore_aio_caller_app_id(1);
    }
    // nothing but the sandbox inherited from the code that started the thread governs the capturing code (see
    // qore_scope_creator_is_sandboxed()); only possible with such a sandbox, or a context that has the property
    // already, so the common capture of sandboxed code does not look it up
    if (current && td) {
        bool possible = skip_inherited_for_creator(td) || (td->sandbox_context && td->sandbox_context->inherited_only);
        for (const auto* frame = td->sandbox_provenance; !possible && frame; frame = frame->getPrevious()) {
            possible = frame->getContext()->inherited_only;
        }
        if (possible && !qore_program_private::isSandboxed(td->current_pgm)) {
            inherited_only = !qore_scope_creator_is_sandboxed();
        }
    }
    // the budgets and the isolation are referenced last, after everything else that can throw, as the destructor does
    // not run then; capture() itself references nothing unless it succeeds, and the managers are still held above
    if (capture_budgets && td) {
        td->sandbox_budgets.capture(budgets);
        in_build = td->sandbox_budgets.inBuild();
        // the work that continues on another thread runs for the capturing code (qore#6844)
        caller_restrictions = qore_get_calling_code_restrictions(td);
        lent_to_restrictions = qore_get_lent_to_restrictions(td);
        // and as part of the lent Program call that it runs in, if any (qore#7693)
        if (const ThreadData::LentProgramInfo* lpi = qore_lent_program_record(td)) {
            lent = true;
            lent_target = lpi->target;
            lent_borrower = lpi->borrower;
            if (lent_target) {
                const_cast<QoreProgram*>(lent_target)->depRef();
            }
            if (lent_borrower) {
                const_cast<QoreProgram*>(lent_borrower)->depRef();
            }
        }
        // and continues its work (qore#7010)
        work_gen = td->work_gen;
    }
    // the capturing code is restricted or acts for restricted code (qore#7737): recorded, as the managers alone do not
    // tell it (the code of a trusted, governed, sandbox that runs for restricted code is restricted); looked up only
    // where a sandbox or a sandboxed Program is involved, as code that neither governs is not restricted; fails closed
    if (td && (current || policy || provenance || provenance_policy || td->sandboxed_caller
            || thread_stack_has_sandboxed_program(td)
            || (td->sandbox_context && td->sandbox_context->restricted)
            || (td->inherited_sandbox_context && td->inherited_sandbox_context->restricted)
            || [td]() -> bool {
                for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
                    if (frame->getContext()->restricted) {
                        return true;
                    }
                }
                return false;
            }())) {
        restricted = qore_caller_is_restricted();
    }
    manager = current.release();
    policy_manager = policy.release();
    provenance_manager = provenance.release();
    provenance_policy_manager = provenance_policy.release();
    if (capture_budgets && td) {
        isolation = td->sandbox_budgets.currentIsolation();
        if (isolation) {
            isolation->ref();
        }
    }
}

QoreSandboxContext::QoreSandboxContext(const QoreSandboxContext* src, ModuleCleanupWork kind)
        : module_cleanup_delegate(true), module_cleanup_work(true),
        module_cleanup_canceled(kind == ModuleCleanupWork::Canceled) {
    copyGoverning(src);
}

void QoreSandboxContext::copyGoverning(const QoreSandboxContext* src) {
    if (!src) {
        return;
    }
    // the properties of the capture that decide how the sandbox governs the work (see
    // qore_scope_creator_is_sandboxed())
    inherited_only = src->inherited_only;
    capturer_sandboxed = src->capturer_sandboxed;
    capturer_module = src->capturer_module;
    restricted = src->restricted;
    app_id = src->app_id;
    // copied first, as they can throw std::bad_alloc; the references below are taken only after that
    program_ids = src->program_ids;
    budgets = src->budgets;
    pgm_id = src->pgm_id;
    // a continuation of code in a trusted build stays one, and keeps the restrictions of the code that created it
    in_build = src->in_build;
    origin_restrictions = src->origin_restrictions;
    program_creation = src->program_creation;
    work_gen = src->work_gen;
    isolation = src->isolation;
    if (isolation) {
        isolation->ref();
    }
    caller_restrictions = src->caller_restrictions;
    lent_to_restrictions = src->lent_to_restrictions;
    caller_program_creation = src->caller_program_creation;
    // the steps of the operation are still raised for its submitter (qore#7232)
    origin_sandboxed = src->origin_sandboxed;
    origin_pgm_id = src->origin_pgm_id;
    for (QoreSandboxCallBudget* budget : budgets) {
        budget->ref();
    }
    manager = src->manager;
    if (manager) {
        manager->ref();
    }
    policy_manager = src->policy_manager;
    if (policy_manager) {
        policy_manager->ref();
    }
    provenance_manager = src->provenance_manager;
    if (provenance_manager) {
        provenance_manager->ref();
    }
    provenance_policy_manager = src->provenance_policy_manager;
    if (provenance_policy_manager) {
        provenance_policy_manager->ref();
    }
}

QoreSandboxContext::~QoreSandboxContext() {
    if (lent_target) {
        const_cast<QoreProgram*>(lent_target)->depDeref();
    }
    if (lent_borrower) {
        const_cast<QoreProgram*>(lent_borrower)->depDeref();
    }
    qore_sandbox_budgets_deref(budgets);
    if (isolation) {
        isolation->deref();
    }
    if (manager) {
        manager->deref(nullptr);
    }
    if (policy_manager) {
        policy_manager->deref(nullptr);
    }
    if (provenance_manager) {
        provenance_manager->deref(nullptr);
    }
    if (provenance_policy_manager) {
        provenance_policy_manager->deref(nullptr);
    }
}

QoreParseOptions qore_creation_origin_restrictions() {
    ThreadData* td = thread_data.get();
    return td ? qore_get_creation_origin_restrictions(td) : QoreParseOptions();
}

QoreParseOptions qore_creation_origin_for(const QoreProgram* code_pgm, bool spans) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return QoreParseOptions();
    }
    // the code of a Program that is not a module's (the creating Program's own, or the host's that it imported) runs
    // with that Program on the stack, which decides for it (qore#6844); not so for the code of a module, whose Program
    // does not decide for the code that calls it (see qore_get_caller_domain_restrictions())
    if (code_pgm && !spans && !qore_program_is_module_inline(code_pgm)) {
        return QoreParseOptions();
    }
    return qore_get_creation_origin_restrictions(td);
}

//! returns true if the code that creates an object now is the code of a Program that is not a module's (the host's,
//! whose objects can be lent), or runs in a method of a lent object (a nested lending) (qore#7052)
/** Objects that module code creates in its initialization (library code or not, see QoreModuleStateInitMarker), or
    for no Program (the shared state of the library), are not lent by anybody: their methods are checked against
    their callers as before
*/
static bool qore_creation_by_lending_code(ThreadData* td, bool& in_lent_method, const QoreProgram*& lent_pgm) {
    // the innermost mark of a module's load and initialization, library code or not (QoreModuleStateInitMarker): it
    // stands for the innermost module initialization barrier too, as every barrier is set by a
    // QoreModuleInitSandboxBarrierHelper, whose mark is set just before it (qore#7870)
    const uint64_t init_seq = td->module_init_seq;
    assert(!qore_get_caller_module_init_barrier(td) || init_seq + 1 >= qore_get_caller_module_init_barrier(td)->seq);
    // inside a method of a lent object: what it creates is lent as it is, unless a module (library code or not) is
    // initialized inside the method (its first load): the state that the initialization creates belongs to nobody
    const ThreadData::CapabilityFrame* cf = qore_get_innermost_capability_frame(td);
    if (cf && cf->snapshot.seq > init_seq) {
        in_lent_method = true;
        lent_pgm = cf->code_pgm;
        return true;
    }
    // (the outputs are set on each path, so that the lent method's path, which sets them as above, does not store them
    // twice)
    in_lent_method = false;
    lent_pgm = nullptr;
    // the load and initialization of a module creates the module's state for nobody: library code, and a module that
    // is not library code (one loaded by its path, or found through a module path that a Program added) that code that
    // is not restricted loaded: what it creates is the module's state, which every Program that requires the module
    // reaches, not an object that the loading code gives to anybody (qore#7870); also under the barrier of a trusted
    // build, whose helper sets the mark as well
    if (init_seq) {
        return false;
    }
    if (td->current_pgm && !qore_program_is_module_inline(td->current_pgm)) {
        return true;
    }
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
        const QoreProgram* old_pgm = ch->getOldProgram();
        if (old_pgm && !qore_program_is_module_inline(old_pgm)) {
            return true;
        }
    }
    return td->call_program_context && !qore_program_is_module_inline(td->call_program_context);
}

bool qore_trusted_build_hides_nothing() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return true;
    }
    // what the barrier of a trusted build hides from the code that it runs (see QoreModuleInitSandboxBarrierHelper):
    // a sandboxed caller that a parse or module load recorded, the sandbox that governs the calling code or that it
    // acts for (fails closed: also if it cannot be resolved), the restrictions of the calling code that what the code
    // creates would record (see qore_get_creation_origin_restrictions()), also those that a lent method masks (see
    // qore_get_lent_to_restrictions()), and the code that lends what it creates (see qore_creation_by_lending_code()):
    // under the barrier nothing that the builder creates is a capability
    if (td->sandboxed_caller) {
        return false;
    }
    // any governing sandbox, not only a restricting one (qore#7737): the barrier also hides the interrupts, limits and
    // creation provenance of a trusted (governed) sandbox, which a builder run without it would attach to the
    // process-shared value (qorus#1209); whether the value is process-shared at all follows the restricted
    // classification (QoreLazySharedBase)
    if (qore_caller_sandbox_state_intern(nullptr, false)) {
        return false;
    }
    if (!qore_get_calling_code_restrictions(td).empty() || !qore_get_lent_to_restrictions(td).empty()) {
        return false;
    }
    bool in_lent_method;
    const QoreProgram* lent_pgm;
    return !qore_creation_by_lending_code(td, in_lent_method, lent_pgm);
}

//! The provenance of a creation in a detached call (qore#7745): see qore_capture_sandbox_provenance()
/** With \a origin, the contexts also record the restrictions for the Programs that the object's methods create
    (qore#7039), also with \a carried (qore#8023); \a module_code for an object of a module's class (see
    qore_resolve_program_creation_record())
*/
static QoreSandboxContext* qore_capture_detached_provenance(const QoreSandboxDetachHelper& detach,
        QoreParseOptions origin, QoreSandboxContext** undetached, bool module_code, bool carried) {
    // released unless returned or handed over, also when an allocation below fails
    struct ContextHolder {
        QoreSandboxContext* ctx;
        ~ContextHolder() {
            if (ctx) {
                ctx->deref();
            }
        }
    } full{new QoreSandboxContext(false)};
    full.ctx->origin_restrictions = origin;
    // the restrictions for the Programs that the object's methods create, as outside of a detached call
    if (origin || carried) {
        qore_record_program_creation_restrictions(*full.ctx, module_code);
    }
    // restricted code, or code that acts for it (also if that cannot be told: the context is then restricted, see
    // QoreSandboxContext::restricted), and code with restrictions of its own record their provenance as outside of a
    // detached call: restricted provenance is never left out
    if (full.ctx->restricted || origin) {
        QoreSandboxContext* rv = full.ctx;
        full.ctx = nullptr;
        return rv;
    }
    QoreSandboxManager* QoreSandboxContext::* const slots[] = {
        &QoreSandboxContext::manager,
        &QoreSandboxContext::policy_manager,
        &QoreSandboxContext::provenance_manager,
        &QoreSandboxContext::provenance_policy_manager,
    };
    bool omitted = false;
    bool kept = false;
    for (auto slot : slots) {
        if (QoreSandboxManager* sm = full.ctx->*slot) {
            if (detach.omits(sm)) {
                omitted = true;
            } else {
                kept = true;
            }
        }
    }
    // no manager that the detached call leaves out: as outside of it
    if (!omitted) {
        QoreSandboxContext* rv = full.ctx;
        full.ctx = nullptr;
        return rv;
    }
    ContextHolder stripped{nullptr};
    // another manager, which governs code that the detached call called (another Program with its own trusting
    // manager, the governed Program of SandboxManager::callGoverned()), is kept with the rest of the context; and the
    // restrictions for the Programs that the object's methods create are never left out (qore#8023)
    if (kept || full.ctx->program_creation.carries()) {
        stripped.ctx = new QoreSandboxContext(false);
        stripped.ctx->origin_restrictions = origin;
        stripped.ctx->program_creation = full.ctx->program_creation;
        for (auto slot : slots) {
            QoreSandboxManager*& sm = stripped.ctx->*slot;
            if (sm && detach.omits(sm)) {
                sm->deref(nullptr);
                sm = nullptr;
            }
        }
    }
    if (undetached) {
        *undetached = full.ctx;
        full.ctx = nullptr;
    }
    QoreSandboxContext* rv = stripped.ctx;
    stripped.ctx = nullptr;
    return rv;
}

QoreSandboxDetachHelper::QoreSandboxDetachHelper(const QoreSandboxContext* c) : ctx(c) {
    if (ctx) {
        ctx->ref();
    }
    // the managers are flattened before the helper is pushed, as this can throw std::bad_alloc: the destructor does not
    // run then
    struct Guard {
        const QoreSandboxContext*& ctx;
        bool done = false;
        ~Guard() {
            if (!done && ctx) {
                ctx->deref();
                ctx = nullptr;
            }
        }
    } guard{ctx};
    if (ctx) {
        for (const QoreSandboxManager* sm : {ctx->manager, ctx->policy_manager, ctx->provenance_manager,
                ctx->provenance_policy_manager}) {
            if (!sm) {
                continue;
            }
            if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
                managers.insert(managers.end(), members->begin(), members->end());
            } else {
                managers.push_back(sm);
            }
        }
    }
    guard.done = true;
    ThreadData* td = thread_data.get();
    if (td && !managers.empty()) {
        previous = td->sandbox_detach;
        td->sandbox_detach = this;
        pushed = true;
    }
}

QoreSandboxDetachHelper::~QoreSandboxDetachHelper() {
    if (pushed) {
        ThreadData* td = thread_data.get();
        assert(td && td->sandbox_detach == this);
        td->sandbox_detach = previous;
    }
    if (ctx) {
        ctx->deref();
    }
}

bool QoreSandboxDetachHelper::omitsOne(const QoreSandboxManager* sm) const {
    for (const QoreSandboxDetachHelper* h = this; h; h = h->previous) {
        if (std::find(h->managers.begin(), h->managers.end(), sm) != h->managers.end()) {
            return true;
        }
    }
    return false;
}

bool QoreSandboxDetachHelper::omits(const QoreSandboxManager* sm) const {
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        // a composition is left out only if every member is: one with another sandbox keeps governing
        return std::all_of(members->begin(), members->end(), [this](const QoreSandboxManager* m) {
            return omitsOne(m);
        });
    }
    return omitsOne(sm);
}

QoreSandboxContext* qore_capture_sandbox_provenance(const QoreProgram* code_pgm, bool spans, bool* capability,
        QoreSandboxContext** undetached, bool builtin_class, bool* lent_state) {
    // no provenance is recorded where neither a sandbox nor restrictions of the creating code are found: restricted
    // code always has one of them (a restricting manager, or the context or frame that recorded it, which carries a
    // manager in practice), so restricted code is not looked up here, which would cost every unsandboxed creation a
    // walk (qore#7737)
    // Check before allocating: the common unsandboxed object/callback needs no context storage.
    ReferenceHolder<QoreSandboxManager> manager(qore_find_thread_sandbox_manager_ref(), nullptr);
    // the restrictions of the code that creates an object whose code runs where that code is not on the stack
    // (qore#6520, qore#6844): also an object of a builtin class, whose methods run builtin code that is not the
    // creating code's: a builtin method that checks its caller when it runs, called later by other code (trusted code
    // under a host grant, for example), applies them as for an object of a module's class (qore#7039)
    // (no lookup in a process in which no Program ever had a restriction: no code is restricted then, see
    // qore_program_restrictions_seen; an object of a builtin class that unrestricted code creates costs nothing more)
    QoreParseOptions origin = code_pgm ? qore_creation_origin_for(code_pgm, spans) : QoreParseOptions();
    // (builtin_class is set only once a Program ever had a restriction, see qore_program_restrictions_seen: an object
    // that unrestricted code creates in a process with no restricted code costs nothing more)
    if (builtin_class && !origin) {
        origin = qore_creation_origin_restrictions();
    }
    // an object of module code that code without restrictions creates is a capability: its methods can do what they
    // do for whoever it is lent to; a sandbox that governed the creating code still governs it (qore#7052)
    // (the loading of native code is never lent: a restriction of it is recorded with the object, and does not keep
    // it from being a capability, as it does not keep a lent object's method from lending the other domains)
    // (only an object that the host's code, or a method of a lent object, creates is lent, see
    // qore_creation_by_lending_code(); in a method of a lent object, the creating code's restrictions of the domains
    // that are not lent are recorded with the object, which keeps them, so only those that are lent must be absent)
    // outside a lent method, nothing that is created under a host grant (a policy barrier, also that of a system-policy
    // capability, whose code runs for the host that created it) is lent: an object that trusted code creates there
    // for restricted code would make the grant outlive itself
    // the conditions that both cases require come first, so that the stack is looked at only for an object that can
    // be lent: its class's code is a module's (or spans Programs), and its creator is not restricted from what is lent
    // (they also decide whether the object's state is lent state, which code restricted from a lent domain does not
    // read as a whole: what the creating code may use, also in an object that is not a capability, such as one of
    // another module's class that a lent method creates, or one created under a host grant; qore#7983)
    const bool lendable = code_pgm && (qore_program_is_module_inline(code_pgm) || spans)
        && !(origin & QoreParseOptions(QORE_GRANT_LENT_DOMAINS));
    if (lent_state) {
        *lent_state = lendable;
    }
    if (capability && !lendable) {
        *capability = false;
    } else if (capability) {
        ThreadData* td = thread_data.get();
        bool in_lent_method;
        const QoreProgram* lent_pgm;
        // (in a lent method, only an object of a class of the lent method's own module (its code's Program): an
        // object of another module's class, or of a class that the caller supplies, is not lent by a factory that the
        // lent method calls with a class name from its caller, which would mint a capability of that class)
        *capability = td && code_pgm && qore_creation_by_lending_code(td, in_lent_method, lent_pgm)
            && (in_lent_method ? (code_pgm == lent_pgm && qore_program_is_module_inline(code_pgm))
                : (qore_program_is_module_inline(code_pgm) || spans))
            && (in_lent_method ? !(origin & QoreParseOptions(QORE_GRANT_LENT_DOMAINS))
                : (!(origin & ~QoreParseOptions(QDOM_UNCONTROLLED_API))
                    && td->sandbox_policy_barrier_snapshots.empty()));
    }
    // the restrictions for the creation of Programs that the thread carries count for the Programs that the creating
    // code creates, also if it has no restrictions of its own, and so for those that the object's methods create where
    // that code is not on the stack (qore#8023): for the objects whose origin is looked up above
    // (the process flag first: nothing more is looked up while no Program ever had a restriction)
    const bool carried = qore_program_restrictions_seen.load(std::memory_order_relaxed) && !origin
        && (code_pgm ? (spans || qore_program_is_module_inline(code_pgm)) : builtin_class)
        && qore_thread_carries_program_creation_seen();
    if (!manager && !origin && !carried) {
        return nullptr;
    }
    // in a detached call, the trusting managers that governed its caller are left out (qore#7745); looked up only for a
    // creation that found a manager
    if (manager) {
        ThreadData* td = thread_data.get();
        if (td && td->sandbox_detach) {
            return qore_capture_detached_provenance(*td->sandbox_detach, origin, undetached, !!code_pgm, carried);
        }
    }
    std::unique_ptr<QoreSandboxContext> ctx(new QoreSandboxContext(false));
    ctx->origin_restrictions = origin;
    // the restrictions for the Programs that the object's methods create, as for its creating code: those of an object
    // of a builtin class, and of a module's class, whose methods run where the creating code is not on the stack
    // (qore#7039)
    // (an object of a module's class, or one whose class spans Programs, runs module code: see
    // qore_resolve_program_creation_record())
    if (origin || carried) {
        qore_record_program_creation_restrictions(*ctx, !!code_pgm);
    }
    return ctx.release();
}

//! sets \a rec to a record that was not made, with every restriction that a walk that leaves nothing out finds
//! (qore#8023)
/** The restrictions recorded with a record count when it was not made, but not those that it would have found beyond
    them (the restrictions that the thread carries, the Programs deeper on the call stack): they count through
    QoreProgramCreationRecord::full (fails closed); the walk looks nothing up, allocates nothing and cannot fail
*/
static void qore_unresolved_program_creation_record(QoreProgramCreationRecord& rec, bool module_code) noexcept {
    QoreParseOptions full;
    QoreParseOptions restrictions;
    bool lock;
    // (cannot fail: nothing is looked up or allocated)
    qore_caller_program_creation_restrictions_intern(restrictions, lock, false, false, nullptr, module_code, &full);
    rec = QoreProgramCreationRecord();
    rec.full = full;
}

bool qore_thread_carries_program_creation_seen() {
    // (only called once a Program ever had a restriction, see qore_thread_carries_program_creation())
    const ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // what the walk of the creation of a Program finds, with its barriers: the initialization of library module code
    // (and the code of a trusted build) does not run for the code that loads the module or calls the capability, so
    // what it counts below the barrier does not count (see qore_caller_program_creation_restrictions_intern())
    const ThreadData::ModuleInitBarrier* mib = qore_get_caller_module_init_barrier(const_cast<ThreadData*>(td));
    // the restrictions of the code that started the thread or submitted its work, and the thread's own record
    if (!mib && (td->thread_caller_restrictions || td->thread_lent_to_restrictions
            || td->runtime_po_state.caller_restrictions || td->thread_program_creation.carries())) {
        return true;
    }
    // the records of the objects and call references whose code runs on the thread now
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        if (mib && frame == mib->provenance) {
            break;
        }
        const QoreSandboxContext* ctx = frame->getContext();
        if (ctx->program_creation.carries() || ctx->origin_restrictions) {
            return true;
        }
    }
    // the Programs on the call stack, as the creation of a Program finds them (restricted code that calls code without
    // restrictions of its own)
    // only the Programs entered on the thread are on the stack (the common case of code that creates objects): their
    // own restrictions, as the walk below finds them then
    if (!td->runtime_po_state.code_pgm && td->foreign_code_entries.empty() && !td->restricted_caller
            && td->module_init_barriers.empty()) {
        const QoreParseOptions restricting = qore_restricting_domain_options();
        auto restricted = [&restricting] (const QoreProgram* pgm) -> bool {
            return pgm && !qore_program_is_library_module(pgm)
                && !!(qore_program_private::getParseOptions(*pgm) & restricting);
        };
        if (restricted(td->current_pgm) || restricted(td->call_program_context)) {
            return true;
        }
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
            if (restricted(ch->getOldProgram())) {
                return true;
            }
        }
        return false;
    }
    // the walk of the creation of a Program that leaves nothing out: it looks nothing up and cannot fail
    QoreParseOptions restrictions;
    QoreParseOptions full;
    bool lock;
    qore_caller_program_creation_restrictions_intern(restrictions, lock, false, false, nullptr, false, &full);
    return !!full;
}

int qore_resolve_program_creation_record(QoreProgramCreationRecord& rec, bool module_code) {
    try {
        // the epoch is read before the walk: a change of the restrictions made meanwhile changes it, so the
        // exemptions are checked again when the record is used (see QoreProgramCreationRecord::holds())
        int64 epoch = qore_restriction_epoch();
        QoreParseOptions restrictions;
        QoreParseOptions full;
        bool lock;
        QoreProgramCreationExemptionList exempt;
        // no lock is recorded: the creation of a Program decides it from the restrictions that it finds then
        if (qore_caller_program_creation_restrictions_intern(restrictions, lock, false, false, &exempt,
                module_code, &full)) {
            qore_unresolved_program_creation_record(rec, module_code);
            return -1;
        }
        std::shared_ptr<const QoreProgramCreationExemptionList> list;
        if (!exempt.empty()) {
            // each Program once
            std::sort(exempt.begin(), exempt.end(), [] (const QoreProgramCreationExemption& a,
                    const QoreProgramCreationExemption& b) {
                return a.id < b.id || (a.id == b.id && a.module_code < b.module_code);
            });
            exempt.erase(std::unique(exempt.begin(), exempt.end()), exempt.end());
            list = std::make_shared<const QoreProgramCreationExemptionList>(std::move(exempt));
        }
        // nothing below can throw
        rec.restrictions = restrictions;
        rec.full = full | restrictions;
        rec.set = true;
        rec.epoch = list ? epoch : 0;
        rec.exempt = std::move(list);
        return 0;
    } catch (std::bad_alloc&) {
        // not recorded: the restrictions recorded with it count, with all that a walk that leaves nothing out finds
        // (fails closed)
        qore_unresolved_program_creation_record(rec, module_code);
        return -1;
    }
}

void qore_record_program_creation_restrictions(QoreSandboxContext& ctx, bool module_code) {
    // not resolved: the origin restrictions count (fails closed)
    qore_resolve_program_creation_record(ctx.program_creation, module_code);
}

void QoreProgramCreationRecord::record(const QoreParseOptions& caller, const QoreParseOptions& lent_to) {
    *this = QoreProgramCreationRecord();
    // also for code without restrictions of its own on a thread that carries restrictions for the creation of
    // Programs, which count for the Programs that that code creates there, and so for those that the threads, work
    // and callbacks that it starts or submits create (qore#8023)
    if (!caller && !lent_to && !qore_thread_carries_program_creation()) {
        return;
    }
    // a record of module code (a thread or work that module code starts or submits, which runs module code) counts
    // the restrictions of a Program whose calls of module code pass them on, as the module code does (see
    // qore_resolve_program_creation_record()); not resolved: the restrictions of the code count (fails closed)
    ThreadData* td = thread_data.get();
    qore_resolve_program_creation_record(*this,
        td && td->current_pgm && qore_program_is_module_inline(td->current_pgm));
}

bool QoreProgramCreationRecord::holds() const {
    if (!set) {
        return false;
    }
    // nothing left out
    if (!exempt) {
        return true;
    }
#ifdef DEBUG
    // a check that fails, as if a Program could not be looked up (tests)
    if (qore_dbg_take_failure(dbg_fail_program_creation_checks)) {
        return false;
    }
#endif
    // nothing changed since the exemptions held
    if (qore_restriction_epoch() == epoch) {
        return true;
    }
    // each Program left out must still be one that may lift the restrictions of its children, as when the record was
    // made: not gone, still with PO_NO_CHILD_PO_RESTRICTIONS, not restricted sandboxed code now, and for module code
    // not sandboxed (see qore_resolve_program_creation_record()); fails closed
    for (const QoreProgramCreationExemption& e : *exempt) {
        QoreProgram* pgm = qore_program_private::getReferencedProgram(e.id);
        if (!pgm) {
            return false;
        }
        bool still = (qore_program_private::getParseOptions(*pgm) & PO_NO_CHILD_PO_RESTRICTIONS)
            && !qore_program_restricted_state(pgm)
            && !(e.module_code && qore_program_private::isSandboxed(pgm));
        pgm->deref();
        if (!still) {
            return false;
        }
    }
    return true;
}

QoreProgramCreationRecord QoreProgramCreationRecord::mergeOrNone(const QoreProgramCreationRecord& a,
        const QoreParseOptions& a_fallback, const QoreProgramCreationRecord& b, const QoreParseOptions& b_fallback) {
    try {
        return merge(a, a_fallback, b, b_fallback);
    } catch (std::bad_alloc&) {
        // not made: with no exemption, the restrictions recorded with both count, and all that both records found,
        // which those need not include (QoreProgramCreationRecord::full; qore#8023); nothing below can throw
        QoreProgramCreationRecord rv;
        rv.full = a.full | a.restrictions | a_fallback | b.full | b.restrictions | b_fallback;
        return rv;
    }
}

QoreProgramCreationRecord QoreProgramCreationRecord::merge(const QoreProgramCreationRecord& a,
        const QoreParseOptions& a_fallback, const QoreProgramCreationRecord& b, const QoreParseOptions& b_fallback) {
#ifdef DEBUG
    if (qore_dbg_take_failure(dbg_fail_program_creation_merges)) {
        throw std::bad_alloc();
    }
#endif
    QoreProgramCreationRecord rv;
    // a record that was not made gives the restrictions recorded with it and all that it found (qore#8023)
    rv.restrictions = (a.set ? a.restrictions : (a_fallback | a.full))
        | (b.set ? b.restrictions : (b_fallback | b.full));
    // and the merged record, when it does not hold, all that either found
    rv.full = rv.restrictions | a.full | b.full | a_fallback | b_fallback;
    rv.set = true;
    const QoreProgramCreationRecord* ea = a.set && a.exempt ? &a : nullptr;
    const QoreProgramCreationRecord* eb = b.set && b.exempt ? &b : nullptr;
    if (ea && eb) {
        std::shared_ptr<QoreProgramCreationExemptionList> list = std::make_shared<QoreProgramCreationExemptionList>(
            *ea->exempt);
        list->insert(list->end(), eb->exempt->begin(), eb->exempt->end());
        rv.exempt = std::move(list);
        // the older one: the exemptions of both are known to hold only while neither changed
        rv.epoch = std::min(ea->epoch, eb->epoch);
    } else if (ea || eb) {
        rv.exempt = (ea ? ea : eb)->exempt;
        rv.epoch = (ea ? ea : eb)->epoch;
    }
    return rv;
}

//! Adds the sandbox managers that \a ctx records to \a managers: the members of a composition, or the manager
static void qore_add_sandbox_context_managers(const QoreSandboxContext& ctx,
        std::vector<const QoreSandboxManager*>& managers) {
    for (const QoreSandboxManager* sm : {ctx.manager, ctx.policy_manager, ctx.provenance_manager,
            ctx.provenance_policy_manager}) {
        if (!sm) {
            continue;
        }
        if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
            managers.insert(managers.end(), members->begin(), members->end());
        } else {
            managers.push_back(sm);
        }
    }
}

bool qore_sandbox_owner_rules_apply(const QoreSandboxManager& sm) {
    // only a sandbox at the enforcement level of tenant isolation isolates the objects of its code from other code
    return sm.getEnforcementLevel() == QSEL_TENANT_ISOLATION;
}

bool qore_sandbox_current_code_created(const QoreSandboxContext* creation, bool owned) {
    try {
        // the sandboxes that govern the current code, as they would be recorded for an object that it created now
        // (qore_capture_sandbox_provenance())
        // held until the managers are compared, also when an allocation below fails, so that the context is
        // released and the managers that it references stay alive while they are compared
        struct ContextHolder {
            QoreSandboxContext* ctx;
            ~ContextHolder() {
                ctx->deref();
            }
        } current{new QoreSandboxContext(false)};
        std::vector<const QoreSandboxManager*> current_managers;
        qore_add_sandbox_context_managers(*current.ctx, current_managers);
        // sandboxed code that no manager governs: fails closed
        if (current_managers.empty()) {
            return false;
        }
        // only the managers at the enforcement level of tenant isolation decide; code that only code-safety sandboxes
        // govern owns every object, as trusted code does
        current_managers.erase(std::remove_if(current_managers.begin(), current_managers.end(),
            [](const QoreSandboxManager* sm) { return !qore_sandbox_owner_rules_apply(*sm); }),
            current_managers.end());
        if (current_managers.empty()) {
            return true;
        }
        // an object that no sandbox owns (one that trusted code created, also for a sandboxed caller)
        if (!owned || !creation) {
            return false;
        }
        std::vector<const QoreSandboxManager*> creation_managers;
        qore_add_sandbox_context_managers(*creation, creation_managers);
        for (const QoreSandboxManager* sm : current_managers) {
            if (std::find(creation_managers.begin(), creation_managers.end(), sm) == creation_managers.end()) {
                return false;
            }
        }
        return true;
    } catch (std::bad_alloc&) {
        // the sandboxes cannot be compared: fails closed
        return false;
    }
}

bool qore_caller_created_object(const QoreObject& obj) {
    if (!qore_caller_is_sandboxed()) {
        return true;
    }
    const QoreSandboxContext* owner = qore_object_private::get(obj)->getSandboxOwner();
    return qore_sandbox_current_code_created(owner, owner);
}

QoreSandboxContext* qore_sandbox_transfer_owner_context(const QoreSandboxContext* creation) {
    if (!creation) {
        return nullptr;
    }
    try {
        // the sandboxes that govern the current code, as qore_sandbox_current_code_created() captures them; released
        // unless returned, also when an allocation below fails
        struct ContextHolder {
            QoreSandboxContext* ctx;
            ~ContextHolder() {
                if (ctx) {
                    ctx->deref();
                }
            }
        } current{new QoreSandboxContext(false)};
        std::vector<const QoreSandboxManager*> current_managers;
        qore_add_sandbox_context_managers(*current.ctx, current_managers);
        // only a sandbox at the enforcement level of tenant isolation owns objects: the caller must be governed by one
        current_managers.erase(std::remove_if(current_managers.begin(), current_managers.end(),
            [](const QoreSandboxManager* sm) { return !qore_sandbox_owner_rules_apply(*sm); }),
            current_managers.end());
        if (current_managers.empty()) {
            return nullptr;
        }
        // the object was created while the caller was served: its provenance names every such sandbox of the caller
        std::vector<const QoreSandboxManager*> creation_managers;
        qore_add_sandbox_context_managers(*creation, creation_managers);
        for (const QoreSandboxManager* sm : current_managers) {
            if (std::find(creation_managers.begin(), creation_managers.end(), sm) == creation_managers.end()) {
                return nullptr;
            }
        }
        current.ctx->origin_restrictions = creation->origin_restrictions;
        QoreSandboxContext* rv = current.ctx;
        current.ctx = nullptr;
        return rv;
    } catch (std::bad_alloc&) {
        // the sandboxes cannot be compared: fails closed
        return nullptr;
    }
}

#ifdef DEBUG
//! the number of calls of qore_sandbox_owned_creation_context() that fail as if no memory could be allocated
static std::atomic<int> dbg_fail_owned_creation_contexts{0};

void qore_dbg_fail_next_owned_creation_contexts(int count) {
    dbg_fail_owned_creation_contexts.store(count > 0 ? count : 0);
}

//! Returns true if a call of qore_sandbox_owned_creation_context() must fail (debug builds, for tests)
static bool qore_dbg_fail_owned_creation_context() {
    int count = dbg_fail_owned_creation_contexts.load();
    while (count > 0) {
        if (dbg_fail_owned_creation_contexts.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}
#endif

QoreSandboxContext* qore_sandbox_unrecorded_owner() {
    // static storage, constructed in place on first use without allocating (the owner is needed when an allocation
    // has failed) and never destroyed, so that the objects that exist at the exit of the process can still release it
    alignas(QoreSandboxContext) static unsigned char storage[sizeof(QoreSandboxContext)];
    static QoreSandboxContext* owner = new (storage) QoreSandboxContext(false, false,
        QoreSandboxContext::ModuleCleanupFlagsOnly::Flags);
    return owner;
}

QoreSandboxContext* qore_sandbox_owned_creation_context(const QoreSandboxContext* owner,
        const QoreSandboxContext* creation) {
    assert(owner && creation);
    // the owner that could not be recorded is not a context to copy: the new object takes it as well (fails closed)
    if (owner == qore_sandbox_unrecorded_owner()) {
        owner->ref();
        return const_cast<QoreSandboxContext*>(owner);
    }
    try {
#ifdef DEBUG
        if (qore_dbg_fail_owned_creation_context()) {
            throw std::bad_alloc();
        }
#endif
        std::vector<const QoreSandboxManager*> owner_managers;
        qore_add_sandbox_context_managers(*owner, owner_managers);
        std::vector<const QoreSandboxManager*> creation_managers;
        qore_add_sandbox_context_managers(*creation, creation_managers);
        // the managers are compared as a set, whatever slot names them: a manager that the owner names in another
        // slot than the creation does counts as named; and ownership follows the enforcement level of each manager
        // when it is checked, so a manager at code safety that this provenance names and that is later raised to
        // tenant isolation (SandboxManager::setEnforcementLevel()) owns the object with the others, as for any object
        // that it governs
        bool covered = std::all_of(creation_managers.begin(), creation_managers.end(),
            [&owner_managers](const QoreSandboxManager* sm) {
                return std::find(owner_managers.begin(), owner_managers.end(), sm) != owner_managers.end();
            });
        if (covered && owner->origin_restrictions == creation->origin_restrictions
                && owner->program_creation == creation->program_creation) {
            owner->ref();
            return const_cast<QoreSandboxContext*>(owner);
        }
        // released unless returned, also when an allocation below fails
        struct ContextHolder {
            QoreSandboxContext* ctx;
            ~ContextHolder() {
                if (ctx) {
                    ctx->deref();
                }
            }
        } rv{new QoreSandboxContext(owner, QoreSandboxContext::CopyGoverning::Copy)};
        // keeps the functional-domain restrictions of the creating code (qore#6520), and those for the Programs that
        // the object's builtin methods create (qore#7039), not the owner's
        rv.ctx->origin_restrictions = creation->origin_restrictions;
        rv.ctx->program_creation = creation->program_creation;
        if (!covered) {
            // the sandboxes that governed the creating code and that the owner does not name, such as one at the
            // enforcement level of code safety, keep governing the object: each slot takes the stricter of both
            std::pair<QoreSandboxManager**, QoreSandboxManager*> slots[] = {
                {&rv.ctx->manager, creation->manager},
                {&rv.ctx->policy_manager, creation->policy_manager},
                {&rv.ctx->provenance_manager, creation->provenance_manager},
                {&rv.ctx->provenance_policy_manager, creation->provenance_policy_manager},
            };
            for (auto& slot : slots) {
                if (!slot.second || *slot.first == slot.second) {
                    continue;
                }
                QoreSandboxManager* combined = QoreSandboxComposition::combine({*slot.first, slot.second});
                if (*slot.first) {
                    (*slot.first)->deref(nullptr);
                }
                *slot.first = combined;
            }
            std::vector<qore_program_id_t>& ids = rv.ctx->program_ids;
            ids.insert(ids.end(), creation->program_ids.begin(), creation->program_ids.end());
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        }
        QoreSandboxContext* ctx = rv.ctx;
        rv.ctx = nullptr;
        return ctx;
    } catch (std::bad_alloc&) {
        // the provenance cannot be made: the caller fails closed
        return nullptr;
    }
}

//! returns true if a provenance context is not applied again because the innermost frame applies it already
/** The same context as the innermost frame is not applied again, unless that frame is hidden: by a trusted policy
    boundary, or by a module initialization barrier (or a trusted build's construction barrier) set after it, below
    which the walk does not look (see visit_thread_provenance()), so that the provenance of an object or callback used
    under the barrier still governs it.

    Nor unless the frame was applied before the thread's latest switch between the code of different Programs: the
    code of another Program runs now, and the frame is applied again, so that it counts for that code's frame, as the
    caller walk of qore_get_immediate_caller() attributes provenance frames to the code that applied them (qore#7302);
    except for a call of an object's method by a method of the same object: the object's own code, whose frame the
    object's provenance was applied for already (the code that calls runs in a method of an object whose provenance is
    the context: each object has a context of its own, so it is the same object; a function that the method calls runs
    with no object)

    @param td the current thread's data
    @param previous the innermost provenance frame
    @param captured the context to apply
*/
static QORE_INTERN_NOINLINE bool qore_provenance_already_applied_slow(ThreadData* td,
        const QoreSandboxProvenanceHelper* previous, const QoreSandboxContext* captured);

static inline bool qore_provenance_already_applied(ThreadData* td, const QoreSandboxProvenanceHelper* previous,
        const QoreSandboxContext* captured) {
    // the usual case, a context other than the innermost one, decides at once; the rest is out of line
    return previous && previous->getContext() == captured
        && qore_provenance_already_applied_slow(td, previous, captured);
}

static bool qore_provenance_already_applied_slow(ThreadData* td, const QoreSandboxProvenanceHelper* previous,
        const QoreSandboxContext* captured) {
    const ThreadData::ModuleInitBarrier* mib = (td->module_init_barriers.empty()
        || td->module_init_barriers.back().lift) ? nullptr : &td->module_init_barriers.back();
    if ((td->trusted_policy_depth && previous == td->trusted_policy_boundary) || (mib && previous == mib->provenance)) {
        return false;
    }
    return previous != td->latestSwitchProvenance()
        || (td->current_obj && qore_object_private::get(*td->current_obj)->sandbox_provenance == captured);
}

void QoreSandboxProvenanceHelper::apply(QoreSandboxContext* captured) {
    assert(!context);
    if (!captured) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (!td || !QoreCallerSandboxHelper::applyProvenance(*this, td, captured)) {
        captured->deref();
    }
}

bool QoreCallerSandboxHelper::applyProvenance(QoreSandboxProvenanceHelper& helper, ThreadData* td,
        QoreSandboxContext* captured) {
    assert(!helper.context);
    assert(td && captured);
    QoreSandboxContext*& context = helper.context;
    const QoreSandboxProvenanceHelper*& previous = helper.previous;
    QoreSandboxProvenanceHelper* const self = &helper;
    context = captured;
    previous = td->sandbox_provenance;
    if (qore_provenance_already_applied(td, previous, captured)) {
        // not taken: the caller keeps its reference
        context = nullptr;
        return false;
    }
    td->sandbox_provenance = self;
    // code created under a sandbox with a time limit runs as a new call of that sandbox unless the thread is
    // already running one
    if (captured->manager) {
        td->sandbox_budgets.enter(td->tid, captured->manager, self);
    }
    if (captured->provenance_manager) {
        td->sandbox_budgets.enter(td->tid, captured->provenance_manager, self);
    }
    return true;
}

QoreSandboxProvenanceHelper::QoreSandboxProvenanceHelper(const QoreObject* object) {
    set(object);
}

// records the frame that \a frame applied for \a object (qore#7146); out of line and cold, so that the common path of
// QoreSandboxProvenanceHelper::set() (an object without provenance) keeps its code
[[gnu::noinline, gnu::cold]] static void qore_record_receiver_provenance(const QoreSandboxProvenanceHelper* frame,
        const QoreObject* object) {
    ThreadData* td = thread_data.get();
    try {
        td->receiver_provenance.emplace_back(frame, object);
    } catch (std::bad_alloc&) {
        // not recorded: the frame counts for its receiver too (fails closed)
    }
}

void QoreSandboxProvenanceHelper::set(const QoreObject* object) {
    if (object) {
        auto* captured = qore_object_private::get(*object)->sandbox_provenance;
        if (captured) {
            captured->ref();
            apply(captured);
            if (context) {
                qore_record_receiver_provenance(this, object);
            }
        }
    }
}

void qore_mark_serializing_receiver_frame(const QoreSandboxProvenanceHelper& frame) {
    // only a frame that the call applied: none if the innermost frame had the same context
    if (!frame.getContext()) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (td && !td->receiver_provenance.empty() && td->receiver_provenance.back().frame == &frame) {
        td->receiver_provenance.back().serializing = true;
    }
}

void qore_mark_builtin_receiver_frame(const QoreSandboxProvenanceHelper& frame) {
    // only a frame that the call applied: none if the innermost frame had the same context
    if (!frame.getContext()) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (td && !td->receiver_provenance.empty() && td->receiver_provenance.back().frame == &frame) {
        td->receiver_provenance.back().builtin_method = true;
    }
}

int QoreBuiltinOriginFrame::push(const QoreObject* self, ExceptionSink* xsink) {
    assert(!pushed);
    if (!self) {
        return 0;
    }
    QoreSandboxContext* ctx = qore_object_private::get(*self)->builtin_origin;
    if (!ctx) {
        return 0;
    }
    std::unique_ptr<QoreSandboxProvenanceHelper> frame;
    try {
        frame.reset(new QoreSandboxProvenanceHelper);
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the builtin origin of the receiver of a builtin method");
        return -1;
    }
    ctx->ref();
    frame->apply(ctx);
    // not applied: the thread runs with it already (see qore_provenance_already_applied())
    if (!frame->getContext()) {
        return 0;
    }
    qore_record_receiver_provenance(frame.get(), self);
    qore_mark_builtin_receiver_frame(*frame);
    frame.release();
    pushed = true;
    return 0;
}

void QoreBuiltinOriginFrame::pop() {
    ThreadData* td = thread_data.get();
    // the frame that push() pushed: the innermost one, with a builtin origin
    assert(td && td->sandbox_provenance && td->sandbox_provenance->getContext()
        && td->sandbox_provenance->getContext()->builtin_origin);
    // its destructor removes it from the thread
    delete td->sandbox_provenance;
}

bool qore_clear_serializing_receiver_frame(const QoreObject* receiver) {
    ThreadData* td = thread_data.get();
    if (receiver && td && !td->receiver_provenance.empty()) {
        ThreadData::ReceiverProvenance& rp = td->receiver_provenance.back();
        if (rp.serializing && rp.receiver == receiver && rp.frame == td->sandbox_provenance) {
            rp.serializing = false;
            return true;
        }
    }
    return false;
}

bool qore_receiver_caller_is_sandboxed(const QoreObject* receiver) {
    ThreadData* td = thread_data.get();
    if (receiver && td && td->sandbox_provenance && !td->receiver_provenance.empty()) {
        const ThreadData::ReceiverProvenance& rp = td->receiver_provenance.back();
        // as qore_receiver_caller_is_restricted(), for any sandboxed code (the owner rule of qore#7033 decides by it)
        if (rp.serializing && rp.frame == td->sandbox_provenance && rp.receiver == receiver) {
            return qore_caller_sandbox_state_intern(nullptr, false, rp.frame) != 0;
        }
    }
    return qore_caller_is_sandboxed();
}

bool qore_receiver_caller_is_restricted(const QoreObject* receiver) {
    ThreadData* td = thread_data.get();
    if (receiver && td && td->sandbox_provenance && !td->receiver_provenance.empty()) {
        const ThreadData::ReceiverProvenance& rp = td->receiver_provenance.back();
        // the innermost frame was applied by the call of the builtin method that serializes the receiver: it does not
        // count; restricted code as the restriction rules decide it (qore#7737); unknown (-1) counts (fails closed)
        if (rp.serializing && rp.frame == td->sandbox_provenance && rp.receiver == receiver) {
            return qore_caller_sandbox_state_intern(nullptr, true, rp.frame) != 0;
        }
    }
    return qore_caller_is_restricted();
}

QoreCallerSandboxHelper::QoreCallerSandboxHelper(const QoreProgram* target, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    if (!td || !target || target == td->current_pgm) {
        return;
    }
    barrier_depth = td->module_init_barriers.size();
    // the functional-domain restrictions of the caller: the parse or module load in the target Program switches to it
    // without a Program context, so that the caller's Programs are not on the call stack that
    // qore_caller_program_creation_restrictions() walks for the Programs created and the code parsed meanwhile
    // (qore#7860); fails closed: every restriction if the caller cannot be resolved
    {
        bool lock;
        if (qore_caller_program_creation_restrictions(caller_restrictions, lock)) {
            caller_restrictions = qore_restricting_domain_options();
        }
    }
    // A caller can restrict uncontrolled APIs through its parse options alone. Preserve its native-load
    // decision before the target Program takes its place, independently of whether it has a sandbox manager.
    const bool native_load_restricted = !qore_caller_may_load_native_code();
    if (qore_caller_is_sandboxed(&sandboxed_pgm_id)) {
        // decided before this record is pushed: an outer record of the caller is still the thread's
        restricted = qore_caller_has_restricted_code();
        // the application that the caller acts for, which the host's code that runs for it in the other Program acts
        // for (qore#7148): none for the work of a thread that module code started, for example
        // (qore_caller_is_sandboxed() returned true above)
        app_id = qore_aio_caller_app_id(1);
        previous = td->sandboxed_caller;
        td->sandboxed_caller = this;
        pushed = true;
        // the sandbox that governs the caller governs what runs for it in the target Program; a caller that no
        // sandbox governs (code of a Program that sandboxed code created, called by trusted code) is recorded only
        try {
            QoreSandboxContext* ctx = new QoreSandboxContext(false);
            if (ctx->manager || ctx->policy_manager || ctx->provenance_manager || ctx->provenance_policy_manager) {
                provenance.apply(ctx);
            } else {
                ctx->deref();
            }
        } catch (std::bad_alloc&) {
            // the caller cannot be governed: the call must fail
            assert(xsink);
            xsink->outOfMemory();
        }
    }
    // the thread's records of this object are linked last, after everything that can throw: a constructor that
    // throws runs no destructor, which would leave them pointing to this object
    if (native_load_restricted) {
        previous_native_load_restriction = td->native_load_restriction;
        td->native_load_restriction = this;
    }
    if (caller_restrictions) {
        previous_restricted = td->restricted_caller;
        td->restricted_caller = this;
        restrictions_pushed = true;
    }
    switch_target = target;
    switch_ctx = td->current_pgm_ctx;
    previous_switch = td->switch_helper;
    td->switch_helper = this;
}

QoreCallerSandboxHelper::~QoreCallerSandboxHelper() {
    ThreadData* td = thread_data.get();
    if (td && td->native_load_restriction == this) {
        td->native_load_restriction = previous_native_load_restriction;
    }
    if (pushed) {
        assert(td->sandboxed_caller == this);
        td->sandboxed_caller = previous;
    }
    if (restrictions_pushed) {
        assert(td->restricted_caller == this);
        td->restricted_caller = previous_restricted;
    }
    if (switch_target) {
        assert(td->switch_helper == this);
        td->switch_helper = previous_switch;
    }
}

QoreSandboxProvenanceHelper::QoreSandboxProvenanceHelper(const ResolvedCallReferenceNode* callback) {
    if (callback) {
        // a reference or closure without provenance records nothing; the recording is out of line (qore#7028)
        QoreSandboxContext* captured = qore_get_call_reference_provenance(callback);
        if (captured) {
            QoreCallerSandboxHelper::applyCallProvenance(*this, captured, callback);
        }
    }
}

#ifdef DEBUG
//! the number of the next call records that fail as if no memory could be allocated (debug builds, for tests)
static std::atomic<int> dbg_fail_call_site_records{0};

void qore_dbg_fail_next_call_site_records(int count) {
    dbg_fail_call_site_records.store(count > 0 ? count : 0);
}

//! Returns true if a call record must fail (debug builds, for tests)
static bool qore_dbg_fail_call_site_record() {
    int count = dbg_fail_call_site_records.load();
    while (count > 0) {
        if (dbg_fail_call_site_records.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}
#endif

//! Returns the Program that a call of \a callback enters: the Program that its user code runs in, whose builtin calls
//! record it (qore#7028, qore#8010, qore#8025)
/** A closure created in the code of a class runs in the source Program of that class (its class context), as a method
    does, and another closure in its own Program; a reference to a user function runs in the Program of the function,
    and one to a user method in the Program that defines the class of the method that a call runs (which is not the
    reference's or the object's Program for code that a Program inherited or imported from another one).  A call of a
    builtin (a reference to a builtin function, method or static method), whose own frame records the calling code's
    Program, of a method whose call can run a variant inherited from another class (the variant chosen, and so its
    Program, is known only when the call is dispatched), or of a callable whose code cannot be told, is taken to
    enter \a caller_pgm, so that none of its builtin calls is taken as an argument expression of the call
*/
static const QoreProgram* qore_call_entered_program(const ResolvedCallReferenceNode* callback,
        const QoreProgram* caller_pgm) {
    const QoreFunction* cf = callback->getFunction();
    if (!cf || !cf->hasUser() || cf->hasBuiltin()) {
        return caller_pgm;
    }
    if (callback->getType() == NT_RUNTIME_CLOSURE) {
        // a closure created in the code of a class runs in that class's source Program, as its methods do (see
        // qore_set_method_call_program_context()); the Program of the closure (the Program of its object for an object
        // closure) otherwise
        const qore_class_private* class_ctx = static_cast<const QoreClosureBase*>(callback)->getClassCtx();
        const QoreProgram* pgm = class_ctx ? class_ctx->cls->getSourceProgram() : nullptr;
        return pgm ? pgm : callback->getProgram();
    }
    // (without a dynamic_cast of the reference, which costs a type name comparison for the library's own classes)
    const QoreProgram* pgm;
    if (const QoreClass* cls = cf->getClass()) {
        // a call of a method that has variants of its ancestors can run one of them, whose Program is known only when
        // the call is dispatched: such a call is judged as a whole
        if (!cf->hasOnlyOwnVariants()) {
            return caller_pgm;
        }
        // the code of a method runs in the Program that defines its class (an override in a subclass that a call
        // runs instead runs in the subclass's Program: its builtin calls are then judged, or report the Program of
        // the calling code's own code)
        pgm = cls->getSourceProgram();
        if (!pgm) {
            pgm = cls->getProgram();
        }
    } else {
        // the code of a user function runs in the Program that defines it
        const AbstractQoreFunctionVariant* v = cf->first();
        const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
        pgm = uvb ? uvb->pgm : nullptr;
    }
    return pgm ? pgm : caller_pgm;
}

void QoreCallerSandboxHelper::applyCallProvenance(QoreSandboxProvenanceHelper& helper,
        QoreSandboxContext* captured, const ResolvedCallReferenceNode* callback) {
    assert(captured);
    assert(!helper.context);
    ThreadData* td = thread_data.get();
    if (!td) {
        captured->deref();
        return;
    }
    // the call is recorded with the frame of the code that makes it, that code's Program and the Program that the
    // call enters, before the provenance is applied, so that the record is popped after anything that the call
    // applies (see ~QoreSandboxProvenanceHelper())
    // the Program that the calling code runs in, which its builtin calls record (a frame records the Program of the
    // code that called its code); a call of user code enters the reference's or closure's Program in a frame of its
    // own, while the own frame of a builtin that a reference calls records the calling code's Program
    const QoreStackLocation* caller = td->current_stack_location.load(std::memory_order_relaxed);
    const QoreProgram* caller_pgm = td->current_pgm;
    const QoreProgram* entered = qore_call_entered_program(callback, caller_pgm);
    bool recorded = false;
    try {
#ifdef DEBUG
        if (qore_dbg_fail_call_site_record()) {
            throw std::bad_alloc();
        }
#endif
        td->call_site_records.push_back({&helper, caller, captured, entered, caller_pgm});
        recorded = true;
    } catch (std::bad_alloc&) {
        // fails closed while this call runs (the outermost lost call clears it)
        if (!td->call_site_lost) {
            td->call_site_lost = &helper;
        }
    }
    if (applyProvenance(helper, td, captured)) {
        return;
    }
    // the context is already in effect: the helper keeps it off the provenance chain, without a previous helper, if
    // its destructor has to pop the record or end the lost state
    if (recorded || td->call_site_lost == &helper) {
        helper.context = captured;
        helper.previous = nullptr;
        return;
    }
    captured->deref();
}

QoreSandboxProvenanceHelper::~QoreSandboxProvenanceHelper() {
    if (context) {
        ThreadData* td = thread_data.get();
        assert(td);
        if (td->sandbox_provenance == this) {
            td->sandbox_budgets.leave(td->tid, this);
            td->sandbox_provenance = previous;
        } else {
            // a call whose provenance was already in effect, which is off the provenance chain (see
            // QoreCallerSandboxHelper::applyCallProvenance())
            assert(!previous);
            assert(td->call_site_lost == this
                || (!td->call_site_records.empty() && td->call_site_records.back().helper == this));
        }
        // the record of the receiver of a method call that applied this frame (qore#7146)
        if (!td->receiver_provenance.empty() && td->receiver_provenance.back().frame == this) {
            td->receiver_provenance.pop_back();
        }
        if (!td->call_site_records.empty() && td->call_site_records.back().helper == this) {
            td->call_site_records.pop_back();
        }
        if (td->call_site_lost == this) {
            td->call_site_lost = nullptr;
        }
        context->deref();
    }
}

QoreSandboxTrustedPolicyHelper::QoreSandboxTrustedPolicyHelper() {
    ThreadData* td = thread_data.get();
    assert(td);
    old_boundary = td->trusted_policy_boundary;
    old_depth = td->trusted_policy_depth;
    old_context = td->trusted_policy_context;
    td->trusted_policy_boundary = td->sandbox_provenance;
    td->trusted_policy_context = td->sandbox_context;
    ++td->trusted_policy_depth;
}

QoreSandboxTrustedPolicyHelper::~QoreSandboxTrustedPolicyHelper() {
    ThreadData* td = thread_data.get();
    td->trusted_policy_boundary = old_boundary;
    td->trusted_policy_depth = old_depth;
    td->trusted_policy_context = old_context;
}

QoreSandboxContextHelper::QoreSandboxContextHelper(const QoreSandboxContext& ctx) {
    ThreadData* td = thread_data.get();
    if (td) {
        if (ctx.manager || ctx.policy_manager || !ctx.isolation) {
            old_ctx = td->sandbox_context;
            old_pgm_ctx = td->sandbox_context_pgm_ctx;
            td->sandbox_context = &ctx;
            td->sandbox_context_pgm_ctx = td->current_pgm_ctx;
            applied = true;
        }
        active = true;
        // the operation continues the call that started it, under the same budgets and isolation
        td->sandbox_budgets.attach(td->tid, ctx.budgets, this, ctx.in_build, ctx.isolation);
    }
}

QoreSandboxContextHelper::~QoreSandboxContextHelper() {
    if (active) {
        ThreadData* td = thread_data.get();
        td->sandbox_budgets.leave(td->tid, this);
        if (applied) {
            td->sandbox_context = old_ctx;
            td->sandbox_context_pgm_ctx = old_pgm_ctx;
        }
    }
}

int QoreInheritedSandbox::capture(ExceptionSink* xsink, std::unique_ptr<QoreInheritedSandbox>& rv) {
    assert(xsink);
    std::unique_ptr<QoreInheritedSandbox> sbx(new QoreInheritedSandbox);
    // a context that records restricted code (QoreSandboxContext::restricted) is kept also without a manager, so that
    // the thread stays restricted (qore#7737)
    if (!sbx->ctx.manager && !sbx->ctx.policy_manager && !sbx->ctx.restricted) {
        // no sandbox governs the starting code; a thread that a trusted build entered by a tenant starts keeps the
        // isolation of the build, so the code of other tenants does not run in it (qore#6536)
        if (sbx->ctx.isolation) {
            rv = std::move(sbx);
        }
        return 0;
    }
    // the thread is counted against the limit of the manager that governs everything but policy checks; the
    // policy manager differs only under a policy barrier, which does not change who started the thread
    if (QoreSandboxManager* sm = sbx->ctx.manager) {
        if (qore_sandbox_manager_ops(sm).acquireThreadSlot(xsink)) {
            return -1;
        }
        sm->ref();
        sbx->counted = sm;
    }
    rv = std::move(sbx);
    return 0;
}

QoreInheritedSandbox::~QoreInheritedSandbox() {
    releaseSlot();
}

void QoreInheritedSandbox::releaseSlot() {
    if (counted) {
        qore_sandbox_manager_ops(counted).releaseThreadSlot();
        counted->deref(nullptr);
        counted = nullptr;
    }
}

QoreInheritedSandboxHelper::QoreInheritedSandboxHelper(const QoreSandboxContext* ctx) {
    if (!ctx) {
        return;
    }
    ThreadData* td = thread_data.get();
    if (td) {
        old_ctx = td->inherited_sandbox_context;
        old_start_ctx = td->thread_start_sandbox_context;
        // a context that only keeps the isolation of a trusted build (see QoreInheritedSandbox::capture()) governs
        // nothing
        if (ctx->manager || ctx->policy_manager || ctx->restricted) {
            td->inherited_sandbox_context = ctx;
            td->thread_start_sandbox_context = ctx;
        }
        active = true;
        // the thread continues the call that started it, under the same budgets
        td->sandbox_budgets.attach(td->tid, ctx->budgets, this, ctx->in_build, ctx->isolation);
    }
}

QoreInheritedSandboxHelper::~QoreInheritedSandboxHelper() {
    reset();
}

void QoreInheritedSandboxHelper::reset() {
    if (active) {
        ThreadData* td = thread_data.get();
        td->sandbox_budgets.leave(td->tid, this);
        td->inherited_sandbox_context = old_ctx;
        td->thread_start_sandbox_context = old_start_ctx;
        active = false;
    }
}

QoreSandboxCapture::QoreSandboxCapture() : ctx(new QoreSandboxContext) {
    // the work that QoreSandboxCaptureHelper runs for the capturing code creates Programs that take what a Program that
    // that code would create takes (qore#7039); recorded here, as only this helper applies the caller restrictions of
    // the context in place of the thread's (the other contexts that record them do not need it)
    ctx->caller_program_creation.record(ctx->caller_restrictions, ctx->lent_to_restrictions);
}

QoreSandboxCapture::QoreSandboxCapture(const QoreSandboxCapture& other) : ctx(other.ctx) {
    // the context is immutable, so the copy shares it
    ctx->ref();
}

QoreSandboxCapture::~QoreSandboxCapture() {
    ctx->deref();
}

QoreSandboxManager* QoreSandboxCapture::getPolicyManagerRef() const {
    // as find_thread_sandbox_manager_ref_intern() resolves the policy manager on a thread with no Qore context of
    // its own while QoreSandboxCaptureHelper applies the capture (td->inherited_sandbox_context): the context's
    // policy manager combined with the policy managers of its provenance
    if (!isSandboxed()) {
        return nullptr;
    }
    return QoreSandboxComposition::combine({ctx->policy_manager, ctx->provenance_policy_manager});
}

bool QoreSandboxCapture::isSandboxed() const {
    // also a capture of restricted code that records no manager (qore#7737)
    return ctx->manager || ctx->policy_manager || ctx->restricted;
}

bool QoreSandboxCapture::sameSandbox(const QoreSandboxCapture& other) const {
    return QoreSandboxComposition::same(ctx->manager, other.ctx->manager)
        && QoreSandboxComposition::same(ctx->policy_manager, other.ctx->policy_manager)
        && QoreSandboxComposition::same(ctx->provenance_manager, other.ctx->provenance_manager)
        && QoreSandboxComposition::same(ctx->provenance_policy_manager, other.ctx->provenance_policy_manager)
        && ctx->program_ids == other.ctx->program_ids
        // the work of one capture runs with its caller restrictions under the other (qore#6844), and with the
        // restrictions for the Programs that it creates (qore#7039)
        && ctx->caller_restrictions == other.ctx->caller_restrictions
        && ctx->caller_program_creation == other.ctx->caller_program_creation;
}

namespace {
//! pushes and pops the record of the lent Program call of the code that submitted the work that a
//! QoreSandboxCaptureHelper runs (qore#7693)
struct CaptureSavedRestrictionsLentHelper {
    static void push(ThreadData* td, const QoreSandboxContext& ctx, ThreadData::CaptureSavedRestrictions& entry) {
        if (ctx.lent_target) {
            try {
                td->lent_program_info.push_back({ctx.lent_target, ctx.lent_borrower});
                entry.lent_pushed = true;
            } catch (std::bad_alloc&) {
                // counted below
            }
        }
        // the work answers as for a borrower that is not known (fails closed)
        if (!entry.lent_pushed) {
            ++td->lent_program_info_failed;
            entry.lent_failed = true;
        }
        if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
            qore_lent_program_info_used.store(true, std::memory_order_relaxed);
        }
    }

    static void pop(ThreadData* td, ThreadData::CaptureSavedRestrictions& entry) {
        if (entry.lent_pushed) {
            assert(!td->lent_program_info.empty());
            td->lent_program_info.pop_back();
        }
        if (entry.lent_failed) {
            assert(td->lent_program_info_failed);
            --td->lent_program_info_failed;
        }
    }
};
}

QoreSandboxCaptureHelper::QoreSandboxCaptureHelper(const QoreSandboxCapture& capture) {
    ThreadData* td = thread_data.get();
    if (td) {
        // the work runs for the code that submitted it: its caller restrictions replace those of the code that started
        // the thread; saved in the thread's data, as the public class has no room for them (qore#6844)
        size_t depth = ++td->capture_depth;
        try {
            td->capture_saved_caller_restrictions.push_back({td->thread_caller_restrictions,
                td->thread_caller_restrictions_gen, depth, td->thread_lent_to_restrictions,
                td->thread_program_creation});
            td->thread_caller_restrictions = capture.ctx->caller_restrictions;
            td->thread_lent_to_restrictions = capture.ctx->lent_to_restrictions;
            // the work runs as part of the lent Program call of the submitting code, if any (qore#7693)
            if (capture.ctx->lent) {
                CaptureSavedRestrictionsLentHelper::push(td, *capture.ctx, td->capture_saved_caller_restrictions.back());
            }
            td->thread_program_creation = capture.ctx->caller_program_creation;
        } catch (std::bad_alloc&) {
            // not saved: the restrictions of the capture are added to those in effect (fail closed), and the creation
            // of Programs counts all of them (qore#7039)
            td->thread_caller_restrictions |= capture.ctx->caller_restrictions;
            td->thread_lent_to_restrictions |= capture.ctx->lent_to_restrictions;
            // (with all that the records of the thread and of the capture found, which the restrictions in effect
            // need not include; qore#8023)
            QoreParseOptions found = td->thread_program_creation.full | td->thread_program_creation.restrictions
                | capture.ctx->caller_program_creation.full | capture.ctx->caller_program_creation.restrictions;
            td->thread_program_creation = QoreProgramCreationRecord();
            td->thread_program_creation.full = found;
            // and, if no entry was saved, the work answers as for a borrower that is not known, from now on on this
            // thread: without a saved entry the count cannot be undone (fails closed); a saved entry has the lent
            // record already (only the copy of the creation record after it failed)
            if (capture.ctx->lent && (td->capture_saved_caller_restrictions.empty()
                    || td->capture_saved_caller_restrictions.back().depth != depth)) {
                ++td->lent_program_info_failed;
                qore_lent_program_info_used.store(true, std::memory_order_relaxed);
            }
        }
        td->thread_caller_restrictions_gen = ++td->restriction_gen;
        // an unsandboxed submitter's work runs as on a thread it started: governed by the Programs it enters only
        old_ctx = td->inherited_sandbox_context;
        td->inherited_sandbox_context = capture.isSandboxed() ? capture.ctx : nullptr;
        active = true;
        // the task continues the call that submitted it, under the same budgets
        td->sandbox_budgets.attach(td->tid, capture.ctx->budgets, this, capture.ctx->in_build,
            capture.ctx->isolation);
    }
}

namespace {
//! sets the application of a SandboxManager::callGoverned() call for its duration (see ThreadData::governed_app_pgm_id)
class QoreGovernedAppHelper {
public:
    QoreGovernedAppHelper(ThreadData* td, qore_program_id_t id, bool owns) : td(td), old(td->governed_app_pgm_id),
            old_host(td->governed_host_pgm), old_owns(td->governed_call_owns) {
        td->governed_app_pgm_id = id;
        td->governed_host_pgm = td->current_pgm;
        td->governed_call_owns = owns;
    }

    ~QoreGovernedAppHelper() {
        td->governed_app_pgm_id = old;
        td->governed_host_pgm = old_host;
        td->governed_call_owns = old_owns;
    }

private:
    ThreadData* td;
    qore_program_id_t old;
    const QoreProgram* old_host;
    bool old_owns;
};
}

//! implements SandboxManager::callGoverned() and, with \a compose, SandboxManager::callGovernedComposed() (qore#7962)
static QoreValue qore_sandbox_call_governed_intern(const ResolvedCallReferenceNode* factory, QoreProgram* governed,
        const QoreListNode* args, bool compose, const char* meth, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    // trusted code only: no restricting sandbox governs it (code that a trusted, governed, sandbox governs is
    // trusted; qore#7737), it is not restricted by a flag, and its domains are not restricted; a composition never
    // weakens the sandbox that governs the calling code, so it may be called by code that one governs (qore#7962)
    if (!compose) {
        if (qore_caller_is_restricted()) {
            xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "SandboxManager::callGoverned() can only be called "
                "by code that no restricting sandbox governs");
            return QoreValue();
        }
    }
    if (qore_get_calling_code_restrictions(td)) {
        xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "SandboxManager::%s() can only be called by code "
            "whose functional domains are not restricted", meth);
        return QoreValue();
    }
    // the factory is host code: code that restricted or sandboxed code created would run with the host's options
    if (qore_callable_origin_restrictions_po(factory)) {
        xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "the factory of SandboxManager::%s() must be code of "
            "the host: it was created by code whose functional domains are restricted", meth);
        return QoreValue();
    }
    // the sandbox provenance of the factory: callGoverned() replaces the sandbox of the calling code, so a factory
    // that restricted code created is refused; a composition keeps every sandbox, and the factory's provenance only
    // adds its sandbox to the composition when the factory runs, so a factory that host code created while it serves
    // a sandboxed caller can be composed (qore#7962)
    if (!compose) {
        QoreSandboxContext* creation = qore_get_call_reference_provenance(factory);
        if (creation) {
            // restricted code (qore#7737): a factory that the code of a trusted (governed) sandbox created, for no
            // restricted code, is the code of trusted code
            const bool restricted = qore_sandbox_context_is_restricted(creation);
            creation->deref();
            if (restricted) {
                xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "the factory of SandboxManager::%s() must be "
                    "code of the host: it was created by restricted code", meth);
                return QoreValue();
            }
        }
    }
    qore_program_private* gpriv = qore_program_private::get(*governed);
    if (gpriv->isTornDown()) {
        xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "the governed Program of SandboxManager::%s() has "
            "been deleted", meth);
        return QoreValue();
    }
    // its sandbox: its own manager combined with the sandbox of the code that created it
    QoreSandboxManager* sm = gpriv->getSandboxManagerRef();
    if (!sm) {
        xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "the governed Program of SandboxManager::%s() has "
            "no sandbox manager", meth);
        return QoreValue();
    }
    // released on every exit, unless the context takes the reference over (exception-safe)
    ReferenceHolder<QoreSandboxManager> sm_holder(sm, nullptr);
    // the sandbox of the governed Program governs the call as the sandbox of a continued operation does: the objects
    // that the factory creates have it as their provenance; the factory runs with the host's parse options, so its
    // objects record no restrictions (the context takes over the references)
    // (reference counted: code that it calls can keep a reference to the thread's context; released after the helper)
    struct ContextHolder {
        QoreSandboxContext* ctx;
        ~ContextHolder() {
            ctx->deref();
        }
    } holder{new QoreSandboxContext(false)};
    if (!compose) {
        // no restricting sandbox governs the calling code (checked above); the context captured the trusted
        // (governed) sandbox of the calling code, if any (qore#7737), which still governs that code through its
        // Program on the stack: the context is the governed Program's sandbox
        for (QoreSandboxManager** m : {&holder.ctx->manager, &holder.ctx->policy_manager}) {
            if (*m) {
                (*m)->deref(nullptr);
                *m = nullptr;
            }
        }
        holder.ctx->manager = sm_holder.release();
        sm->ref();
        holder.ctx->policy_manager = sm;
    }
    // a policy governs the calling code: not where no sandbox governs it, nor in a system-policy capability, whose
    // policy is masked; the composition then keeps its application (qore#7962)
    const bool caller_policy = compose && holder.ctx->policy_manager;
    // the governed Program's sandbox owns the objects that the host code creates in the call, as it owns those that its
    // own code creates (qore#8054): not in a composition with a sandbox that governs the calling code (also one whose
    // policy a system-policy capability masks), which is host code that serves sandboxed code, whose objects no sandbox
    // owns
    const bool owns = !compose || (!holder.ctx->manager && !holder.ctx->policy_manager);
    if (compose) {
        // the composition of the sandbox that governs the calling code, for each purpose as the context captured it
        // (the governance of the code, and its policy checks with the barrier rules of the enforcement), and the
        // governed Program's sandbox: every member must allow (qore#7962)
        try {
            for (QoreSandboxManager** m : {&holder.ctx->manager, &holder.ctx->policy_manager}) {
                QoreSandboxManager* combined = QoreSandboxComposition::combine({*m, sm});
                if (*m) {
                    (*m)->deref(nullptr);
                }
                *m = combined;
            }
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return QoreValue();
        }
        // the sandboxes of different tenants are never composed: the composition would be mixed (fails closed); the
        // sandbox provenance of the factory, which joins the composition when the factory runs, counts as well
        bool mixed = false;
        {
            std::string domain;
            QoreSandboxContext* creation = qore_get_call_reference_provenance(factory);
            struct CreationHolder {
                QoreSandboxContext* ctx;
                ~CreationHolder() {
                    if (ctx) {
                        ctx->deref();
                    }
                }
            } creation_holder{creation};
            try {
                for (QoreSandboxManager* m : {holder.ctx->manager, holder.ctx->policy_manager}) {
                    ReferenceHolder<QoreSandboxManager> all(creation
                        ? QoreSandboxComposition::combine({m, m == holder.ctx->manager ? creation->manager
                            : creation->policy_manager})
                        : (m ? (m->ref(), m) : nullptr), nullptr);
                    if (QoreSandboxComposition::foldIsolationDomain(*all, domain) < 0) {
                        mixed = true;
                        break;
                    }
                }
            } catch (std::bad_alloc&) {
                xsink->outOfMemory();
                return QoreValue();
            }
        }
        if (mixed) {
            xsink->raiseException("SANDBOX-CALL-GOVERNED-ERROR", "SandboxManager::%s(): the sandbox of the governed "
                "Program and the sandbox that governs the calling code have different isolation domains", meth);
            return QoreValue();
        }
    }
    // a composition for code whose policy a sandbox governs keeps the calling code's Program and application: the
    // work of the call stays the calling code's, and is charged to its budgets and limits as well as to those of the
    // governed Program, so that code cannot move its work onto a Program that it holds (qore#7962); else (code that no
    // sandbox governs, also code restricted by a flag only that calls host code, or a system-policy capability), the
    // work belongs to the governed Program's application, as for callGoverned()
    const bool keep_caller = caller_policy && holder.ctx->app_id;
    if (!keep_caller) {
        holder.ctx->pgm_id = governed->getProgramId();
        // the work of the call belongs to the application of the governed Program (see qore_governed_app_applies()),
        // also the work of the code of another Program that the factory calls (qore#7148)
        holder.ctx->app_id = governed->getProgramId();
    }
    QoreSandboxContextHelper sandbox_helper(*holder.ctx);
    // a call of the governed sandbox: its call budgets (time, CPU, stack, memory) count the factory's work, as they
    // count a call into the governed Program (a call made inside a budget of the manager starts none)
    struct BudgetHelper {
        ThreadData* td;
        ~BudgetHelper() {
            td->sandbox_budgets.leave(td->tid, this);
        }
    } budget_helper{td};
    td->sandbox_budgets.enter(td->tid, sm, &budget_helper);
    // the work that it starts belongs to the application of the governed Program, or of the calling code for a
    // composition that keeps it
    QoreGovernedAppHelper app_helper(td, keep_caller ? holder.ctx->app_id : governed->getProgramId(), owns);
    return factory->execValue(args, xsink);
}

QoreValue qore_sandbox_call_governed(const ResolvedCallReferenceNode* factory, QoreProgram* governed,
        const QoreListNode* args, ExceptionSink* xsink) {
    return qore_sandbox_call_governed_intern(factory, governed, args, false, "callGoverned", xsink);
}

QoreValue qore_sandbox_call_governed_composed(const ResolvedCallReferenceNode* factory, QoreProgram* governed,
        const QoreListNode* args, ExceptionSink* xsink) {
    return qore_sandbox_call_governed_intern(factory, governed, args, true, "callGovernedComposed", xsink);
}

QoreSubmitterRestrictionsHelper::QoreSubmitterRestrictionsHelper(const QoreParseOptions& restrictions)
        : QoreSubmitterRestrictionsHelper(restrictions, QoreParseOptions()) {
}

QoreSubmitterRestrictionsHelper::QoreSubmitterRestrictionsHelper(const QoreParseOptions& restrictions,
        const QoreParseOptions& lent_to) {
    ThreadData* td = thread_data.get();
    if (!td || (!restrictions && !lent_to)) {
        return;
    }
    old_restrictions = td->thread_caller_restrictions;
    old_lent_to = td->thread_lent_to_restrictions;
    old_program_creation = td->thread_program_creation;
    old_gen = td->thread_caller_restrictions_gen;
    td->thread_caller_restrictions |= restrictions;
    // the release is never less restricted than the thread's own code, also for the checks that do not lend
    td->thread_lent_to_restrictions |= lent_to | restrictions;
    // and the Programs that it creates take all of the submitter's restrictions, which record nothing for them, in
    // addition to those recorded for the thread's own code (fails closed; qore#7039)
    if (td->thread_program_creation.set) {
        td->thread_program_creation.restrictions |= lent_to | restrictions;
    }
    td->thread_program_creation.full |= lent_to | restrictions;
    td->thread_caller_restrictions_gen = ++td->restriction_gen;
    active = true;
}

QoreSubmitterRestrictionsHelper::~QoreSubmitterRestrictionsHelper() {
    if (active) {
        ThreadData* td = thread_data.get();
        td->thread_caller_restrictions = old_restrictions;
        td->thread_lent_to_restrictions = old_lent_to;
        td->thread_program_creation = old_program_creation;
        td->thread_caller_restrictions_gen = old_gen;
    }
}

QoreSandboxCaptureHelper::~QoreSandboxCaptureHelper() {
    if (active) {
        ThreadData* td = thread_data.get();
        td->sandbox_budgets.leave(td->tid, this);
        td->inherited_sandbox_context = old_ctx;
        assert(td->capture_depth);
        // the helpers end in the reverse order of their creation: the last entry is this helper's if it saved one
        if (!td->capture_saved_caller_restrictions.empty()
                && td->capture_saved_caller_restrictions.back().depth == td->capture_depth) {
            td->thread_caller_restrictions = td->capture_saved_caller_restrictions.back().restrictions;
            td->thread_caller_restrictions_gen = td->capture_saved_caller_restrictions.back().gen;
            td->thread_lent_to_restrictions = td->capture_saved_caller_restrictions.back().lent_to;
            td->thread_program_creation = td->capture_saved_caller_restrictions.back().program_creation;
            CaptureSavedRestrictionsLentHelper::pop(td, td->capture_saved_caller_restrictions.back());
            td->capture_saved_caller_restrictions.pop_back();
        }
        --td->capture_depth;
    }
}

void qore_pop_sandbox_policy_barrier() {
    ThreadData* td = thread_data.get();
    if (td) {
        assert(td->sandbox_policy_barrier);
        assert(td->sandbox_policy_barrier == td->sandbox_policy_barrier_ctx.size());
        --td->sandbox_policy_barrier;
        td->sandbox_policy_barrier_ctx.pop_back();
        assert(td->sandbox_policy_barrier_snapshots.size() == td->sandbox_policy_barrier_ctx.size() + 1);
        td->sandbox_policy_barrier_snapshots.pop_back();
    }
}

void QoreModuleInitFramesHelper::reset() {
    if (active) {
        thread_data.get()->module_init_frames = old;
        active = false;
    }
}

void QoreModuleInitFramesHelper::set(QoreProgram* pgm) {
    assert(!active);
    if (!qore_program_is_module_inline(pgm)) {
        return;
    }
    ThreadData* td = thread_data.get();
    // with no call context, the frames name the current Program already
    if (!td->call_program_context) {
        return;
    }
    old = td->module_init_frames;
    td->module_init_frames = {pgm, td->call_program_context};
    active = true;
}

ProgramRuntimeParseCommitContextHelper::ProgramRuntimeParseCommitContextHelper(ExceptionSink* xsink,
        QoreProgram* pgm) : old_pgm(0), old_tlpd(0), xsink(xsink), restore(false) {
    if (!pgm)
        return;

    ThreadData* td = thread_data.get();
    printd(5, "ProgramRuntimeParseCommitContextHelper::ProgramRuntimeParseCommitContextHelper() current_pgm: %p " \
        "new_pgm: %p\n", td->current_pgm, pgm);
    if (pgm != td->current_pgm) {
        // the commit runs code of the Program, which may not be another tenant's in a trusted build (qore#6536)
        if (qore_sandbox_check_program_isolation(pgm, xsink, "committing code")) {
            return;
        }
        // try to increment thread count
        if (qore_program_private::lockParsing(*pgm, xsink))
            return;

        // set up thread stacks; an exception (std::bad_alloc) restores the thread and unlocks the Program before it
        // propagates from the constructor, whose destructor does not run (issue #6198)
        restore = true;
#ifdef DEBUG
        qore_program_private::get(*pgm)->dbgNoteContextSwitch();
#endif
        old_pgm = td->current_pgm;
        old_tlpd = td->tlpd;
        set_thread_current_pgm(td, pgm);
        init_frames.set(pgm);
        auto undo = [this, td, pgm]() {
            init_frames.reset();
            set_thread_current_pgm(td, old_pgm);
            td->tlpd = old_tlpd;
            sync_runtime_config_program(td);
            qore_program_private::unlockParsing(*pgm);
            restore = false;
        };
        try {
            td->tpd->saveProgram(false);
            sync_runtime_config_program(td);
            // the commit runs code of the Program: initializers, and the code they call
            if (entry_frame.enter(pgm, xsink)) {
                undo();
            }
        } catch (...) {
            // the exit handler runs while the thread is still in the Program, as in the destructor
            if (entry_frame.isActive()) {
                entry_frame.exit(xsink);
            }
            undo();
            throw;
        }
    } else if (!qore_program_private::get(*pgm)->parsingLocked()) {
        // code that runs in the Program, and not in its commit (where the thread holds the parse lock already), parses
        // code in it: the parse lock is taken as for another Program, and the parse is refused as one while threads run
        // in the Program (issue #6568)
        if (qore_program_private::lockParsing(*pgm, xsink)) {
            return;
        }
        locked_pgm = pgm;
    }
}

ProgramRuntimeParseCommitContextHelper::~ProgramRuntimeParseCommitContextHelper() {
    if (locked_pgm) {
        assert(!restore);
        qore_program_private::unlockParsing(*locked_pgm, xsink);
        return;
    }
    if (!restore)
        return;

    // restore thread stacks
    ThreadData* td = thread_data.get();

    QoreProgram* pgm = td->current_pgm;
    printd(5, "ProgramRuntimeParseCommitContextHelper::~ProgramRuntimeParseCommitContextHelper() current_pgm: %p " \
        "restoring old pgm: %p old tlpd: %p\n", td->current_pgm, old_pgm, old_tlpd);
    // the exit handler runs while the thread is still in the Program
    entry_frame.exit(xsink);
    init_frames.reset();
    set_thread_current_pgm(td, old_pgm);
    td->tlpd        = old_tlpd;
    sync_runtime_config_program(td);

    // last: the Program is cleared and dereferenced here if the commit's code deleted it
    qore_program_private::unlockParsing(*pgm, xsink);
}

ProgramRuntimeParseContextHelper::ProgramRuntimeParseContextHelper(ExceptionSink* xsink, QoreProgram* pgm)
        : restore(false) {
    if (!pgm)
        return;

    // the code of another tenant is not parsed in a trusted build that a tenant called (qore#6536)
    if (qore_sandbox_check_program_isolation(pgm, xsink, "parsing code")) {
        return;
    }

    // attach to and lock program for parsing
    if (qore_program_private::lockParsing(*pgm, xsink))
        return;

    switchTo(pgm);
}

void ProgramRuntimeParseContextHelper::switchTo(QoreProgram* pgm) {
    ThreadData* td = thread_data.get();
    // the thread's local data in the Program, if it has any; it is not created here (qore#6537).  The parse lock keeps
    // the Program's data from being cleared
    ThreadLocalProgramData* new_tlpd = get_program_context_tlpd(td, pgm, true);
    old_pgm = td->current_pgm;
    old_tlpd = td->tlpd;
    set_thread_current_pgm(td, pgm);
    td->tlpd = new_tlpd;
    restore = true;
    sync_runtime_config_program(td);
    init_frames.set(pgm);
}

ProgramRuntimeParseContextHelper::ProgramRuntimeParseContextHelper(ExceptionSink* xsink, QoreProgram* pgm,
        bool no_wait) : restore(false) {
    if (!pgm) {
        return;
    }

    // the code of another tenant is not parsed in a trusted build that a tenant called (qore#6536)
    if (qore_sandbox_check_program_isolation(pgm, xsink, "parsing code")) {
        return;
    }

    if (no_wait) {
        int rc = qore_program_private::tryLockParsing(*pgm, xsink);
        if (rc < 0) {
            return;
        }
        if (rc > 0) {
            xsink->raiseException("PROGRAM-ERROR", "the Program is currently undergoing parsing in another thread");
            return;
        }
    } else if (qore_program_private::lockParsing(*pgm, xsink)) {
        return;
    }

    switchTo(pgm);
}

ProgramRuntimeParseContextHelper::~ProgramRuntimeParseContextHelper() {
    if (!restore)
        return;

    ThreadData* td = thread_data.get();
    QoreProgram* pgm = td->current_pgm;
    init_frames.reset();
    set_thread_current_pgm(td, old_pgm);
    td->tlpd = old_tlpd;
    sync_runtime_config_program(td);
    // last: the Program is cleared and dereferenced here if code run while it was locked deleted it
    qore_program_private::unlockParsing(*pgm);
}

CurrentProgramRuntimeParseContextHelper::CurrentProgramRuntimeParseContextHelper() {
    ThreadData* td = thread_data.get();
    // attach to and lock current program for parsing - cannot fail with a running program
    // but current_pgm can be null when loading binary modules
    if (td->current_pgm)
        qore_program_private::lockParsing(*td->current_pgm, 0);
}

CurrentProgramRuntimeParseContextHelper::~CurrentProgramRuntimeParseContextHelper() {
    ThreadData* td = thread_data.get();
    // current_pgm can be null when loading binary modules
    if (td->current_pgm)
        qore_program_private::unlockParsing(*td->current_pgm);
}

CurrentProgramRuntimeExternalParseContextHelper::CurrentProgramRuntimeExternalParseContextHelper() {
    ThreadData* td = thread_data.get();
    // attach to and lock current program for parsing - cannot fail with a running program
    // but current_pgm can be null when loading binary modules
    if (!td->current_pgm || qore_program_private::lockParsing(*td->current_pgm, 0)) {
        valid = false;
    }
}

CurrentProgramRuntimeExternalParseContextHelper::~CurrentProgramRuntimeExternalParseContextHelper() {
    if (valid) {
        ThreadData* td = thread_data.get();
        // current_pgm can be null when loading binary modules
        if (td->current_pgm) {
            qore_program_private::unlockParsing(*td->current_pgm);
        }
    }
}

CurrentProgramRuntimeExternalParseContextHelper::operator bool() const {
    return valid;
}

ProgramRuntimeExternalParseContextHelper::ProgramRuntimeExternalParseContextHelper(QoreProgram* pgm) : pgm(pgm) {
    if (qore_program_private::lockParsing(*pgm, 0)) {
        // the member, not the parameter: the destructor must not release parse ownership it never acquired
        this->pgm = nullptr;
    }
}

ProgramRuntimeExternalParseContextHelper::~ProgramRuntimeExternalParseContextHelper() {
    if (pgm) {
        qore_program_private::unlockParsing(*pgm);
    }
}

ProgramRuntimeExternalParseContextHelper::operator bool() const {
    return static_cast<bool>(pgm);
}

ProgramRuntimeParseAccessHelper::ProgramRuntimeParseAccessHelper(ExceptionSink* xsink, QoreProgram* pgm,
        bool read_only, bool* isolation_refused) : xsink(xsink), restore(false) {
    assert(!isolation_refused || (read_only && !*isolation_refused));
    ThreadData* td = thread_data.get();
    if (pgm != td->current_pgm) {
        // the Program of another tenant is not accessed in a trusted build that a tenant called (qore#6536); a
        // reader that decides the refusal itself enters it without its context (qore#8174)
        bool refused = false;
        if (qore_sandbox_check_program_isolation(pgm, isolation_refused ? nullptr : xsink, "accessing a Program")) {
            if (!isolation_refused) {
                return;
            }
            *isolation_refused = refused = true;
        }
        bool with_context = true;
        if (read_only) {
            // a reader enters a Program that code parsed in it refuses the thread without its context (qore#6752)
            if (qore_program_private::get(*pgm)->enterForNativeCode(td->tid, with_context, xsink)) {
                return;
            }
            if (refused) {
                with_context = false;
            }
        } else if (qore_program_private::incThreadCount(*pgm, xsink)) {
            return;
        }
        count_pgm = pgm;
        if (!with_context) {
            return;
        }

        restore = true;
#ifdef DEBUG
        qore_program_private::get(*pgm)->dbgNoteContextSwitch();
#endif
        old_pgm = td->current_pgm;
        old_tlpd = td->tlpd;
        // the thread's local data is switched with the current Program; the thread count taken above keeps the
        // Program's data from being cleared (qore#6537)
        td->tlpd = get_program_context_tlpd(td, pgm, true);
        set_thread_current_pgm(td, pgm);
        sync_runtime_config_program(td);
    }
}

ProgramRuntimeParseAccessHelper::~ProgramRuntimeParseAccessHelper() {
    if (!count_pgm) {
        return;
    }

    ThreadData* td = thread_data.get();
    if (restore) {
        assert(td->current_pgm == count_pgm);
        set_thread_current_pgm(td, old_pgm);
        td->tlpd = old_tlpd;
        sync_runtime_config_program(td);
    }
    qore_program_private::decThreadCount(*count_pgm, td->tid, xsink);
}

int QoreProgramLookupEntry::enter(QoreProgram* pgm, QoreProgram* held_source_pgm, bool* isolation_refused) {
    assert(!entered_pgm);
    assert(!active);
    assert(!isolation_refused || !*isolation_refused);
    if (!pgm) {
        return 0;
    }
    ThreadData* cur_td = thread_data.get();
    if (pgm == cur_td->current_pgm) {
        return 0;
    }
    // the Program of another tenant is not accessed in a trusted build that a tenant called (qore#6536); a lookup
    // that decides the refusal itself enters it without context, so that the entry is never handed off (qore#8174)
    bool refused = false;
    if (qore_sandbox_check_program_isolation(pgm, isolation_refused ? nullptr : xsink, "accessing a Program")) {
        if (!isolation_refused) {
            return -1;
        }
        *isolation_refused = refused = true;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    // A module's Program stays allocated until module cleanup stops uncounted entries, and is never re-parsed once
    // registered (see ProgramThreadCountContextHelper::setOtherProgram()); avoid plock/thread_count on lookup too.
    // A refused Program is entered as below, with its thread count and without context.
    if (!refused && pp->module_lifetime.load(std::memory_order_acquire) && !pp->parsingLocked(cur_td->tid)
            && qore_module_uncounted_entry(cur_td)) {
        td = cur_td;
        entered_pgm = pgm;
        source_pgm = (held_source_pgm == pgm) ? held_source_pgm : nullptr;
        entered_tid = cur_td->tid;
        module_uncounted = true;
        with_context = true;
#ifdef DEBUG
        pp->dbgNoteEntry();
#endif
        return 0;
    }
    bool ctx = true;
    // a reader enters a Program that code parsed in it refuses the thread without its context (qore#6752)
    if (pp->enterForNativeCode(cur_td->tid, ctx, xsink)) {
        return -1;
    }
    td = cur_td;
    entered_pgm = pgm;
    source_pgm = (held_source_pgm == pgm) ? held_source_pgm : nullptr;
    entered_tid = cur_td->tid;
    module_uncounted = false;
    // Do not hand off an entry when this thread holds the parse lock (setOtherProgram skips thread_count for it)
    // or when the Program refused runtime entry (qore#6752: the subsequent call must still refuse entry), nor an
    // entry that the isolation of the thread's trusted build refuses (qore#8174: the call must not adopt it)
    with_context = ctx && !refused && !pp->parsingLocked(cur_td->tid);
#ifdef DEBUG
    // a test can delete the Program here, so that the deletion is deferred until the thread leaves it, and the release
    // of this entry, or of the call that adopts it, completes it
    if (qore_dbg_lookup_entry_hook_t hook = qore_dbg_lookup_entry_hook.load()) {
        hook(pgm);
    }
#endif
    return 0;
}

void QoreProgramLookupEntry::activate() {
    assert(!active);
    if (!entered_pgm || !with_context) {
        return;
    }
    assert(td);
    prev = td->pending_program_entry;
    td->pending_program_entry = this;
    active = true;
}

void QoreProgramLookupEntry::release() {
    if (active) {
        assert(td && td->pending_program_entry == this);
        td->pending_program_entry = prev;
        prev = nullptr;
        active = false;
    }
    if (entered_pgm) {
        QoreProgram* pgm = entered_pgm;
        entered_pgm = nullptr;
        source_pgm = nullptr;
        with_context = false;
        if (module_uncounted) {
            module_uncounted = false;
            qore_module_uncounted_exit(td);
#ifdef DEBUG
            qore_program_private::get(*pgm)->dbgNoteExit();
#endif
        } else {
            qore_program_private::decThreadCount(*pgm, entered_tid, xsink);
        }
    }
}

bool QoreProgramLookupEntry::adopt(QoreProgram* pgm, QoreProgram*& out_count_pgm, int& out_count_tid,
        bool& out_thread_count_incremented, bool& out_module_uncounted) {
    if (!entered_pgm || !with_context || entered_pgm != pgm) {
        return false;
    }
    if (active) {
        assert(td && td->pending_program_entry == this);
        td->pending_program_entry = prev;
        prev = nullptr;
        active = false;
    }
    out_count_pgm = entered_pgm;
    out_count_tid = entered_tid;
    out_module_uncounted = module_uncounted;
    out_thread_count_incremented = !module_uncounted;
    entered_pgm = nullptr;
    source_pgm = nullptr;
    module_uncounted = false;
    with_context = false;
    return true;
}

bool qore_has_pending_program_entry() {
    return thread_data.get()->pending_program_entry != nullptr;
}

void qore_release_pending_program_entry() {
    ThreadData* td = thread_data.get();
    if (td->pending_program_entry) {
        td->pending_program_entry->release();
    }
}

QoreProgram* qore_get_pending_source_program(const QoreProgram* spgm) {
    if (!spgm) {
        return nullptr;
    }
    ThreadData* td = thread_data.get();
    QoreProgramLookupEntry* entry = td->pending_program_entry;
    if (entry && entry->getHeldSourceProgram() == spgm) {
        return entry->getHeldSourceProgram();
    }
    return nullptr;
}

bool QoreNativeDestructorProgramEntry::runWithoutContext(QoreProgram* p, ExceptionSink* xsink) {
    assert(!pgm);
    ThreadData* td = thread_data.get();
    // the destructor runs in the context of the current Program, which the thread is in, without entering it
    if (p == td->current_pgm) {
        return false;
    }
    qore_program_private* pp = qore_program_private::get(*p);
    // a Program that the thread deletes stays allocated until its deletion returns (see
    // qore_reference_program_needs_entry()), and no parse can start in it meanwhile
    if (td->pgm_teardown_depth && qore_program_torn_down_by_current_thread(p)) {
        return pp->parseRefusesEntry(td->tid);
    }
    if (!pp->enterWithoutContextIfParseRefused(td->tid)) {
        return false;
    }
    pgm = p;
    this->xsink = xsink;
    tid = td->tid;
    return true;
}

void QoreNativeDestructorProgramEntry::leave() {
    qore_program_private::decThreadCount(*pgm, tid, xsink);
}

bool QoreNativeCallProgramPin::pin(QoreProgram* p, ExceptionSink* n_xsink) {
    assert(!pgm);
    // a closure without a Program is not expected; the generic call path handles it
    if (!p) {
        assert(false);
        return false;
    }
    ThreadData* td = thread_data.get();
    assert(td);
    // a call within the Program that the thread has entered, the usual case, needs no hold and takes no more than
    // this test: the thread is in the Program (counted, or entered without its count as a module's Program); a Program
    // that is the thread's current Program only to be parsed or for a lookup of its metadata (QoreProgramContextHelper)
    // has not been entered, as for thread_program_entry_is_noop() (the thread's local data of an entered Program is set
    // before the entry is recorded, see ProgramThreadCountContextHelper::enterSwitched())
    if (p == td->entry_pgm && p == td->current_pgm) {
        return true;
    }
    return pinOther(p, td, n_xsink);
}

bool QoreNativeCallProgramPin::pinOther(QoreProgram* p, ThreadData* td, ExceptionSink* n_xsink) {
    // a Program that the thread deletes keeps its data while the thread runs (see
    // qore_reference_program_needs_entry())
    if (td->pgm_teardown_depth && qore_program_torn_down_by_current_thread(p)) {
        return true;
    }
    qore_program_private* pp = qore_program_private::get(*p);
    // a module's Program is held as ProgramThreadCountContextHelper::setOtherProgram() enters it: the module cleanup,
    // which deletes the Programs of the modules, first stops the entries without the thread count and waits for them
    // (see qore_stop_module_uncounted_entries()), then closes module Programs (qore_close_module_programs()); once
    // uncounted entries have stopped, enterWithoutContext() below atomically checks closed + counts the thread under
    // plock (qore#8252)
    if (pp->module_lifetime.load(std::memory_order_acquire)) {
        if (qore_module_uncounted_entry(td)) {
            pgm = p;
            tid = -1;
            dbgEntered(p);
            return true;
        }
        // the entries without the thread count have stopped: the thread is counted in the Program
    }
#ifdef DEBUG
    // a test can hold the thread here, right before the atomic closed check + counted entry (qore#8252)
    if (qore_dbg_program_entry_hook_t hook = qore_dbg_program_entry_before_count_hook.load()) {
        hook(p);
    }
#endif
    try {
        // Fresh call pin: refuse once module Programs are closed even if the thread holds a metadata entry in tidmap
        if (!pp->enterWithoutContext(td->tid, false)) {
            return false;
        }
    } catch (std::exception&) {
        // the thread was not counted (an allocation failed): the generic call path makes the call, and reports the
        // failure of its entry as an exception
        return false;
    }
    pgm = p;
    tid = td->tid;
    xsink = n_xsink;
    dbgEntered(p);
    return true;
}

void QoreNativeCallProgramPin::dbgEntered(QoreProgram* p) {
#ifdef DEBUG
    // a test can hold the thread here, once it holds the Program, before any of the code runs
    if (qore_dbg_program_entry_hook_t hook = qore_dbg_program_entry_hook.load()) {
        hook(p);
    }
#endif
}

void QoreNativeCallProgramPin::release() {
    QoreProgram* p = pgm;
    pgm = nullptr;
    if (tid < 0) {
        qore_module_uncounted_exit(thread_data.get());
        return;
    }
    // a deletion of the Program that the call made is completed here (see deferDerefIfRunning())
    qore_program_private::decThreadCount(*p, tid, xsink);
}

bool qore_reference_program_needs_entry(const QoreProgram* p, int& tid) {
    ThreadData* td = thread_data.get();
    assert(td);
    if (p == td->current_pgm) {
        return false;
    }
    // the list of the Programs that the thread deletes is searched only while it deletes one
    if (td->pgm_teardown_depth && qore_program_torn_down_by_current_thread(p)) {
        return false;
    }
    tid = td->tid;
    return true;
}

#ifdef DEBUG
//! Debug-only: set while QoreThreadLocalObject::getNoThrow() fails to allocate an object in this thread
static thread_local bool qore_thread_test_alloc_fail = false;

void qore_thread_test_set_alloc_fails(bool fails) {
    qore_thread_test_alloc_fail = fails;
}

bool qore_thread_test_alloc_fails() {
    return qore_thread_test_alloc_fail;
}

//! Debug-only: set while qore_thread_add_exit_cleanup() fails with an allocation failure in this thread
static thread_local bool qore_thread_test_exit_cleanup_fail = false;

void qore_thread_test_set_exit_cleanup_fails(bool fails) {
    qore_thread_test_exit_cleanup_fail = fails;
}
#endif

int qore_thread_add_exit_cleanup(void (*fn)(void*), void* data) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return 1;
    }
#ifdef DEBUG
    if (qore_thread_test_exit_cleanup_fail) {
        return -1;
    }
#endif
    try {
        td->exit_cleanups.emplace_back(fn, data);
    } catch (...) {
        // only an allocation can fail here
        return -1;
    }
    return 0;
}

bool qore_thread_program_teardown_enter() {
    if (ThreadData* td = thread_data.get()) {
        ++td->pgm_teardown_depth;
        return true;
    }
    return false;
}

void qore_thread_program_teardown_leave() {
    ThreadData* td = thread_data.get();
    assert(td && td->pgm_teardown_depth > 0);
    --td->pgm_teardown_depth;
}

bool qore_program_has_policy_sandbox(QoreProgram* pgm) {
    qore_program_private* pp = qore_program_private::get(*pgm);
    // the quick test, without the lock: no sandbox at all
    if (!pp->hasSandboxManager()) {
        return false;
    }
    // a manager of its own, or the policy manager of the code that created it; not the sandbox of the code that
    // created it alone, as a Program created under a system-policy capability has: the policy of that code does not
    // apply to it (see qore_program_private::creator_policy_manager)
    QoreSandboxManager* own;
    QoreSandboxManager* creator;
    pp->getSandboxManagerRefs(own, creator, true);
    const bool rv = own || creator;
    if (own) {
        own->deref(nullptr);
    }
    if (creator) {
        creator->deref(nullptr);
    }
    return rv;
}

QoreProgram* qore_thread_current_program_if_any() {
    ThreadData* td = thread_data.get();
    return td ? td->current_pgm : nullptr;
}

QoreProgram* getProgram() {
    ThreadData* td = thread_data.get();
    printd(5, "getProgram(): (td: %p) current: %p call: %p\n", td, td ? td->current_pgm : nullptr,
        td ? td->call_program_context : nullptr);
    assert(td);
    return td->current_pgm;
}

RootQoreNamespace* getRootNS() {
    return (thread_data.get())->current_pgm->getRootNS();
    //return (thread_data.get())->pgmStack->getProgram()->getRootNS();
}

QoreParseOptions parse_get_parse_options() {
    return (thread_data.get())->current_pgm->getParseOptions();
}

QoreParseOptions runtime_get_parse_options() {
    return (thread_data.get())->runtime_po_state.po;
}

bool runtime_no_external_info() {
    // no Program has had the restriction: no code is restricted, and the thread's data is not looked up
    if (!qore_no_external_info_used.load(std::memory_order_relaxed)) {
        return false;
    }
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the code of a host Program called for a borrower restricted from external information (qore#7678)
    if (qore_lent_program_record(td)) {
        return true;
    }
    // the code of a Program that is not a module's, with no restrictions of a sandboxed caller and no provenance of
    // restricted code: the rule below decides on the Program's options alone, without walking further (see
    // qore_get_caller_domain_restrictions())
    const QoreProgram* pgm = td->current_pgm;
    if (pgm && !td->runtime_po_state.caller_restrictions && !td->sandbox_provenance
            && !qore_program_is_module_inline(pgm)) {
        return !!(qore_program_private::getParseOptions(*pgm) & PO_NO_EXTERNAL_INFO);
    }
    // the rule of every check of the caller's domains: the code runs for code with the restriction (library module
    // code called by it, a thread or a continuation of work that it started)
    if (qore_get_calling_code_restrictions(td).hasAny(QoreParseOptions(PO_NO_EXTERNAL_INFO))) {
        return true;
    }
    // the code of a module whose own Program has the restriction, which it inherited from the Program that loaded it,
    // where no other code is the caller: under the initialization barrier of a library module, which hides the
    // loader (the init closure, the module code that it calls), and in a thread that such code started
    if (pgm && qore_program_is_module_inline(pgm)
            && (qore_program_private::getParseOptions(*pgm) & PO_NO_EXTERNAL_INFO)) {
        return !qore_get_nearest_non_module_program(td, qore_get_caller_module_init_barrier(td));
    }
    return false;
}

std::string qore_path_file_name(const char* path) {
    const char* end = path + strlen(path);
    // separators at the end of the path (a directory) are not part of the last component
    while (end > path + 1 && (end[-1] == '/' || end[-1] == '\\')) {
        --end;
    }
    const char* last = end;
    while (last > path && last[-1] != '/' && last[-1] != '\\') {
        --last;
    }
    return last == end ? std::string(path, end - path) : std::string(last, end - last);
}

// true while the module loader builds messages for code restricted from external information (qore#7507)
static thread_local bool qore_msg_restricted_scope = false;

QoreRestrictedMessageScopeHelper::QoreRestrictedMessageScopeHelper(bool restricted)
        : old(qore_msg_restricted_scope) {
    if (restricted) {
        qore_msg_restricted_scope = true;
    }
}

QoreRestrictedMessageScopeHelper::~QoreRestrictedMessageScopeHelper() {
    qore_msg_restricted_scope = old;
}

bool qore_msg_restricted() {
    return qore_msg_restricted_scope;
}

// the host directory that paths in messages are given relative to, while a scope of
// QoreHostDirBaseMessageScopeHelper is active (qore#7662)
static thread_local const std::string* qore_msg_host_dir_base = nullptr;

// splits an absolute path into its components, with "." and ".." folded; ".." at the root stays at the root
static void qore_split_abs_path(const char* path, std::vector<std::string>& comps) {
    const char* p = path;
    while (*p) {
#ifdef _Q_WINDOWS
        while (*p == '/' || *p == '\\') {
#else
        while (*p == '/') {
#endif
            ++p;
        }
        if (!*p) {
            break;
        }
        const char* start = p;
#ifdef _Q_WINDOWS
        while (*p && *p != '/' && *p != '\\') {
#else
        while (*p && *p != '/') {
#endif
            ++p;
        }
        std::string comp(start, p - start);
        if (comp == ".") {
            continue;
        }
        if (comp == "..") {
            if (!comps.empty()) {
                comps.pop_back();
            }
            continue;
        }
        comps.push_back(std::move(comp));
    }
}

#ifdef _Q_WINDOWS
// true if two components of Windows paths are equal: names are compared without regard to case
static bool qore_path_comp_eq(const std::string& a, const std::string& b) {
    return a.size() == b.size() && !strncasecmp(a.c_str(), b.c_str(), a.size());
}

// returns the root of a Windows path: the server and share of a UNC path, the drive, or an empty string
static std::string qore_path_root(const char* path, const std::vector<std::string>& comps) {
    bool unc = (path[0] == '/' || path[0] == '\\') && (path[1] == '/' || path[1] == '\\');
    if (unc) {
        std::string rv = "//";
        for (size_t i = 0; i < 2 && i < comps.size(); ++i) {
            rv += comps[i];
            rv += '/';
        }
        return rv;
    }
    if (!comps.empty() && comps[0].size() == 2 && comps[0][1] == ':') {
        return comps[0];
    }
    return std::string();
}
#else
static bool qore_path_comp_eq(const std::string& a, const std::string& b) {
    return a == b;
}
#endif

// returns the number of leading components that two lists of path components have in common
static size_t qore_path_common_comps(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    size_t common = 0;
    while (common < a.size() && common < b.size() && qore_path_comp_eq(a[common], b[common])) {
        ++common;
    }
    return common;
}

std::string qore_path_relative_to_base(const char* path, const std::string& base) {
    if (!q_absolute_path(path)) {
        return std::string(path);
    }
    std::vector<std::string> pcomps, bcomps;
    qore_split_abs_path(path, pcomps);
    qore_split_abs_path(base.c_str(), bcomps);
#ifdef _Q_WINDOWS
    // a path on another drive or share has no path relative to the base; it is given without its directories, never
    // as an absolute path, which would name the directories of the host (fail closed)
    if (!qore_path_comp_eq(qore_path_root(path, pcomps), qore_path_root(base.c_str(), bcomps))) {
        return qore_path_file_name(path);
    }
#endif
    size_t common = qore_path_common_comps(pcomps, bcomps);
    std::string rv;
    for (size_t i = common; i < bcomps.size(); ++i) {
        if (!rv.empty()) {
            rv += QORE_DIR_SEP;
        }
        rv += "..";
    }
    if (rv.empty()) {
        rv = ".";
    }
    for (size_t i = common; i < pcomps.size(); ++i) {
        rv += QORE_DIR_SEP;
        rv += pcomps[i];
    }
    return rv;
}

bool qore_caller_no_host_dirs() {
    if (qore_msg_restricted_scope) {
        return true;
    }
    // a form-only predicate (qore#7039): it decides only the form of a path returned to the code that gets it, which
    // follows that code, not the code that made the object (qore#7662): the provenance frame that the call of a builtin
    // method applied for its receiver (an object that records the restrictions of the code that created it) does not
    // count; every frame of the calling code does, as does a borrower of a lent Program, and a frame that was not
    // recorded as the frame of a builtin method's receiver counts (the restricted form: fails closed)
    ThreadData* td = thread_data.get();
    if (td && td->sandbox_provenance && !td->receiver_provenance.empty()) {
        // the innermost frames that builtin method calls applied for their receivers (a call can apply two: the
        // receiver's provenance and its builtin origin, see QoreBuiltinOriginFrame)
        const QoreSandboxProvenanceHelper* top = td->sandbox_provenance;
        for (size_t i = td->receiver_provenance.size(); top && i; --i) {
            const ThreadData::ReceiverProvenance& rp = td->receiver_provenance[i - 1];
            if (rp.frame != top || !rp.builtin_method) {
                break;
            }
            top = top->getPrevious();
        }
        if (top != td->sandbox_provenance) {
            // the frames are hidden for the check only, and restored also if it throws
            struct ReceiverFrameHider {
                ThreadData* td;
                const QoreSandboxProvenanceHelper* frame;

                ReceiverFrameHider(ThreadData* td, const QoreSandboxProvenanceHelper* top) : td(td),
                        frame(td->sandbox_provenance) {
                    td->sandbox_provenance = top;
                }

                ~ReceiverFrameHider() {
                    td->sandbox_provenance = frame;
                }

                ReceiverFrameHider(const ReceiverFrameHider&) = delete;
                ReceiverFrameHider& operator=(const ReceiverFrameHider&) = delete;
            } hider(td, top);
            return qore_caller_no_external_info();
        }
    }
    return qore_caller_no_external_info();
}

int qore_canonical_path_for_caller(const char* arg, QoreString& canon, ExceptionSink* xsink) {
    if (!qore_caller_no_host_dirs()) {
        return 0;
    }
    QoreString cwd;
    if (q_getcwd(cwd)) {
        // the form of the result cannot be determined: no host path is given (fail closed)
        xsink->raiseErrnoException("REALPATH-ERROR", errno, "the current directory cannot be resolved");
        return -1;
    }
    bool relative = !q_absolute_path(arg);
    if (!relative) {
        // an absolute path that the code gave keeps its canonical form, unless its canonical form shares more leading
        // directories with the current directory than the path that the code gave does (ex: "/proc/self/cwd"): every
        // directory of the current directory that a result gives was then given by the code itself
        std::vector<std::string> ccomps, acomps, wcomps;
        qore_split_abs_path(canon.c_str(), ccomps);
        qore_split_abs_path(arg, acomps);
        qore_split_abs_path(cwd.c_str(), wcomps);
        relative = qore_path_common_comps(ccomps, wcomps) > qore_path_common_comps(acomps, wcomps);
    }
    if (relative) {
        canon.set(qore_path_relative_to_base(canon.c_str(), std::string(cwd.c_str())).c_str());
    }
    return 0;
}

QoreHostDirBaseMessageScopeHelper::QoreHostDirBaseMessageScopeHelper(std::string b) : base(std::move(b)),
        old(qore_msg_host_dir_base) {
    if (!base.empty() && qore_caller_no_host_dirs()) {
        qore_msg_host_dir_base = &base;
    }
}

QoreHostDirBaseMessageScopeHelper::~QoreHostDirBaseMessageScopeHelper() {
    qore_msg_host_dir_base = old;
}

std::string qore_caller_msg_path(const char* path, const QoreProgram* pgm) {
    if (!path) {
        return std::string();
    }
    return qore_msg_restricted_scope || qore_caller_no_external_info(pgm) ? qore_path_file_name(path)
        : std::string(path);
}

bool qore_caller_no_external_info(const QoreProgram* pgm) {
    if (runtime_no_external_info()) {
        return true;
    }
    if (pgm && (qore_program_private::getParseOptions(*pgm) & PO_NO_EXTERNAL_INFO)) {
        return true;
    }
    const QoreProgram* cpgm = qore_thread_current_program_if_any();
    return cpgm && (qore_program_private::getParseOptions(*cpgm) & PO_NO_EXTERNAL_INFO);
}

std::string qore_msg_path(const char* path) {
    if (!path) {
        return std::string();
    }
    if (qore_msg_restricted_scope) {
        return qore_path_file_name(path);
    }
    return qore_msg_host_dir_base ? qore_path_relative_to_base(path, *qore_msg_host_dir_base) : std::string(path);
}

QoreStringNode* qore_msg_path_node(const char* path) {
    return new QoreStringNode(qore_msg_path(path));
}

const char* qore_msg_detail(const char* text) {
    return qore_msg_restricted_scope ? "(the details name files of the host, which code restricted from external "
        "information is not given)" : text;
}

void qore_get_aot_dispatch_thread_context(QoreAOTDispatchThreadContext& ctx) {
    ThreadData* td = thread_data.get();
    if (!td) {
        // no Qore thread: no class context, Program or record (a lookup without a record misses)
        ctx = QoreAOTDispatchThreadContext();
        return;
    }
    ctx.class_ctx = td->current_class;
    ctx.pgm = td->current_pgm;
    ctx.parse_options = td->runtime_po_state.po;
    ctx.reader = td->aot_dispatch_reader;
}

QoreAOTMethodDispatchReclaimer::Record* qore_acquire_aot_dispatch_thread_reader() {
    ThreadData* td = thread_data.get();
    if (!td || td->aot_dispatch_reader_done) {
        return nullptr;
    }
    if (!td->aot_dispatch_reader) {
        td->aot_dispatch_reader = QoreAOTMethodDispatchReclaimer::acquire();
        if (!td->aot_dispatch_reader) {
            // not retried on each call
            td->aot_dispatch_reader_done = true;
        }
    }
    return td->aot_dispatch_reader;
}

QoreProgram* runtime_get_program_with_current_options(const RuntimeConfig& rc) {
    ThreadData* td = thread_data.get();
    QoreProgram* pgm = td->current_pgm;
    if (!pgm || (td->call_program_context && td->call_program_context != pgm)) {
        return nullptr;
    }
    QoreParseOptions po = qore_program_private::getParseOptions(*pgm);
    return td->runtime_po_state.po == po && rc.getParseOptions() == po ? pgm : nullptr;
}

QoreParseOptions runtime_get_effective_program_parse_options() {
    return runtime_get_effective_parse_options_for(thread_data.get()->current_pgm);
}

QoreParseOptions runtime_take_call_caller_parse_options() {
    const QoreProgram* code_pgm;
    return runtime_take_call_caller_parse_options(code_pgm);
}

QoreParseOptions runtime_take_call_caller_parse_options(const QoreProgram*& code_pgm) {
    return runtime_take_call_caller_parse_options(thread_data.get(), code_pgm);
}

QoreParseOptions runtime_get_call_caller_parse_options(const QoreProgram*& code_pgm) {
    ThreadData* td = thread_data.get();
    // as runtime_take_call_caller_parse_options(), which a call that follows still takes it for
    if (td->callback_caller_pgm && td->current_pgm == td->callback_from_pgm) {
        code_pgm = td->callback_caller_pgm;
        return qore_program_private::getParseOptions(*td->callback_caller_pgm);
    }
    code_pgm = td->current_pgm;
    return runtime_get_effective_parse_options_for(td, td->current_pgm);
}

QoreParseOptions runtime_take_call_caller_parse_options(void* thread_data_ptr, const QoreProgram*& code_pgm) {
    ThreadData* td = static_cast<ThreadData*>(thread_data_ptr);
    assert(td == thread_data.get());
    if (td->callback_caller_pgm && td->current_pgm == td->callback_from_pgm) {
        const QoreProgram* caller = td->callback_caller_pgm;
        // the call made on behalf of the Program is the first call only; the code it calls, and any code of the
        // Program running on the thread that it calls back, have the effective options of their own callers
        td->callback_caller_pgm = nullptr;
        code_pgm = caller;
        return qore_program_private::getParseOptions(*caller);
    }
    code_pgm = td->current_pgm;
    return runtime_get_effective_parse_options_for(td, td->current_pgm);
}

QoreCallReferenceCallHelper::QoreCallReferenceCallHelper(RuntimeConfig& n_rc, const QoreListNode* args,
        const QoreParseOptions* creator_po) {
    if (!creator_po) {
        return;
    }
    rc = &n_rc;
    RuntimeConfig::Impl& i = RuntimeConfigCallRefAccess::impl(n_rc);
    old_po = i.call_ref_po;
    old_args = i.call_ref_args;
    i.call_ref_po = creator_po;
    i.call_ref_args = args;
}

QoreCallReferenceCallHelper::~QoreCallReferenceCallHelper() {
    if (rc) {
        RuntimeConfig::Impl& i = RuntimeConfigCallRefAccess::impl(*rc);
        i.call_ref_po = old_po;
        i.call_ref_args = old_args;
    }
}

QoreCallReferenceArgEvalHelper::QoreCallReferenceArgEvalHelper(RuntimeConfig& rc, const QoreListNode* args)
        : rc(rc), args(args) {
    RuntimeConfig::Impl& i = RuntimeConfigCallRefAccess::impl(rc);
    saved_po = i.call_ref_po;
    saved_args = i.call_ref_args;
    i.call_ref_po = nullptr;
    i.call_ref_args = nullptr;
}

QoreCallReferenceArgEvalHelper::~QoreCallReferenceArgEvalHelper() {
    RuntimeConfig::Impl& i = RuntimeConfigCallRefAccess::impl(rc);
    i.call_ref_po = saved_po;
    i.call_ref_args = saved_args;
}

void QoreCallReferenceArgEvalHelper::evaluated(const QoreListNode* evaluated_args) {
    // the call is made with the evaluated arguments
    if (saved_po && saved_args == args) {
        saved_args = evaluated_args;
    }
}

QoreCallbackCallerHelper::QoreCallbackCallerHelper(const QoreProgram* caller)
        : po(qore_program_private::getParseOptions(*caller)) {
    ThreadData* td = thread_data.get();
    old_caller_pgm = td->callback_caller_pgm;
    old_from_pgm = td->callback_from_pgm;
    td->callback_caller_pgm = caller;
    td->callback_from_pgm = td->current_pgm;
}

QoreCallbackCallerHelper::~QoreCallbackCallerHelper() {
    ThreadData* td = thread_data.get();
    td->callback_caller_pgm = old_caller_pgm;
    td->callback_from_pgm = old_from_pgm;
}

QoreParseOptions runtime_get_effective_parse_options_for(const QoreProgram* pgm) {
    ThreadData* td = thread_data.get();
    return pgm ? apply_runtime_po_override(td, qore_program_private::getParseOptions(*pgm)) : td->runtime_po_state.po;
}

QoreParseOptions runtime_get_own_program_state_parse_options(const QoreParseOptions& po) {
    ThreadData* td = thread_data.get();
    // only code running in the module's own Program reaches only the module's own state: code of another Program
    // can run while the module's override is active (a callback of the caller, or user code whose Program has
    // released it, which runs in its caller's Program)
    if (!td->runtime_po_state.module_pgm || td->runtime_po_state.module_pgm != td->current_pgm) {
        return po;
    }
    return po & ~td->runtime_po_state.caller_restrictions;
}

bool runtime_call_context_is_plain(const QoreProgram* pgm) {
    return runtime_call_context_is_plain(thread_data.get(), pgm);
}

bool runtime_call_context_is_plain(const ThreadData* td, const QoreProgram* pgm) {
    assert(td == thread_data.get());
    return (!td->call_program_context || td->call_program_context == pgm)
        && !(td->callback_caller_pgm && td->current_pgm == td->callback_from_pgm);
}

QoreProgram* runtime_get_program(const ThreadData* td) {
    assert(td == thread_data.get());
    return td->current_pgm;
}

const QoreProgram* runtime_get_module_call_program() {
    return thread_data.get()->runtime_po_state.module_pgm;
}

const QoreProgram* runtime_get_module_call_program(const ThreadData* td) {
    assert(td == thread_data.get());
    return td->runtime_po_state.module_pgm;
}

ThreadData* qore_get_thread_data() {
    return thread_data.get();
}

QoreParseOptions runtime_get_effective_parse_options_for(ThreadData* td, const QoreProgram* pgm) {
    assert(td == thread_data.get());
    return pgm ? apply_runtime_po_override(td, qore_program_private::getParseOptions(*pgm)) : td->runtime_po_state.po;
}

bool runtime_module_call_inherits_caller_restrictions(const QoreProgram* caller_pgm) {
    return runtime_module_call_inherits_caller_restrictions(thread_data.get(), caller_pgm);
}

bool runtime_module_call_inherits_caller_restrictions(ThreadData* td, const QoreProgram* caller_pgm) {
    if (!td) {
        return false;
    }
    // module code running for a sandboxed caller passes the caller's restrictions on
    if (td->runtime_po_state.sandboxed || td->runtime_po_state.module_pgm) {
        return true;
    }
    // a thread that runs for sandboxed code
    for (const QoreSandboxContext* ctx : {td->sandbox_context, td->inherited_sandbox_context}) {
        if (ctx && (ctx->manager || ctx->policy_manager)) {
            return true;
        }
    }
    return qore_program_private::isSandboxed(caller_pgm)
        || (td->current_pgm != caller_pgm && qore_program_private::isSandboxed(td->current_pgm));
}

//! returns true if the application of a SandboxManager::callGoverned() call applies to the code of \a pgm: the code of
//! the host that made the call, module code, or builtin code; not the code of another Program that the factory calls
static bool qore_governed_app_applies(ThreadData* td, const QoreProgram* pgm) {
    return td->governed_app_pgm_id
        && (!pgm || pgm == td->governed_host_pgm || qore_program_is_module_inline(pgm));
}

bool qore_governed_call_owns_creation() {
    ThreadData* td = thread_data.get();
    return td && td->governed_call_owns && qore_governed_app_applies(td, td->current_pgm);
}

qore_program_id_t runtime_get_module_call_app_id(const QoreProgram* caller_pgm) {
    ThreadData* td = thread_data.get();
    if (td->runtime_po_state.module_pgm) {
        return td->runtime_po_state.app_pgm_id;
    }
    // the work of a SandboxManager::callGoverned() call belongs to the application of the governed Program
    if (qore_governed_app_applies(td, caller_pgm)) {
        return td->governed_app_pgm_id;
    }
    return caller_pgm ? caller_pgm->getProgramId() : 0;
}

bool qore_sandbox_policy_elevated() {
    ThreadData* td = thread_data.get();
    // SandboxManager::callWithSystemPolicy() and the capabilities of SandboxManager::createSystemPolicyCall() push a
    // policy barrier (QoreSandboxPolicyBarrierHelper)
    if (!td || !td->sandbox_policy_barrier) {
        return false;
    }
    // a sandboxed Program entered inside the barrier governs its code and the code that it calls, also by its flag
    // alone (a Program that sandboxed code created has no manager of its own)
    if (qore_program_is_sandboxed(td->current_pgm)) {
        return false;
    }
    const ProgramThreadCountContextHelper* barrier_ctx = td->sandbox_policy_barrier_ctx.back();
    for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch && ch != barrier_ctx;
            ch = ch->getOldContext()) {
        if (qore_program_is_sandboxed(ch->getOldProgram())) {
            return false;
        }
    }
    // and so does the policy of the sandbox of any other code inside the barrier (the provenance of an object or a
    // closure created by sandboxed code); fails closed: not elevated if it cannot be resolved for lack of memory
    try {
        // fails closed (issue #6942): code that a policy governs whose policy cannot be resolved is not elevated
        ReferenceHolder<QoreSandboxManager> sm(qore_sandbox_policy_fail_closed(find_thread_base_policy_ref()), nullptr);
        return !sm;
    } catch (std::bad_alloc&) {
        return false;
    }
}

bool qore_host_code_sandboxed_app_id(qore_program_id_t& app_id, const QoreProgram* host,
        const qore_program_id_t* callback_app, int sandboxed) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the work of a SandboxManager::callGoverned() call belongs to the application of the governed Program: judged by
    // the host Program, as the current Program is the module's where module code that it calls asks
    if (qore_governed_app_applies(td, host)) {
        return false;
    }
    auto set = [&app_id] (qore_program_id_t id) -> bool {
        // a sandbox that no known Program set: the code acts for no application
        app_id = id ? id : QORE_NO_PROGRAM_ID;
        return true;
    };
    // the sandboxed code that called the host code on this thread: a sandboxed caller that a parse or module load hid
    // first, as in qore_caller_is_sandboxed(), then the innermost sandboxed Program entered on the thread; also inside
    // the callback of an operation, whose application is not that of sandboxed code that the callback calls
    if (td->sandboxed_caller) {
        return set(td->sandboxed_caller->getAppId());
    }
    qore_program_id_t caller_id = 0;
    if (thread_has_sandboxed_program(td, &caller_id)) {
        return set(caller_id);
    }
    // the work of a thread that module code started, and the work that it hands off, runs for no application, also
    // where the module's closure that the thread runs carries the sandbox of the caller whose call started it
    if (thread_work_for_no_app(td)) {
        app_id = QORE_NO_PROGRAM_ID;
        return true;
    }
    // the application that the code that created the object or the closure that runs acted for
    for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
        const QoreSandboxContext* ctx = frame->getContext();
        if (ctx->manager || ctx->policy_manager || ctx->provenance_manager || ctx->provenance_policy_manager) {
            return set(ctx->app_id);
        }
    }
    if (callback_app) {
        app_id = *callback_app;
        return true;
    }
    if (sandboxed < 0) {
        sandboxed = qore_caller_is_sandboxed() ? 1 : 0;
    }
    if (!sandboxed) {
        return false;
    }
    // the operation or the task that the thread continues
    if (td->sandbox_context && (td->sandbox_context->manager || td->sandbox_context->policy_manager)) {
        return set(td->sandbox_context->app_id);
    }
    // the code that started the thread or submitted the task
    if (const QoreSandboxContext* ctx = td->inherited_sandbox_context) {
        return set(ctx->app_id);
    }
    // sandboxed by a Program on the call stack that the walk above did not report, or a sandbox that could not be
    // resolved: no known application (fails closed)
    app_id = QORE_NO_PROGRAM_ID;
    return true;
}

qore_program_id_t qore_host_code_app_id(const QoreProgram* host, int sandboxed) {
    if (qore_sandbox_policy_elevated()) {
        return runtime_get_module_call_app_id(host);
    }
    qore_program_id_t app_id;
    if (qore_host_code_sandboxed_app_id(app_id, host, qore_aio_callback_app_id(), sandboxed)) {
        return app_id;
    }
    return runtime_get_module_call_app_id(host);
}

qore_program_id_t runtime_get_sandboxed_call_app_id(ThreadData* td, const QoreProgram* caller_pgm) {
    // module code that calls module code for a sandboxed caller passes the caller's application on
    if (td->runtime_po_state.sandboxed && td->runtime_po_state.app_pgm_id
            && td->runtime_po_state.override_pgm == caller_pgm) {
        return td->runtime_po_state.app_pgm_id;
    }
    // a module is no application: module code that calls module code for no recorded application (the callback of an
    // operation that a worker thread runs, for example) gives none, and the application is then that of the callback
    // or of the calling code (see AsyncIoControllerPriv::callerAppId())
    if (caller_pgm && qore_program_is_module(caller_pgm) && !td->runtime_po_state.module_pgm) {
        return 0;
    }
    // the module code that trusted code calls after it elevated explicitly acts for that code's own application
    // (qore#7148): the caller of a call that a builtin makes in the elevation (a call reference given to
    // SandboxManager::callWithSystemPolicy()) can be the sandboxed code that called the trusted code, but no sandboxed
    // code runs inside the elevation (see qore_sandbox_policy_elevated()), so the trusted Program is the current one
    if (qore_sandbox_policy_elevated()) {
        const QoreProgram* trusted = (caller_pgm && !qore_program_is_sandboxed(caller_pgm)) ? caller_pgm
            : td->current_pgm;
        if (trusted && !qore_program_is_module(trusted) && !qore_program_is_sandboxed(trusted)) {
            return runtime_get_module_call_app_id(trusted);
        }
    }
    // the host's code acts for the sandboxed code that it runs for, and so does the module code that it calls
    // (qore#7148)
    if (caller_pgm && !qore_program_is_module(caller_pgm) && !qore_program_is_sandboxed(caller_pgm)) {
        // called only where the caller's restrictions are inherited (runtime_module_call_inherits_caller_restrictions()),
        // that is where a sandbox governs the code, so the full lookup of qore_caller_is_sandboxed() is not needed
        return qore_host_code_app_id(caller_pgm, 1);
    }
    return runtime_get_module_call_app_id(caller_pgm);
}

uint64_t qore_new_work_generation() {
    static std::atomic<uint64_t> gen{0};
    return gen.fetch_add(1, std::memory_order_relaxed) + 1;
}

uint64_t runtime_get_thread_generation() {
    ThreadData* td = thread_data.get();
    return td ? td->work_gen : 0;
}

QoreWorkGenerationHelper::QoreWorkGenerationHelper(uint64_t gen) {
    if (!gen) {
        return;
    }
    td = thread_data.get();
    if (td) {
        old_gen = td->work_gen;
        td->work_gen = gen;
    }
}

QoreWorkGenerationHelper::~QoreWorkGenerationHelper() {
    if (td) {
        td->work_gen = old_gen;
    }
}

qore_program_id_t runtime_get_sandboxed_module_call_app_id() {
    ThreadData* td = thread_data.get();
    if (!td || !td->runtime_po_state.sandboxed || !td->runtime_po_state.override_pgm
            || td->runtime_po_state.override_pgm != td->current_pgm) {
        return 0;
    }
    return td->runtime_po_state.app_pgm_id;
}

bool runtime_get_module_caller_app(qore_program_id_t& app_pgm_id) {
    ThreadData* td = thread_data.get();
    // module code running for a restricted caller, or for none (application 0): the code of a thread that module
    // code started, which serves no caller of its own; its timers are untagged, and it can cancel only untagged
    // timers, so that it cannot be used to cancel the timers of an application (qore#6208)
    if (!td->runtime_po_state.module_pgm || td->runtime_po_state.module_pgm != td->current_pgm) {
        // the work of a SandboxManager::callGoverned() call belongs to the application of the governed Program
        if (qore_governed_app_applies(td, td->current_pgm)) {
            app_pgm_id = td->governed_app_pgm_id;
            return true;
        }
        return false;
    }
    app_pgm_id = td->runtime_po_state.app_pgm_id;
    return true;
}

//! the identities of the capability scopes, unique in the process
static std::atomic<uint64_t> capability_scope_gen{0};

int thread_push_capability_scope(const QoreHashNode* caps, bool replace, size_t& level, uint64_t& gen,
        ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    // a set of any code: the hash given can be typed, and the values of the sets it is merged with have other types
    ReferenceHolder<QoreHashNode> set(new QoreHashNode(autoTypeInfo), xsink);
    if (!replace && !td->capability_scopes.empty()) {
        set->merge(td->capability_scopes.back().caps, xsink);
        if (*xsink) {
            return -1;
        }
    }
    set->merge(caps, xsink);
    if (*xsink) {
        return -1;
    }
    gen = ++capability_scope_gen;
    // the holder keeps the set if the push raises
    td->capability_scopes.push_back(ThreadData::CapabilityScope{*set, gen});
    set.release();
    level = td->capability_scopes.size();
    return 0;
}

void thread_pop_capability_scope(size_t level, uint64_t gen, ExceptionSink* xsink) {
    ThreadData* td = thread_data.get();
    // a scope of another thread, or one that an outer scope has already left, changes nothing
    if (!level || level > td->capability_scopes.size() || td->capability_scopes[level - 1].gen != gen) {
        return;
    }
    td->releaseCapabilityScopes(level - 1, xsink);
}

QoreHashNode* thread_get_capabilities() {
    ThreadData* td = thread_data.get();
    // an empty set (an independent scope) is no set
    return td->capability_scopes.empty() || td->capability_scopes.back().caps->empty()
        ? nullptr
        : td->capability_scopes.back().caps->hashRefSelf();
}

// returns the description and the parse option name of the first domain in \a denied, thread control first
static void get_denied_domain_desc(const QoreParseOptions& denied, const char*& desc, const char*& po_name,
        const char*& caller_desc) {
    if (denied & QoreParseOptions(QDOM_THREAD_CONTROL)) {
        desc = "thread control";
        po_name = "PO_NO_THREAD_CONTROL";
        caller_desc = "control threads";
    } else if (denied & QoreParseOptions(QDOM_PROCESS)) {
        desc = "process control";
        po_name = "PO_NO_PROCESS_CONTROL";
        caller_desc = "control the process";
    } else {
        desc = "the functional domain of this call";
        po_name = "its parse options";
        caller_desc = "use it";
    }
}

static int check_module_owned_code(const ResolvedCallReferenceNode* rcr, int64 domain, const char* name,
        const char* action, ExceptionSink* xsink);

int qore_check_module_owned_code(const QoreValue code, int64 domain, const char* name, const char* action,
        ExceptionSink* xsink) {
    qore_type_t t = code.getType();
    return check_module_owned_code(t == NT_RUNTIME_CLOSURE || t == NT_FUNCREF
        ? code.get<const ResolvedCallReferenceNode>() : nullptr, domain, name, action, xsink);
}

int qore_check_module_owned_code(const ResolvedCallReferenceNode* code, int64 domain, const char* name,
        const char* action, ExceptionSink* xsink) {
    return check_module_owned_code(code, domain, name, action, xsink);
}

int qore_check_thread_callable(const QoreValue v, int64 domain, const char* name, ExceptionSink* xsink) {
    assert(xsink);
    QoreParseOptions denied = qore_callable_authored_restrictions_po(v) & QoreParseOptions(domain);
    if (!denied) {
        return 0;
    }
    if (denied & QoreParseOptions(QDOM_THREAD_CONTROL)) {
        xsink->raiseException("PERMISSION-DENIED", "%s: the code was created by code that may not control threads "
            "(PO_NO_THREAD_CONTROL), so it cannot be run in another thread", name);
    } else {
        xsink->raiseException("PERMISSION-DENIED", "%s: the code was created by code that may not use the thread "
            "classes (PO_NO_THREAD_CLASSES), so it cannot be run in another thread", name);
    }
    return -1;
}

int qore_check_thread_callable(const ResolvedCallReferenceNode* code, int64 domain, const char* name,
        ExceptionSink* xsink) {
    return code
        ? qore_check_thread_callable(QoreValue(const_cast<ResolvedCallReferenceNode*>(code)), domain, name, xsink)
        : 0;
}

// returns true if the call is made by the expression of the background operator that the thread runs: only builtin
// frames (call_function(), for example) are between the call and the expression's frame; \a callee_frame_pushed
// means that the current frame is the call's own
static bool qore_background_expression_call(const ThreadData* td, bool callee_frame_pushed) {
    const QoreStackLocation* f = td->current_stack_location.load(std::memory_order_relaxed);
    if (callee_frame_pushed && f && f != td->bg_expr_frame) {
        f = f->getNext();
    }
    while (f && f != td->bg_expr_frame && f->getCallType() == CT_BUILTIN) {
        f = f->getNext();
    }
    return f == td->bg_expr_frame;
}

static void raise_background_expression_call(ExceptionSink* xsink) {
    xsink->raiseException("PERMISSION-DENIED", "background operator: the code that the expression calls was created "
        "by code that may not control threads (PO_NO_THREAD_CONTROL), so it cannot be run in another thread");
}

// a body of its own, not a call of the overload with the thread's data, so that its callers are compiled as before
int qore_check_background_direct_entry(const QoreProgram* code_pgm, bool callee_frame_pushed, ExceptionSink* xsink) {
    const ThreadData* td = thread_data.get();
    if (!td->bg_expr_frame
            || !(qore_program_authored_restrictions_po(code_pgm) & QoreParseOptions(QDOM_THREAD_CONTROL))
            || !qore_background_expression_call(td, callee_frame_pushed)) {
        return 0;
    }
    raise_background_expression_call(xsink);
    return -1;
}

int qore_check_background_direct_entry(const ThreadData* td, const QoreProgram* code_pgm, bool callee_frame_pushed,
        ExceptionSink* xsink) {
    assert(td == thread_data.get());
    if (!td->bg_expr_frame
            || !(qore_program_authored_restrictions_po(code_pgm) & QoreParseOptions(QDOM_THREAD_CONTROL))
            || !qore_background_expression_call(td, callee_frame_pushed)) {
        return 0;
    }
    raise_background_expression_call(xsink);
    return -1;
}

int qore_check_background_direct_call(ExceptionSink* xsink) {
    const ThreadData* td = thread_data.get();
    if (!td->bg_expr_frame || !qore_background_expression_call(td, false)) {
        return 0;
    }
    raise_background_expression_call(xsink);
    return -1;
}

int qore_check_background_direct_callable(const QoreValue v, ExceptionSink* xsink) {
    const ThreadData* td = thread_data.get();
    if (!td->bg_expr_frame || !qore_background_expression_call(td, false)) {
        return 0;
    }
    if (!(qore_callable_authored_restrictions_po(v) & QoreParseOptions(QDOM_THREAD_CONTROL))) {
        return 0;
    }
    raise_background_expression_call(xsink);
    return -1;
}

// rcr is the code, or nullptr if the value is not code
static int check_module_owned_code(const ResolvedCallReferenceNode* rcr, int64 domain, const char* name,
        const char* action, ExceptionSink* xsink) {
    assert(xsink);
    ThreadData* td = thread_data.get();
    // only module code running in its own Program for a caller with restrictions is checked
    if (!td->runtime_po_state.module_pgm || td->runtime_po_state.module_pgm != td->current_pgm) {
        return 0;
    }
    // the restrictions of the caller that the call needs: running code asynchronously, or with cancellation
    // deferred, is thread control
    QoreParseOptions needed = QoreParseOptions(domain | QDOM_THREAD_CONTROL) & td->runtime_po_state.caller_restrictions;
    if (!needed) {
        return 0;
    }
    // the options of the Program whose code would run: that of a method's class for a method reference, the one that
    // defines a function for a function reference; code without a Program of its own (a call reference to a builtin)
    // runs with no restrictions at all, and code whose Program has been deleted cannot run
    QoreParseOptions code_po;
    int code_rc = rcr ? qore_call_reference_code_parse_options(rcr, code_po, xsink) : 0;
    const bool pgm = code_rc > 0;
    QoreParseOptions denied = pgm ? (code_po & needed) : needed;
    if (!denied) {
        return 0;
    }
    const char* desc;
    const char* po_name;
    const char* caller_desc;
    get_denied_domain_desc(denied, desc, po_name, caller_desc);
    if (!rcr) {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s: the timer data is not code; module code running for a "
            "caller that may not %s can %s only code of a Program that may", name, caller_desc, action);
    } else if (code_rc < 0) {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s: the callback's Program has been deleted; module code "
            "running for a caller that may not %s can %s only code of a Program that may", name, caller_desc, action);
    } else if (!pgm) {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s: the callback is a call reference to builtin code, "
            "which has no Program; module code running for a caller that may not %s can %s only code of a Program "
            "that may", name, caller_desc, action);
    } else {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s: the callback's Program does not allow %s (%s); module "
            "code running for a caller that may not %s can %s only code of a Program that may", name, desc, po_name,
            caller_desc, action);
    }
    return -1;
}

RuntimeParseOptionsOverrideHelper::RuntimeParseOptionsOverrideHelper(const QoreParseOptions& mask,
        const QoreParseOptions& value) {
    QoreCallParseOptionsOverride o;
    o.mask = mask;
    o.value = value;
    set(o);
}

RuntimeParseOptionsOverrideHelper::RuntimeParseOptionsOverrideHelper(const QoreCallParseOptionsOverride& o) {
    set(o);
}

void RuntimeParseOptionsOverrideHelper::set(const QoreCallParseOptionsOverride& o) {
    set(o.td ? o.td : thread_data.get(), o);
}

void RuntimeParseOptionsOverrideHelper::set(ThreadData* td, const QoreCallParseOptionsOverride& o, bool new_gen) {
    // the caller restrictions apply only to the code of the given module Program
    assert(!o.caller_restrictions || o.module_pgm);
    assert(!state);
    assert(td == thread_data.get());
    state = &td->runtime_po_state;
    old = *state;
    state->override_mask = o.mask;
    state->override_value = o.value;
    // the options that an override replaces are none, or those that module code takes from its own Program
    assert(!o.replace || o.replace == QoreParseOptions(QORE_MODULE_OWN_ACCESS_OPTIONS));
    state->override_replace = static_cast<bool>(o.replace & o.mask);
    state->caller_restrictions = o.caller_restrictions;
    // restored with the state (see GrantSnapshot); a call of module code that passes on the restrictions in effect
    // keeps their generation: trusted code inside a host grant that calls another module passes on those of the code
    // that established the grant, which are not set inside it
    // (the restrictions of code compiled in another Program than the one it runs in count as such restrictions: module
    // code that such code calls keeps them, qore#7202)
    state->caller_restrictions_gen = (!new_gen && (o.caller_restrictions || o.code_pgm)
            && o.caller_restrictions == old.caller_restrictions && o.code_pgm == old.code_pgm)
        ? old.caller_restrictions_gen : ++td->restriction_gen;
    state->code_pgm = o.code_pgm;
    // (a call of a lent object's method sets its override before the capability frame (CodeEvaluationHelper), so the
    // frame's snapshot holds it; the JIT and IR fast method paths, which set the override after the Program was
    // entered, leave such calls, which enter another Program, to it (qore_object_private::
    // fastMethodCallMayEnterCapability(), qore#5719); if one took one, it would fail closed: the override's new
    // generation would only make the method refuse what the frame lends, qore#7052)
    state->module_pgm = o.module_pgm;
    state->app_pgm_id = o.app_pgm_id;
    state->sandboxed = o.sandboxed;
    state->override_pgm = o.override_pgm;
    state->po = apply_runtime_po_override(td, state->po);
}

void RuntimeParseOptionsOverrideHelper::setCleared() {
    setCleared(thread_data.get());
}

void RuntimeParseOptionsOverrideHelper::setCleared(ThreadData* td) {
    assert(!state);
    state = &td->runtime_po_state;
    old = *state;
    // an empty override leaves the runtime parse options as they are (see apply_runtime_po_override())
    QoreParseOptions po = state->po;
    *state = QoreRuntimePoState();
    state->po = po;
    // the cleared state records no restrictions of a sandboxed caller, so it needs no generation of its own: a host
    // grant (see GrantSnapshot) that counts them, or does not, finds none, and a later setting of restrictions inside
    // it differs from the empty ones and takes a new generation (see set()); this is the path of every call of user
    // code that is not module code, which costs no more than it did before qore#6844
}

void RuntimeParseOptionsOverrideHelper::setClearedIfNeeded(ThreadData* td) {
    if (__builtin_expect(!td->runtime_po_state.isCleared(), 0)) {
        setCleared(td);
    }
}

bool runtime_suspend_module_own_access_override() {
    QoreRuntimePoState& state = thread_data.get()->runtime_po_state;
    if (!state.override_replace) {
        return false;
    }
    // the other options of the override stay: they only narrow the options of the Program entered (see
    // apply_runtime_po_override())
    state.override_replace = false;
    return true;
}

void runtime_resume_module_own_access_override() {
    QoreRuntimePoState& state = thread_data.get()->runtime_po_state;
    // every override set while the call ran has been restored
    assert(!state.override_replace);
    assert(state.override_mask);
    state.override_replace = true;
}

void QoreThreadRuntimeParseOptions::refPrograms() {
    if (lent_target) {
        const_cast<QoreProgram*>(lent_target)->depRef();
    }
    if (lent_borrower) {
        const_cast<QoreProgram*>(lent_borrower)->depRef();
    }
    if (override.code_pgm) {
        const_cast<QoreProgram*>(override.code_pgm)->depRef();
    }
    if (override.module_pgm) {
        const_cast<QoreProgram*>(override.module_pgm)->depRef();
    }
    if (override.override_pgm) {
        const_cast<QoreProgram*>(override.override_pgm)->depRef();
    }
}

void QoreThreadRuntimeParseOptions::derefPrograms() {
    if (lent_target) {
        const_cast<QoreProgram*>(lent_target)->depDeref();
    }
    if (lent_borrower) {
        const_cast<QoreProgram*>(lent_borrower)->depDeref();
    }
    if (override.code_pgm) {
        const_cast<QoreProgram*>(override.code_pgm)->depDeref();
    }
    if (override.module_pgm) {
        const_cast<QoreProgram*>(override.module_pgm)->depDeref();
    }
    if (override.override_pgm) {
        const_cast<QoreProgram*>(override.override_pgm)->depDeref();
    }
}

QoreThreadRuntimeParseOptions QoreThreadRuntimeParseOptions::captureForThread() {
    QoreThreadRuntimeParseOptions rv = capture();
    rv.override.app_pgm_id = 0;
    // the thread's work is its own (qore#7010)
    rv.work_gen = 0;
    rv.new_work = true;
    return rv;
}

bool QoreThreadRuntimeParseOptions::currentRestrictsNothing() {
    ThreadData* td = thread_data.get();
    // the options that grant or deny access: the functional domains and the positive options
    static const QoreParseOptions access_options = QoreParseOptions(QDOM_ALL) | QoreParseOptions::POSITIVE_OPTIONS;
    return !(td->runtime_po_state.po & access_options)
        && !td->runtime_po_state.override_mask
        && !td->runtime_po_state.override_value
        && !td->runtime_po_state.override_replace
        && !td->runtime_po_state.caller_restrictions
        && !td->runtime_po_state.module_pgm
        && !td->runtime_po_state.app_pgm_id
        && !td->runtime_po_state.sandboxed
        && !td->runtime_po_state.override_pgm
        && !td->runtime_po_state.code_pgm
        // the restrictions for the creation of Programs that the thread carries are carried to the threads and the
        // work of its code (qore#8023)
        && !qore_thread_carries_program_creation()
        // module code called by restricted code passes the restrictions on to the threads that it starts (qore#6337),
        // but not the initialization of library module code, and the code of an object or call reference that
        // restricted code created (qore#6520); by the rule of the checks of the caller's domains (qore#6844)
        && !qore_get_calling_code_restrictions(td, false);
}

QoreThreadRuntimeParseOptions QoreThreadRuntimeParseOptions::capture() {
    ThreadData* td = thread_data.get();
    QoreThreadRuntimeParseOptions rv;
    rv.po = td->runtime_po_state.po;
    rv.override.mask = td->runtime_po_state.override_mask;
    rv.override.value = td->runtime_po_state.override_value;
    rv.override.replace = td->runtime_po_state.override_replace
        ? QoreParseOptions(QORE_MODULE_OWN_ACCESS_OPTIONS) : QoreParseOptions();
    rv.override.caller_restrictions = td->runtime_po_state.caller_restrictions;
    rv.override.module_pgm = td->runtime_po_state.module_pgm;
    rv.override.app_pgm_id = td->runtime_po_state.app_pgm_id;
    rv.override.sandboxed = td->runtime_po_state.sandboxed;
    rv.override.override_pgm = td->runtime_po_state.override_pgm;
    // code compiled in another Program than the one it runs in starts the thread as that Program's code (qore#7202)
    rv.override.code_pgm = td->runtime_po_state.code_pgm;
    // the restrictions of the code that starts the thread or registers the callback, by the rule of the checks of the
    // caller's domains (qore#6844): a thread that the initialization of library module code starts is not started by
    // the code that loads it; one that the code of an object or call reference that restricted code created starts
    // runs for that code (qore#6520); one that trusted code starts in a host grant does not run for the code that
    // established it in the lent domains
    rv.caller_domain_restrictions = qore_get_calling_code_restrictions(td, false);
    // and as the checks that a lent object's method does not lend see them: a thread that such a method starts runs
    // for the borrower there (qore#6844)
    rv.lent_to_domain_restrictions = qore_get_lent_to_restrictions(td);
    // the restrictions that a Program that that code would create takes, which the creation of Programs on the thread
    // counts instead: code that may lift the restrictions of its children keeps that in the threads that it starts and
    // the callbacks that it registers (qore#7039)
    rv.program_creation.record(rv.caller_domain_restrictions, rv.lent_to_domain_restrictions);
    // the work that runs with the options continues the work of the capturing code (qore#7010)
    rv.work_gen = td->work_gen;
    rv.refPrograms();
    return rv;
}

void QoreThreadRuntimeParseOptions::setLentCall(const QoreProgram* target, const QoreProgram* borrower) {
    assert(!lent);
    lent = true;
    lent_target = target;
    lent_borrower = borrower;
    if (lent_target) {
        const_cast<QoreProgram*>(lent_target)->depRef();
    }
    if (lent_borrower) {
        const_cast<QoreProgram*>(lent_borrower)->depRef();
    }
}

void QoreThreadRuntimeParseOptions::addLentCall() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }
    if (const ThreadData::LentProgramInfo* lpi = qore_lent_program_record(td)) {
        setLentCall(lpi->target, lpi->borrower);
    }
}

QoreThreadRuntimeParseOptions QoreThreadRuntimeParseOptions::captureWithLentCall() {
    QoreThreadRuntimeParseOptions rv = capture();
    rv.addLentCall();
    return rv;
}

QoreThreadRuntimeParseOptions QoreThreadRuntimeParseOptions::captureForThreadWithLentCall() {
    QoreThreadRuntimeParseOptions rv = captureForThread();
    rv.addLentCall();
    return rv;
}

QoreThreadRuntimeParseOptionsHelper::QoreThreadRuntimeParseOptionsHelper(const QoreThreadRuntimeParseOptions* o) {
    if (!o) {
        return;
    }
    ThreadData* td = thread_data.get();
    override_helper.emplace();
    // saves the override and the options in effect, and sets the override
    // the work runs for the code that registered it or started the thread: its restrictions are set here, also when
    // they equal those in effect (inside a host grant, for example)
    override_helper->set(td, o->override, true);
    // the Program that compiled the code that the options were captured for, if the code runs in another Program, is
    // held while they are installed (qore#7202); the dependency reference of the options keeps it allocated
    if (o->override.code_pgm && foreign_hold.hold(const_cast<QoreProgram*>(o->override.code_pgm), nullptr)) {
        foreign_refused = true;
    }
    // the options were computed with the override in the starting thread
    td->runtime_po_state.po = o->po;
    // the restrictions of the code that started the thread (qore#6337)
    old_caller_restrictions = td->thread_caller_restrictions;
    old_caller_restrictions_gen = td->thread_caller_restrictions_gen;
    td->thread_caller_restrictions = o->caller_domain_restrictions;
    td->thread_caller_restrictions_gen = ++td->restriction_gen;
    // and as the checks that a lent object's method does not lend see them (qore#6844)
    old_lent_to_restrictions = td->thread_lent_to_restrictions;
    td->thread_lent_to_restrictions = o->lent_to_domain_restrictions;
    // and the restrictions for the Programs that the code creates (qore#7039)
    old_program_creation = td->thread_program_creation;
    td->thread_program_creation = o->program_creation;
    // the generation of the work: that of the capturing code, a new one for work of its own (qore#7010)
    old_work_gen = td->work_gen;
    if (o->work_gen) {
        td->work_gen = o->work_gen;
    } else if (o->new_work) {
        td->work_gen = qore_new_work_generation();
    }
    // the work runs as part of a lent Program call: the record of the call is pushed for it (qore#7693); the options
    // hold the Programs, so the record's pointers stay valid while it is installed
    if (o->lent) {
        if (o->lent_target) {
            try {
                td->lent_program_info.push_back({o->lent_target, o->lent_borrower});
                lent_pushed = true;
                lent_target = o->lent_target;
            } catch (std::bad_alloc&) {
                // counted below
            }
        }
        // a record that could not be pushed, or that the capturing code could not push either: the work answers as
        // for a borrower that is not known (fails closed)
        if (!lent_pushed) {
            ++td->lent_program_info_failed;
            lent_failed = true;
        }
        if (!qore_lent_program_info_used.load(std::memory_order_relaxed)) {
            qore_lent_program_info_used.store(true, std::memory_order_relaxed);
        }
    }
}

void QoreThreadRuntimeParseOptionsHelper::restoreCallerRestrictions() {
    ThreadData* td = thread_data.get();
    if (lent_pushed) {
        assert(!td->lent_program_info.empty() && td->lent_program_info.back().target == lent_target);
        td->lent_program_info.pop_back();
        lent_pushed = false;
    }
    if (lent_failed) {
        assert(td->lent_program_info_failed);
        --td->lent_program_info_failed;
        lent_failed = false;
    }
    td->thread_caller_restrictions = old_caller_restrictions;
    td->thread_caller_restrictions_gen = old_caller_restrictions_gen;
    td->thread_lent_to_restrictions = old_lent_to_restrictions;
    td->thread_program_creation = old_program_creation;
    td->work_gen = old_work_gen;
}

const QoreProgram* runtime_get_foreign_code_program(ThreadData* td) {
    assert(td == thread_data.get());
    return td->runtime_po_state.code_pgm;
}

bool runtime_module_call_override_in_effect(const QoreProgram* module_pgm) {
    return runtime_module_call_override_in_effect(thread_data.get(), module_pgm);
}

bool runtime_module_call_override_in_effect(ThreadData* td, const QoreProgram* module_pgm) {
    return td && td->runtime_po_state.override_pgm == module_pgm;
}

LoadTimeParseOptionsHelper::LoadTimeParseOptionsHelper(const QoreParseOptions& po) {
    ThreadData* td = thread_data.get();
    old_po = td->runtime_po_state.po;
    old_mask = td->runtime_po_state.override_mask;
    old_value = td->runtime_po_state.override_value;
    old_replace = td->runtime_po_state.override_replace;
    old_caller_restrictions = td->runtime_po_state.caller_restrictions;
    old_caller_restrictions_gen = td->runtime_po_state.caller_restrictions_gen;
    old_module_pgm = td->runtime_po_state.module_pgm;
    old_app_pgm_id = td->runtime_po_state.app_pgm_id;
    old_sandboxed = td->runtime_po_state.sandboxed;
    old_override_pgm = td->runtime_po_state.override_pgm;
    old_code_pgm = td->runtime_po_state.code_pgm;
    td->runtime_po_state.code_pgm = nullptr;
    td->runtime_po_state.override_mask = QoreParseOptions();
    td->runtime_po_state.override_value = QoreParseOptions();
    td->runtime_po_state.override_replace = false;
    td->runtime_po_state.caller_restrictions = QoreParseOptions();
    td->runtime_po_state.caller_restrictions_gen = ++td->restriction_gen;
    td->runtime_po_state.module_pgm = nullptr;
    td->runtime_po_state.app_pgm_id = 0;
    td->runtime_po_state.sandboxed = false;
    td->runtime_po_state.override_pgm = nullptr;
    td->runtime_po_state.po = po;
}

LoadTimeParseOptionsHelper::~LoadTimeParseOptionsHelper() {
    ThreadData* td = thread_data.get();
    td->runtime_po_state.override_mask = old_mask;
    td->runtime_po_state.override_value = old_value;
    td->runtime_po_state.override_replace = old_replace;
    td->runtime_po_state.caller_restrictions = old_caller_restrictions;
    td->runtime_po_state.caller_restrictions_gen = old_caller_restrictions_gen;
    td->runtime_po_state.module_pgm = old_module_pgm;
    td->runtime_po_state.app_pgm_id = old_app_pgm_id;
    td->runtime_po_state.sandboxed = old_sandboxed;
    td->runtime_po_state.override_pgm = old_override_pgm;
    td->runtime_po_state.code_pgm = old_code_pgm;
    td->runtime_po_state.po = old_po;
}

QoreParseOptions runtime_get_parse_options_stack(ExceptionSink* xsink, size_t n) {
    assert(n);
    ThreadData* td = thread_data.get();
    const QoreStackLocation* w = td->current_stack_location.load(std::memory_order_relaxed);
    size_t i = 0;
    //printd(5, "runtime_get_parse_options_stack() n: %d w: %p\n", (int)n, w);
    while (w) {
        if (i == n) {
            return w->getProgram()->getParseOptions();
        }
        ++i;
        w = w->getNext();
    }
    xsink->raiseException("INVALD-STACK-FRAME", "Stack frame " QLLD " is invalid", (int64)n);
    return 0;
}

bool parse_check_parse_option(const QoreParseOptions& o) {
    return (parse_get_parse_options() & o) == o;
}

bool parse_check_restriction(const QoreParseOptions& o) {
    QoreProgram* pgm = getProgram();
    // without a Program there is nothing to record, and the parse options are checked as they are
    return pgm ? (bool)qore_program_private::parseAddDomain(pgm, o) : parse_check_parse_option(o);
}

bool runtime_check_parse_option(const QoreParseOptions& o) {
    return (runtime_get_parse_options() & o) == o;
}

void updateCVarStack(CVNode* ncvs) {
    ThreadData* td = thread_data.get();
    td->cvarstack = ncvs;
}

CVNode* getCVarStack() {
    return (thread_data.get())->cvarstack;
}

void updateVStack(VNode* nvs) {
    ThreadData* td = thread_data.get();
    td->vstack = nvs;
}

VNode* getVStack() {
    return (thread_data.get())->vstack;
}

VNode* update_get_vstack(VNode* vn) {
    ThreadData* td = thread_data.get();
    VNode* rv = td->vstack;
    td->vstack = vn;
    return rv;
}

void save_global_vnode(VNode* vn) {
    ThreadData* td = thread_data.get();
    td->global_vnode = vn;
}

VNode* get_global_vnode() {
    return (thread_data.get())->global_vnode;
}

namespace {
// the class context of the parse-time checks while IR is lowered, analyzed or compiled in this thread (see
// QoreIRClassContextHelper); a thread-local variable of its own, as a background compilation thread has no ThreadData
thread_local const qore_class_private* ir_class_ctx = nullptr;
thread_local bool ir_class_ctx_set = false;
}

QoreIRClassContextHelper::QoreIRClassContextHelper(const qore_class_private* cls) : old_cls(ir_class_ctx),
        old_set(ir_class_ctx_set) {
    ir_class_ctx = cls;
    ir_class_ctx_set = true;
}

QoreIRClassContextHelper::~QoreIRClassContextHelper() {
    ir_class_ctx = old_cls;
    ir_class_ctx_set = old_set;
}

bool QoreIRClassContextHelper::isSet() {
    return ir_class_ctx_set;
}

qore_class_private* parse_get_class_priv() {
    if (ir_class_ctx_set) {
        return const_cast<qore_class_private*>(ir_class_ctx);
    }
    ThreadData* td = thread_data.get();
    // a thread without parse state (a background compilation thread) makes parse-time checks only in the class
    // context of the code that it compiles, which a QoreIRClassContextHelper sets
    assert(td);
    return td ? const_cast<qore_class_private*>(td->current_class) : nullptr;
}

QoreClass* parse_get_class() {
    qore_class_private* cls = parse_get_class_priv();
    return cls ? cls->cls : nullptr;
}

// the parse and commit class contexts that these set are not recorded for the update scopes of shared objects
// (qore#7795): they are set by the parse and commit of code (QoreParseClassHelper, QoreDeferredMethodBindScope, the
// parse of closures and the parse location of a Program), and the code that runs under them, the initializers of
// constants and static variables, runs only while code is parsed or committed; in an update scope, that is only when
// the scope's own trusted code parses or commits code, which the code that it calls in the scope cannot cause.  The
// calls that such code makes switch the class context with the helpers, which record it
void thread_set_class_and_ns(const qore_class_private* new_cls, qore_ns_private* new_ns,
        const qore_class_private*& old_cls, qore_ns_private*& old_ns) {
    ThreadData* td = thread_data.get();
    old_cls = td->current_class;
    old_ns = td->current_ns;
    td->current_class = new_cls;
    td->current_ns = new_ns;
}

void thread_set_class_and_ns(const qore_class_private* new_cls, qore_ns_private* new_ns) {
    ThreadData* td = thread_data.get();
    td->current_class = new_cls;
    td->current_ns = new_ns;
}

void thread_set_ns(qore_ns_private* new_ns, qore_ns_private*& old_ns) {
    ThreadData* td = thread_data.get();
    old_ns = td->current_ns;
    td->current_ns = new_ns;
}

void thread_set_ns(qore_ns_private* new_ns) {
    ThreadData* td = thread_data.get();
    td->current_ns = new_ns;
}

qore_ns_private* parse_get_ns() {
    return thread_data.get()->current_ns;
}

// to save the exception for "rethrow"
QoreException* catch_swap_exception(QoreException* e) {
    ThreadData* td = thread_data.get();
    QoreException* old = td->catchException;
    td->catchException = e;
    return old;
}

// for "rethrow"
QoreException* catch_get_exception() {
    ThreadData* td = thread_data.get();
    //printd(5, "cGE() td: %p e: %p\n", td, td->catchException);
    assert(td->catchException);
    return td->catchException;
}

#ifdef DEBUG
static void qore_dbg_release_finishing_hold();
#endif

//! Waits for the background threads that have released their TID and are finishing; returns -1 if they do not finish
/** A background thread releases its TID (thread_list.deleteDataRelease()) before it runs the thread cleanup functions
    and leaves thread_counter, so thread_list does not count it then; exit() must not run the static destructors
    under it, or it uses the destroyed thread_counter (issue #6405).  Such a thread runs no Qore code any more, so it
    finishes at once, unless a module's thread cleanup function blocks: the wait is bounded, and the process then
    ends with _Exit().  The calling thread's own share of thread_counter (a background thread that calls exit()) is
    not waited for.
*/
static int qore_exit_wait_finishing_threads() {
#ifdef DEBUG
    // a held finishing thread (the debug controls of the tests of issues #6405 and #6412) is released by the wait
    // only if the wait waits for it: a thread that exit() did not wait for is released by the static releaser
    if (thread_counter.getCount() > qore_thread_counter_share) {
        qore_dbg_release_finishing_hold();
    }
#endif
    // a condition wait on thread_counter, which wakes it when a thread leaves it
    return qore_counter_ops(thread_counter).waitForCountAtMost(qore_thread_counter_share, QORE_PROCESS_END_WAIT_MS)
        ? -1 : 0;
}

//! the bound of the wait of the deletion of the Program of the script for the foreign threads that run in it
static std::atomic<int64> qore_process_end_foreign_wait = {QORE_PROCESS_END_WAIT_MS};

int64 qore_process_end_foreign_wait_ms() {
    return qore_process_end_foreign_wait.load(std::memory_order_acquire);
}

void qore_set_process_end_foreign_wait_ms(int64 ms) {
    qore_process_end_foreign_wait.store(ms, std::memory_order_release);
}

namespace {
//! The process-end callbacks (qore_register_process_end_callback(), qore#7191)
/** The process has one (qore_process_end_callbacks()); the unit tests make their own, with their own process ID and
    wait bound (qore_dbg_process_end_cbs_new())
*/
class QoreProcessEndCallbacks {
public:
    //! @param wait_ms the longest wait of a thread that reaches an end point while the callbacks run on another thread
    explicit QoreProcessEndCallbacks(int64 wait_ms) : wait_ms(wait_ms) {
    }

    //! Registers a callback of the process \a pid; returns its ID, or -1 if the process has started to end
    int64 add(qore_process_end_callback_t cb, void* arg, pid_t pid) {
        std::lock_guard<std::mutex> l(m);
        if (!isIdleLocked(pid)) {
            return -1;
        }
        entries.push_back({++next_id, cb, arg, pid, false});
        return next_id;
    }

    //! Deregisters a callback; never waits: 0 if it had not run, 1 if it ran or runs on another thread, -1 if unknown
    int remove(int64 id) {
        std::lock_guard<std::mutex> l(m);
        for (auto i = entries.begin(), e = entries.end(); i != e; ++i) {
            if (i->id == id) {
                int rc = (i->ran || running_id == id) ? 1 : 0;
                entries.erase(i);
                return rc;
            }
        }
        return -1;
    }

    //! Runs the callbacks of the process \a pid once, in the reverse order of their registration
    /** A thread that calls it while another runs the callbacks waits for them at most the wait bound; the thread that
        runs them (a callback that calls exit()) does not wait.

        @return true if this call ran the callbacks
    */
    bool run(qore_process_end_e reason, pid_t pid) {
        std::vector<Entry> snapshot;
        {
            std::unique_lock<std::mutex> l(m);
            if (!isIdleLocked(pid)) {
                if (state == Running && !pthread_equal(runner, pthread_self())) {
#ifdef DEBUG
                    ++waiters;
                    waiter_cond.notify_all();
#endif
                    cond.wait_for(l, std::chrono::milliseconds(wait_ms), [this] () { return state != Running; });
                }
                return false;
            }
            state = Running;
            state_pid = pid;
            runner = pthread_self();
            for (const Entry& e : entries) {
                if (e.pid == pid) {
                    snapshot.push_back(e);
                }
            }
#ifdef DEBUG
            started_cond.notify_all();
#endif
        }
        for (auto i = snapshot.rbegin(), e = snapshot.rend(); i != e; ++i) {
            {
                std::lock_guard<std::mutex> l(m);
                // a callback deregistered meanwhile does not run
                if (!findLocked(i->id)) {
                    continue;
                }
                running_id = i->id;
            }
            try {
                i->cb(reason, i->arg);
            } catch (...) {
                // a callback must not throw; the others run nonetheless
            }
            {
                std::lock_guard<std::mutex> l(m);
                running_id = 0;
                if (Entry* entry = findLocked(i->id)) {
                    entry->ran = true;
                }
            }
        }
        {
            std::lock_guard<std::mutex> l(m);
            state = Done;
        }
        cond.notify_all();
        return true;
    }

#ifdef DEBUG
    //! sets the wait bound
    void setWaitMs(int64 ms) {
        std::lock_guard<std::mutex> l(m);
        wait_ms = ms;
    }

    //! waits until the callbacks have started to run, at most \a timeout_ms; returns true if they have
    bool waitStarted(int64 timeout_ms) {
        std::unique_lock<std::mutex> l(m);
        return started_cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [this] () { return state != Idle; });
    }

    //! waits until a thread waits for the callbacks, at most \a timeout_ms; returns true if one does
    bool waitWaiter(int64 timeout_ms) {
        std::unique_lock<std::mutex> l(m);
        return waiter_cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [this] () { return waiters > 0; });
    }
#endif

private:
    struct Entry {
        int64 id;
        qore_process_end_callback_t cb;
        void* arg;
        //! the process that registered it: a child created with fork() does not run its parent's callbacks
        pid_t pid;
        //! true once it has run
        bool ran;
    };

    enum State {
        Idle,
        Running,
        Done,
    };

    std::mutex m;
    //! signaled when the callbacks have run
    std::condition_variable cond;
    std::vector<Entry> entries;
    int64 next_id = 0;
    State state = Idle;
    //! the process in which the state was set; a child created with fork() has an idle state of its own
    pid_t state_pid = 0;
    //! the thread that runs the callbacks
    pthread_t runner;
    //! the ID of the callback that runs, if any
    int64 running_id = 0;
    int64 wait_ms;
#ifdef DEBUG
    std::condition_variable started_cond;
    std::condition_variable waiter_cond;
    int waiters = 0;
#endif

    bool isIdleLocked(pid_t pid) const {
        return state == Idle || state_pid != pid;
    }

    Entry* findLocked(int64 id) {
        for (Entry& e : entries) {
            if (e.id == id) {
                return &e;
            }
        }
        return nullptr;
    }
};

//! the longest wait of a thread that reaches an end point of the process while the callbacks run on another thread,
//! as exit() waits for the threads that are ending (qore_exit_wait_finishing_threads())
constexpr int64 QORE_PROCESS_END_WAIT_MS = 10 * 1000;

//! the process's callbacks; never destroyed, as they can run while the static objects are destroyed
QoreProcessEndCallbacks* qore_process_end_callbacks() {
    static QoreProcessEndCallbacks* cbs = new QoreProcessEndCallbacks(QORE_PROCESS_END_WAIT_MS);
    return cbs;
}
}

int64_t qore_register_process_end_callback(qore_process_end_callback_t callback, void* arg) {
    if (!callback) {
        return -1;
    }
    return qore_process_end_callbacks()->add(callback, arg, getpid());
}

int qore_deregister_process_end_callback(int64_t id) {
    return qore_process_end_callbacks()->remove(id);
}

void qore_run_process_end_callbacks(qore_process_end_e reason) {
    qore_process_end_callbacks()->run(reason, getpid());
}

#ifdef DEBUG
void qore_dbg_process_end_set_wait_ms(int64 ms) {
    qore_process_end_callbacks()->setWaitMs(ms);
}

bool qore_dbg_process_end_wait_started(int64 timeout_ms) {
    return qore_process_end_callbacks()->waitStarted(timeout_ms);
}

bool qore_dbg_process_end_wait_waiter(int64 timeout_ms) {
    return qore_process_end_callbacks()->waitWaiter(timeout_ms);
}

void* qore_dbg_process_end_cbs_new(int64 wait_ms) {
    return new QoreProcessEndCallbacks(wait_ms);
}

void qore_dbg_process_end_cbs_delete(void* cbs) {
    delete static_cast<QoreProcessEndCallbacks*>(cbs);
}

int64 qore_dbg_process_end_cbs_add(void* cbs, qore_process_end_callback_t cb, void* arg, pid_t pid) {
    return static_cast<QoreProcessEndCallbacks*>(cbs)->add(cb, arg, pid);
}

int qore_dbg_process_end_cbs_remove(void* cbs, int64 id) {
    return static_cast<QoreProcessEndCallbacks*>(cbs)->remove(id);
}

bool qore_dbg_process_end_cbs_run(void* cbs, qore_process_end_e reason, pid_t pid) {
    return static_cast<QoreProcessEndCallbacks*>(cbs)->run(reason, pid);
}

bool qore_dbg_process_end_cbs_wait_started(void* cbs, int64 timeout_ms) {
    return static_cast<QoreProcessEndCallbacks*>(cbs)->waitStarted(timeout_ms);
}

bool qore_dbg_process_end_cbs_wait_waiter(void* cbs, int64 timeout_ms) {
    return static_cast<QoreProcessEndCallbacks*>(cbs)->waitWaiter(timeout_ms);
}
#endif

//! ends the process
/** @param rc the exit status
    @param last_thread true if called after the release of the TID of the last thread that runs Qore code in a child
    process that has no main thread (qore_fork_child_threads_ended()): the calling thread has no TID and its thread
    data are deleted, and its own share of the thread counters is not waited for
*/
static void qore_exit_process_intern(int rc, bool last_thread) {
    qore_exiting.store(true, std::memory_order_relaxed);

    // call exit() in a single-threaded process; flushes file buffers, etc
    // NOTE: the signal handler thread (TID 0) is not counted in getNumThreads(),
    // so when called from the signal handler thread (e.g., SIGTERM handler),
    // other application threads may still be active; we must use _Exit() to
    // avoid running static destructors while other threads access static data
    // External workers remain in tp_thread_counter until their native join,
    // including TLS destruction after releasing their Qore TID. Do not wait for
    // them here: exit() can be called by a worker or while its cleanup is blocked.
    if (last_thread && qore_tp_thread_counter_share) {
        // the calling thread, which has external lifecycle management, does not reach the end of its thread, where
        // the reaper would release its count after joining it (ExternalThreadReaper::complete()): released here
        qore_counter_ops(tp_thread_counter).dec();
        qore_tp_thread_counter_share = 0;
    }
    // the last thread of a child process without a main thread has released its TID (qore#7613): it is not the signal
    // thread, and it is the only thread left that ran Qore code
    bool single_threaded = thread_list.getNumThreads() <= (last_thread ? 0u : 1u)
#ifdef HAVE_SIGNAL_HANDLING
        && (last_thread || q_gettid() > 0)
#endif
        && !tp_thread_counter.getCount()
        && !qore_exit_wait_finishing_threads();
    // the process-end callbacks of the modules run before the process ends, which runs no qore_cleanup() here
    // (qore#7191)
    qore_run_process_end_callbacks(single_threaded ? QPE_EXIT : QPE_QUICK_EXIT);
    if (single_threaded) {
#ifdef HAVE_SIGNAL_HANDLING
        // TID 0 is not included in the application-thread count. Its signal wait can wake during
        // static destruction and access the destroyed manager mutex unless it has been joined.
        // A running callback can depend on this thread, so it requires immediate process exit.
        if (!QSM.stopForExit()) {
            if (last_thread) {
                // as below
                fflush(nullptr);
            }
            _Exit(rc);
        }
#endif
        // The native JIT compiler uses a dedicated C++ thread that is not part of
        // thread_list.  Stop it while LLVM's process-wide state is still intact;
        // otherwise exit() can run LLVM static destructors concurrently with an
        // in-progress ORC materialization.  A compile still in LLVM, which can take without bound, is
        // detached instead of awaited, and its thread is left running; qore_fork_child_quick_exit() below
        // then ends the process with _exit() if it still runs, so that exit() does not destroy LLVM's
        // static objects under it (see QoreJIT::exitQuickly()).
        // Keep compiled code mapped because later atexit callbacks and static destructors can still
        // execute Qore cleanup code after the native compiler has been stopped.
        QoreJIT::instance().stopBackgroundCompiler();
        // The reaper has no Qore TID either. With all external workers joined,
        // stop it before static destruction reaches its condition variable.
        qore_stop_external_thread_reaper();
        // the sandbox watchdog wakes threads through the condition waker, so it is stopped first
        qore_sandbox_watchdog_stop();
        // as is the condition waker; no other thread can be waiting any more
        qore_stop_cond_waker();
        // in a child process whose modules use libraries with exit-time code that is not safe after fork(), the
        // process ends with _exit() after the standard I/O streams are flushed (see qore_fork_child_exit_quickly())
        qore_fork_child_quick_exit(rc);
        exit(rc);
    }
    // do not call exit here since it will try to execute cleanup, which will cause crashes
    // in multithreaded programs; call _Exit() instead
    if (last_thread) {
        // no thread that runs Qore code is left to write to the streams: their buffers are written as when the last
        // thread of the process ends
        fflush(nullptr);
    }
    _Exit(rc);
}

void qore_exit_process(int rc) {
    qore_exit_process_intern(rc, false);
}

#ifdef DEBUG
void qore_dbg_hold_next_thread_start(int ms) {
    std::lock_guard<std::mutex> l(dbg_start_hold->m);
    dbg_start_hold->hold_ms = ms;
    dbg_start_hold->released = false;
    dbg_start_hold->armed.store(ms > 0, std::memory_order_release);
}

bool qore_dbg_wait_thread_start_held(int timeout_ms) {
    std::unique_lock<std::mutex> l(dbg_start_hold->m);
    return dbg_start_hold->cv.wait_for(l, std::chrono::milliseconds(timeout_ms),
        [] () { return dbg_start_hold->held; });
}

void qore_dbg_release_thread_start() {
    std::unique_lock<std::mutex> l(dbg_start_hold->m);
    // a hold that no thread has taken yet is disarmed
    dbg_start_hold->hold_ms = 0;
    dbg_start_hold->armed.store(false, std::memory_order_release);
    dbg_start_hold->released = true;
    dbg_start_hold->cv.notify_all();
    // returns when the held thread has continued, so that a later hold is not ended by this release
    dbg_start_hold->cv.wait(l, [] () { return !dbg_start_hold->held; });
}

void qore_dbg_hold_next_thread_finish(int ms) {
    std::lock_guard<std::mutex> l(dbg_finish_hold->m);
    dbg_finish_hold->hold_ms = ms;
    dbg_finish_hold->released = false;
    dbg_finish_hold->armed.store(dbg_finish_hold->hold_ms > 0 || dbg_finish_hold->tls_hold_ms > 0,
        std::memory_order_release);
}

bool qore_dbg_wait_thread_finish_held(int timeout_ms) {
    std::unique_lock<std::mutex> l(dbg_finish_hold->m);
    return dbg_finish_hold->cv.wait_for(l, std::chrono::milliseconds(timeout_ms),
        [] () { return dbg_finish_hold->held; });
}

//! Holds a background thread that has released its TID, before it leaves thread_counter, if a hold is armed
void qore_dbg_hold_next_thread_tls_exit(int ms) {
    std::lock_guard<std::mutex> l(dbg_finish_hold->m);
    dbg_finish_hold->tls_hold_ms = ms;
    dbg_finish_hold->released = false;
    dbg_finish_hold->armed.store(dbg_finish_hold->hold_ms > 0 || dbg_finish_hold->tls_hold_ms > 0,
        std::memory_order_release);
}

namespace {
//! Holds its thread in its destructor, a thread-local destructor that runs after the thread function returns
/** Then reads thread_counter, as the thread-local destructors of a thread can use the library's static objects: a
    thread that exit() did not wait for reads the destroyed counter (issue #6412).
*/
struct QoreDbgTlsHold {
    int ms = 0;

    ~QoreDbgTlsHold() {
        if (ms <= 0) {
            return;
        }
        {
            std::unique_lock<std::mutex> l(dbg_finish_hold->m);
            dbg_finish_hold->held = true;
            dbg_finish_hold->cv.notify_all();
            dbg_finish_hold->cv.wait_for(l, std::chrono::milliseconds(ms),
                [] () { return dbg_finish_hold->released; });
            if (!dbg_finish_hold->released) {
                // the test fails on this output: the hold must end by the exit() wait or the static releaser
                fputs("qore-dbg: a finishing thread hold ended by its timeout\n", stderr);
            }
            dbg_finish_hold->held = false;
            dbg_finish_hold->cv.notify_all();
        }
        thread_counter.getCount();
    }
};
thread_local QoreDbgTlsHold qore_dbg_tls_hold;
}

//! Arms the thread-local hold of the calling thread if a hold of the next thread's exit is armed
static void qore_dbg_arm_thread_tls_hold() {
    // every thread that finishes gets here: no lock is taken unless a hold is armed (qore#6543)
    if (!dbg_finish_hold->armed.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> l(dbg_finish_hold->m);
    if (dbg_finish_hold->tls_hold_ms > 0) {
        // the first use constructs the thread-local object, whose destructor then runs when the thread ends
        qore_dbg_tls_hold.ms = dbg_finish_hold->tls_hold_ms;
        dbg_finish_hold->tls_hold_ms = 0;
        dbg_finish_hold->armed.store(dbg_finish_hold->hold_ms > 0, std::memory_order_release);
    }
}

static void qore_dbg_hold_thread_finish() {
    // every thread that finishes gets here: no lock is taken unless a hold is armed (qore#6543)
    if (!dbg_finish_hold->armed.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> l(dbg_finish_hold->m);
    int ms = dbg_finish_hold->hold_ms;
    if (ms <= 0) {
        return;
    }
    dbg_finish_hold->hold_ms = 0;
    dbg_finish_hold->armed.store(dbg_finish_hold->tls_hold_ms > 0, std::memory_order_release);
    dbg_finish_hold->held = true;
    dbg_finish_hold->cv.notify_all();
    dbg_finish_hold->cv.wait_for(l, std::chrono::milliseconds(ms), [] () { return dbg_finish_hold->released; });
    if (!dbg_finish_hold->released) {
        // the test fails on this output: the hold must end by the exit() wait or the static releaser
        fputs("qore-dbg: a finishing thread hold ended by its timeout\n", stderr);
    }
    dbg_finish_hold->held = false;
    dbg_finish_hold->cv.notify_all();
}

//! Releases a held finishing thread because exit() waits for it (see qore_exit_wait_finishing_threads())
static void qore_dbg_release_finishing_hold() {
    std::lock_guard<std::mutex> l(dbg_finish_hold->m);
    if (dbg_finish_hold->held) {
        dbg_finish_hold->released = true;
        dbg_finish_hold->cv.notify_all();
    }
}

void qore_dbg_release_thread_finish_hold() {
    qore_dbg_release_finishing_hold();
}

bool qore_dbg_wait_thread_counter_at_most(int count, int timeout_ms) {
    return !qore_counter_ops(thread_counter).waitForCountAtMost(count, timeout_ms);
}
#endif

// sets up the signal thread entry in the thread list
int get_signal_thread_entry() {
    return thread_list.getSignalThreadEntry();
}

// returns tid allocated for thread
int get_thread_entry(bool reuse_last) {
    return thread_list.get(QTS_NA, reuse_last);
}

void deregister_thread(int tid) {
    thread_list.release(tid);
}

void deregister_signal_thread() {
    thread_list.release(0);
}

void delete_signal_thread() {
    thread_list.deleteDataReleaseSignalThread();
}

// should only be called from the new thread
void register_thread(int tid, pthread_t ptid, QoreProgram* p, bool foreign, int flags) {
    thread_list.activate(tid, ptid, p, foreign, flags);
}

void end_thread_cancellation(bool terminating) {
    thread_list.clearCancel(q_gettid());
    // the cancellation scopes linked since the task began (all of them when the thread ends): a scope that outlives
    // its task or thread (stored or returned) never cancels the code that the thread runs later; the scopes of the
    // code around a task are kept
    if (ThreadData* td = thread_data.get()) {
        if (td->cancel_scope_head) {
            td->releaseCancelScopes(terminating ? 0 : td->cancel_scope_task_mark);
        }
        td->cancel_scope_task_mark = td->cancel_scope_seq;
    }
    if (terminating) {
        // no request delivered from here on can take effect either; the deferral needs no matching
        // pop because it lives in the thread data, which is deleted as the thread finishes
        qore_push_cancel_deferral();
    }
}

static void qore_thread_cleanup(void* n = nullptr) {
#ifdef HAVE_MPFR_BUILDOPT_TLS_P
    // only call mpfr_free_cache if MPFR uses TLS
    if (mpfr_buildopt_tls_p()) {
        mpfr_free_cache();
    }
#endif
}

//! Runs qore_thread_cleanup() once: where run() is called, or when the thread function's scope is left without it
/** It replaces pthread_cleanup_push()/pthread_cleanup_pop(1) in q_run_thread() and op_background_thread() (issue
    #5718): on macOS the macros read and write the cleanup stack in the thread's pthread_t
    (pthread_self()->__cleanup_stack), which the system library reuses for a new thread after a detached thread (a
    background thread) has ended.  That reuse is synchronized in the uninstrumented system library, so ThreadSanitizer
    reported the push of a new thread and the pop of an ended background thread as a data race (a false positive; no
    Qore data was shared).  examples/test/runner/test_no_pthread_cleanup.py keeps the macros out of libqore.

    Unlike the macros, the guard does not run the cleanup when the thread is ended with pthread_cancel() or
    pthread_exit(), on any platform; with the macros it ran then only with glibc, whose C++ form of the macros is an
    object whose destructor runs when the thread is unwound, and not with musl or on macOS.  That is acceptable:
    libqore never cancels a thread with pthread_cancel(), its only pthread_exit() is in the signal thread, which is not
    a Qore thread and does not use the guard, and a Qore thread that thread_exit() ends returns normally from its thread
    function, which runs the cleanup at run().
*/
class QoreThreadCleanupGuard {
public:
    DLLLOCAL QoreThreadCleanupGuard() = default;

    DLLLOCAL ~QoreThreadCleanupGuard() {
        run();
    }

    //! Runs the cleanup now, if it has not run yet
    DLLLOCAL void run() {
        if (!done) {
            done = true;
            qore_thread_cleanup();
        }
    }

    QoreThreadCleanupGuard(const QoreThreadCleanupGuard&) = delete;
    QoreThreadCleanupGuard& operator=(const QoreThreadCleanupGuard&) = delete;

private:
    bool done = false;
};

bool q_thread_is_foreign() noexcept {
    ThreadData* td = thread_data.get();
    return td && td->foreign;
}

int q_register_foreign_thread() {
    // see if the current thread has already been registered
    ThreadData* td = thread_data.get();
    if (td) {
        return QFT_REGISTERED;
    }

    // get a TID for the new thread
    int tid = get_thread_entry(true);

    if (tid == -1) {
        return QFT_ERROR;
    }

    thread_list.activate(tid, pthread_self(), nullptr, true);

    return QFT_OK;
}

int q_deregister_foreign_thread() {
    ThreadData* td = thread_data.get();
    if (!td || !td->foreign) {
        return -1;
    }

    // the thread is terminating; cleanup below must not be aborted by a cancellation
    end_thread_cancellation(true);

    // set thread entry as not available while it's being deleted
    thread_list.setStatus(td->tid, QTS_NA);

    ExceptionSink xsink;

    // cleanup thread resources before deleting thread data; cleanup callbacks can execute Qore code
    purge_thread_resources(&xsink);

    // delete any thread data
    td->del(&xsink);

    xsink.handleExceptions();

    // save tid for freeing the thread entry later
    int tid = td->tid;

    // run any thread cleanup functions
    qore_thread_cleanup_list_ops(tclist).exec();

    assert(xsink.isException() || !td->active_exceptions);

    // delete internal thread data structure and release TID entry
    thread_list.deleteDataRelease(tid, true);

    qore_thread_cleanup();

    return 0;
}

int q_reserve_foreign_thread_id() {
    return thread_list.get(QTS_RESERVED);
}

int q_release_reserved_foreign_thread_id(int tid) {
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return -1;
    }

    // release the thread entry
    return thread_list.releaseReserved(tid);
}

int q_register_reserved_foreign_thread(int tid) {
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return -1;
    }

    return thread_list.activateReserved(tid);
}

int q_deregister_reserved_foreign_thread() {
    ThreadData* td = thread_data.get();
    if (!td || !td->foreign) {
        return -1;
    }

    // the thread is terminating; cleanup below must not be aborted by a cancellation, and the TID
    // entry stays QTS_RESERVED, so a request left set here would leak into its next use
    end_thread_cancellation(true);

    // set thread entry as RESERVED immediately
    thread_list.setStatus(td->tid, QTS_RESERVED);

    ExceptionSink xsink;

    // cleanup thread resources before deleting thread data; cleanup callbacks can execute Qore code
    purge_thread_resources(&xsink);

    // delete any thread data
    td->del(&xsink);

    xsink.handleExceptions();

    // run any thread cleanup functions
    qore_thread_cleanup_list_ops(tclist).exec();

    assert(xsink.isException() || !td->active_exceptions);

    // delete internal thread data structure (do not release TID entry)
    thread_list.deleteData(td->tid);

    qore_thread_cleanup();

    return 0;
}

class qore_foreign_thread_priv {};

QoreForeignThreadHelper::QoreForeignThreadHelper()
        : priv(!q_register_foreign_thread() ? (qore_foreign_thread_priv*)1 : 0) {
}

QoreForeignThreadHelper::QoreForeignThreadHelper(int tid)
        : priv(!q_register_reserved_foreign_thread(tid) ? (qore_foreign_thread_priv*)2 : 0) {
}

QoreForeignThreadHelper::~QoreForeignThreadHelper() {
    if (!priv) {
        return;
    }
    if (priv == (qore_foreign_thread_priv*)1) {
        q_deregister_foreign_thread();
    } else {
        assert(priv == (qore_foreign_thread_priv*)2);
        q_deregister_reserved_foreign_thread();
    }
}

QoreForeignThreadHelper::operator bool() const {
    return priv ? true : false;
}

struct ThreadArg {
    q_thread_t f;
    void* arg;
    int tid;
    int flags;
    // Intrusive completion queue: thread exit must not allocate memory.
    ThreadArg* next = nullptr;
    pthread_t native_id{};
    //! the sandbox of the starting code, which governs the new thread as its outermost caller, or nullptr
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    //! the run-time parse options of the starting code, which the new thread runs with unless it does not work on
    //! behalf of the starting code (\ref QTF_NO_SANDBOX_INHERIT), as with the sandbox (qore#6208)
    QoreThreadRuntimeParseOptions runtime_po;
    bool inherit_runtime_po;
    //! the caller Program of the starting code, which the new thread's code has as its caller unless it does not work
    //! on behalf of the starting code (\ref QTF_NO_SANDBOX_INHERIT), as with the sandbox (qore#6852)
    std::unique_ptr<QoreCallerProgramCapture> caller;

    DLLLOCAL ThreadArg(q_thread_t n_f, void* a, int n_tid, int n_flags = QTF_NONE,
            std::unique_ptr<QoreInheritedSandbox>&& n_sandbox = std::unique_ptr<QoreInheritedSandbox>())
            : f(n_f), arg(a), tid(n_tid), flags(n_flags), sandbox(std::move(n_sandbox)),
                inherit_runtime_po(!(n_flags & QTF_NO_SANDBOX_INHERIT)) {
        if (inherit_runtime_po) {
            // the thread runs as part of the lent Program call that starts it, if any (qore#7693)
            runtime_po = QoreThreadRuntimeParseOptions::captureForThreadWithLentCall();
            caller.reset(new QoreCallerProgramCapture);
        }
    }

    DLLLOCAL void run(ExceptionSink* xsink) {
        f(xsink, arg);
    }
};

//! Starts a native thread of the library that runs no Qore code, with every signal blocked
/** Such a thread (a native thread reaper, the condition waker) handles no signals: a process-directed signal must be
    delivered to a thread that expects it (the library's signal thread, or a thread of an embedding application), not
    to it; without this, it would have the signal mask of the thread that starts it, which can be a foreign thread of
    the application with signals unblocked (qore#6433).  The signals of its own faults stay unblocked.  The caller's
    signal mask is restored.

    @return 0 or the error of pthread_create()
*/
static int q_create_native_worker(pthread_t* id, void* (*entry)(void*), void* arg) {
#ifndef _Q_WINDOWS
    sigset_t all, old;
    sigfillset(&all);
    // the signals of a fault of the thread itself stay unblocked: a blocked one is delivered with its default action,
    // so that a crash handler of the application would not run
    for (int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP}) {
        sigdelset(&all, sig);
    }
    if (pthread_sigmask(SIG_SETMASK, &all, &old)) {
        return pthread_create(id, nullptr, entry, arg);
    }
    int rc = pthread_create(id, nullptr, entry, arg);
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    return rc;
#else
    return pthread_create(id, nullptr, entry, arg);
#endif
}

// External-lifecycle threads outlive individual Qore programs. Their completion
// counter must include native TLS destruction, which happens after q_run_thread
// returns. Native reaper threads join completed threads during normal operation
// instead of retaining their stacks until process shutdown. They never execute
// Qore code and are themselves joined before module/threading teardown.
//
// A join waits for the thread's thread-local destructors, which can block (a module's thread-local data, a library's
// per-thread state): a reaper that is about to join a thread first makes sure that another one is waiting for the
// threads that end meanwhile, starting one if none is, so that one slow thread exit does not delay the joins of the
// others (qore#6433).  So there are as many reapers as joins that are under way at the same time, plus one; a reaper
// that has finished a join ends if two others are waiting, so that two remain once the joins are done, which take
// the joins of normal thread exits without starting a thread.  An ended reaper is joined by another one, or by
// stop().
class DLLLOCAL ExternalThreadReaper {
public:
    ~ExternalThreadReaper() {
        // Embedders are required to call qore_cleanup(), but a host process can
        // reach C++ static destruction without doing so. Never destroy the
        // condition variable while the reaper is still waiting on it. A zero
        // external counter means that no worker can still publish completion.
        stop();
        if (head || tail || counted_head) {
            fputs("qore: native thread cleanup queue is not empty during static destruction\n", stderr);
            abort();
        }
    }

    int ensureStarted(ExceptionSink* xsink) {
        AutoLocker al(mutex);
        if (started) {
            return 0;
        }
        int rc = addReaperLocked();
        if (rc) {
            xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc,
                "could not create native thread cleanup worker");
            return -1;
        }
        started = true;
        return 0;
    }

    //! Hands the calling thread, counted in thread_counter, to the reaper; returns false if the reaper does not run
    /** The reaper joins the thread, so that its thread-local destructors have run, and then leaves thread_counter
        for it (issue #6412); a caller for which this returns false detaches itself and leaves thread_counter itself.
    */
    bool completeCounted() {
        CountedThread* t = new (std::nothrow) CountedThread{pthread_self(), nullptr};
        if (!t) {
            return false;
        }
        AutoLocker al(mutex);
        // the record of the thread that called fork() is used whether or not the reaper runs (see isForkThreadLocked())
        if (isForkThreadLocked() || !started || stopping) {
            delete t;
            return false;
        }
        if (counted_tail) {
            counted_tail->next = t;
        } else {
            counted_head = t;
        }
        counted_tail = t;
        condition.signal();
        return true;
    }

    //! Starts the reaper if it is not running; returns false if it cannot be started
    bool ensureStartedQuiet() {
        ExceptionSink xsink;
        if (ensureStarted(&xsink)) {
            xsink.clear();
            return false;
        }
        return true;
    }

    void complete(ThreadArg* arg) {
        arg->native_id = pthread_self();
        {
            AutoLocker al(mutex);
            // the record of the thread that called fork() is used whether or not the reaper runs (see
            // isForkThreadLocked())
            if (!isForkThreadLocked() && started) {
                assert(!stopping && !arg->next);
                if (tail) {
                    tail->next = arg;
                } else {
                    head = arg;
                }
                tail = arg;
                condition.signal();
                return;
            }
        }
        // the thread started before a fork() that it made, and ends in the child, where the reaper of the parent
        // does not exist (see forkChild()) and no thread can join it: it detaches itself and releases what the reaper
        // would have released after joining it (qore#7579); a reaper is not started for it, as it would keep the child
        // alive after its last thread has ended.  It does so also when a thread of the child started a reaper, which
        // cannot join it (see isForkThreadLocked()).  The count is released before the thread's thread-local
        // destructors run, as in completeCounted(): exit() does not wait for them (issue #6412), which cannot be
        // avoided for a thread that no thread can join
        assert(forked);
        pthread_detach(pthread_self());
        delete arg;
        qore_counter_ops(tp_thread_counter).dec();
    }

    // Only called after the external counter reaches zero, either by
    // qore_cleanup or by a quiescent qore_exit_process.
    void stop() {
        if (tp_thread_counter.getCount()) {
            fputs("qore: external native threads still active while stopping the cleanup worker\n", stderr);
            abort();
        }
        {
            AutoLocker al(mutex);
            if (!started) {
                return;
            }
            assert(!head);
            // a thread counted in thread_counter can still be queued here (one that user module cleanup started in
            // qore_cleanup(), or a stop by the static destructor without a wait): the reapers join every queued
            // thread before they return, and a thread that comes later detaches itself (completeCounted())
            stopping = true;
            condition.broadcast();
        }
        // no reaper is started or ends by itself once stopping is set (see run()), so the list is complete and does
        // not change
        for (pthread_t id : reapers) {
            joinReaper(id);
        }
        // the reapers that ended before and that the others did not join
        AutoLocker al(mutex);
        for (pthread_t id : ended) {
            joinReaper(id);
        }
        reapers.clear();
        ended.clear();
        idle = 0;
        started = stopping = false;
    }

    //! acquires the lock before fork()
    void forkPrepare() {
        mutex.lock();
    }

    //! releases the lock in the parent after fork()
    void forkParent() {
        mutex.unlock();
    }

    //! makes the reaper usable in the child after fork(), where its thread does not exist
    /** The threads queued for joining do not exist in the child either; their arguments are not freed, as freeing
        them could run code that expects the threads.  The next external-lifecycle thread starts a new reaper.
    */
    void forkChild() {
        started = stopping = false;
        forked = true;
        // called in the thread that called fork() (see isForkThreadLocked())
        fork_thread = pthread_self();
        fork_thread_set = true;
        // the reapers do not exist in the child
        reapers.clear();
        ended.clear();
        idle = 0;
        head = tail = nullptr;
        counted_head = counted_tail = nullptr;
        qore_condition_ops(condition).reinitAfterFork();
        // held by this thread since forkPrepare(): released (issue #6817)
        mutex.unlock();
    }

private:
    //! in a child process, the thread that called fork() (see isForkThreadLocked())
    pthread_t fork_thread{};
    //! true until the thread that called fork() has ended (see isForkThreadLocked())
    bool fork_thread_set = false;

    //! returns true in a child process for the thread that called fork(), which no other thread can join (qore#7613)
    /** That thread is the child's thread-group leader: on Linux (glibc 2.43, kernel 7.0), pthread_join() of it does not
        return after it has ended while other threads of the child run, so a reaper would wait for it for ever and
        keep its count in thread_counter, which exit() waits for.  It detaches itself instead.  The record is used
        once, by that thread as it ends, so that a later thread that gets its pthread_t (where a platform reuses them)
        is joined.
    */
    bool isForkThreadLocked() {
        if (forked && fork_thread_set && pthread_equal(pthread_self(), fork_thread)) {
            fork_thread_set = false;
            return true;
        }
        return false;
    }

    //! a thread counted in thread_counter that is waiting to be joined
    struct CountedThread {
        pthread_t native_id;
        CountedThread* next;
    };

    QoreThreadLock mutex;
    QoreCondition condition;
    ThreadArg* head = nullptr;
    ThreadArg* tail = nullptr;
    CountedThread* counted_head = nullptr;
    CountedThread* counted_tail = nullptr;
    //! the reaper threads, which stop() joins
    std::vector<pthread_t> reapers;
    //! the reapers that have ended and are not joined yet; it has room for every reaper (see addReaperLocked())
    std::vector<pthread_t> ended;
    //! the number of reapers that are waiting for a thread to join, or starting
    unsigned idle = 0;
    bool started = false;
    //! true in a child process created with fork(), where the reaper of the parent does not exist
    bool forked = false;
    bool stopping = false;

    static void* entry(void* arg) {
        static_cast<ExternalThreadReaper*>(arg)->run();
        return nullptr;
    }

    static void joinReaper(pthread_t id) {
        int rc = pthread_join(id, nullptr);
        if (rc) {
            // Join failure means an internal ownership invariant was broken;
            // continuing teardown could unload code still used by a native thread.
            fprintf(stderr, "qore: cannot join native thread cleanup worker: %s\n", strerror(rc));
            abort();
        }
    }

    //! Starts a reaper thread with every signal blocked; returns 0 or the error of pthread_create()
    int addReaperLocked() {
        // the lists have room for the new reaper before it is started: ended for every reaper that has not been
        // joined, as a reaper that ends moves from reapers to ended
        size_t need = reapers.size() + ended.size() + 1;
        if (reapers.capacity() < reapers.size() + 1 || ended.capacity() < need) {
            size_t n = need < 4 ? 4 : need * 2;
            try {
                reapers.reserve(n);
                ended.reserve(n);
            } catch (std::bad_alloc&) {
                return ENOMEM;
            }
        }
        pthread_t id;
        int rc = q_create_native_worker(&id, entry, this);
        if (!rc) {
            reapers.push_back(id);
            // the new reaper waits for threads to join as soon as it runs
            ++idle;
#if defined(__linux__) && defined(QORE_HAVE_PTHREAD_SETNAME_NP_2)
            // named here too, so that it has its name as soon as it exists (it names itself in run() as well)
            pthread_setname_np(id, "qore-reaper");
#endif
        }
        return rc;
    }

    //! After a join: the reaper ends if two others are waiting and nothing is queued, else it waits again
    /** @return true if the reaper ends; it is then in ended, which another reaper or stop() joins
    */
    bool afterJoinLocked() {
        if (idle >= 2 && !head && !counted_head && !stopping) {
            pthread_t self = pthread_self();
            for (size_t i = 0, e = reapers.size(); i < e; ++i) {
                if (pthread_equal(reapers[i], self)) {
                    reapers[i] = reapers.back();
                    reapers.pop_back();
                    break;
                }
            }
            // ended has room for it (see addReaperLocked()); a waiting reaper joins it at once
            ended.push_back(self);
            condition.signal();
            return true;
        }
        ++idle;
        return false;
    }

    //! Before a reaper joins a thread: starts another one if no other is waiting for the threads that end meanwhile
    /** A failure to start one is ignored: the threads are then joined one after the other, as by a single reaper.
    */
    void ensureIdleReaperLocked() {
        if (!idle && !stopping) {
            addReaperLocked();
        }
    }

    void run() {
#ifdef QORE_HAVE_THREAD_NAME
        q_set_thread_name("qore-reaper");
#endif
        // Cleanup cannot be cancelled: every accepted thread must be joined before
        // its completion is published. This native worker has no Qore program/TID.
        // The reaper is counted in idle when it starts and after each join.
        SafeLocker lock(mutex);
        while (true) {
            // a reaper that has ended is joined by another one, which is counted in idle meanwhile
            while (!ended.empty()) {
                pthread_t id = ended.back();
                ended.pop_back();
                lock.unlock();
                joinReaper(id);
                lock.lock();
            }
            while (!head && !counted_head && !stopping && ended.empty()) {
                condition.wait(mutex);
            }
            if (!ended.empty()) {
                continue;
            }
            if (counted_head) {
                std::unique_ptr<CountedThread> t(counted_head);
                counted_head = counted_head->next;
                if (!counted_head) {
                    counted_tail = nullptr;
                }
                --idle;
                ensureIdleReaperLocked();
                lock.unlock();
                int rc = pthread_join(t->native_id, nullptr);
                if (rc) {
                    fprintf(stderr, "qore: cannot join completed native thread: %s\n", strerror(rc));
                    abort();
                }
                qore_counter_ops(thread_counter).dec();
                // a thread has ended and its resources are free: a callback worker may start again (qore#7834)
                qore_async_io_worker_start_possible();
                lock.lock();
                if (afterJoinLocked()) {
                    return;
                }
                continue;
            }
            if (!head) {
                assert(stopping);
                return;
            }
            std::unique_ptr<ThreadArg> arg(head);
            head = head->next;
            if (!head) {
                tail = nullptr;
            }
            --idle;
            ensureIdleReaperLocked();
            lock.unlock();
            int rc = pthread_join(arg->native_id, nullptr);
            if (rc) {
                fprintf(stderr, "qore: cannot join completed native thread: %s\n", strerror(rc));
                abort();
            }
            arg.reset();
            qore_counter_ops(tp_thread_counter).dec();
            // a thread has ended and its resources are free: a callback worker may start again (qore#7834)
            qore_async_io_worker_start_possible();
            lock.lock();
            if (afterJoinLocked()) {
                return;
            }
        }
    }
};

// allocated, and destroyed at static destruction by the object below unless the module cleanup stopped waiting for
// work that it handed over to other threads (qore#7239): those threads can still run then (qore_cleanup() left the
// library as it is), and the reaper, whose destruction stops it and expects no active native thread, is left as it is
// with them, so that its condition is not destroyed while it waits on it
static ExternalThreadReaper* external_thread_reaper_ptr = new ExternalThreadReaper;
static ExternalThreadReaper& external_thread_reaper = *external_thread_reaper_ptr;
namespace {
struct ExternalThreadReaperDestroyer {
    ~ExternalThreadReaperDestroyer() {
        if (!qore_module_cleanup_abandoned()) {
            delete external_thread_reaper_ptr;
        }
    }
} external_thread_reaper_destroyer;
}

void qore_stop_external_thread_reaper() {
    external_thread_reaper.stop();
}

//! Leaves thread_counter for a thread that has released its TID, once its thread-local destructors have run
/** The thread was marked as joined before it released its TID, so it was not detached: the reaper joins it and then
    decrements thread_counter, so that exit() and qore_cleanup(), which wait for thread_counter, also wait for the
    thread's thread-local destructors and its exit from the C library (issue #6412).  If the reaper does not run, the
    thread detaches itself and leaves thread_counter now, as before.
*/
static void q_finish_counted_thread() {
    qore_thread_counter_share = 0;
    if (!external_thread_reaper.completeCounted()) {
        pthread_detach(pthread_self());
        qore_counter_ops(thread_counter).dec();
    }
}

//! Leaves the Program that a background thread has run in since its start, before the thread releases it
/** The thread's Program context (td->current_pgm, td->tlpd and the thread's RuntimeConfig) was set to the Program
    when the thread was registered and is valid only while the thread holds the Program's thread count, which
    BGThreadParams::del() releases: the Program can be deleted from then on, by another thread or by this one (a
    deletion deferred while the thread ran the Program's code runs in decThreadCount()), while the thread still runs
    code at its end, as the destructors of its thread-local data.  That code runs in no Program of the thread's own,
    as at the end of a thread started with q_run_thread(), which never had one (qore#6629); as
    ProgramThreadCountContextHelper::restoreContext() does, the context is left before the thread count is released.
    The thread's runtime location, which the call stack frames of that code take, is the location of the background
    expression in the Program, which the Program frees with its code: it is reset as well.
*/
static void leave_background_thread_program(ThreadData* td) {
    // the thread is at the bottom of its stack of Program contexts, Program entries and call stack locations
    assert(!td->current_pgm_ctx);
    assert(!td->entry_pgm);
    assert(!td->callback_caller_pgm);
    assert(!td->current_stack_location.load(std::memory_order_relaxed));
    assert(!td->call_site_loc);
    assert(!td->call_site_pgm);
    set_thread_current_pgm(td, nullptr);
    td->tlpd = nullptr;
    sync_runtime_config_program(td);
    td->runtime_loc = &loc_builtin;
    td->call_site_loc = nullptr;
    td->call_site_pgm = nullptr;
    td->runtime_statement = nullptr;
}

static void set_tid_thread_name(int tid) {
#ifdef QORE_HAVE_THREAD_NAME
    QoreStringMaker name("qore/%d", tid);
    q_set_thread_name(name.c_str());
#endif
}

//! True if naming the calling thread would rename the process
/** On Linux a thread's name is its \c comm, and the main thread's \c comm is the process name that \c ps,
    \c top, \c pidof, \c pkill and \c killall match against.  Naming it \c qore/1 made every program that
    initializes the library on its main thread -- \c qcc, \c qore itself, a Python interpreter importing
    \c qoreloader -- show up and be matched as \c qore/1.  Elsewhere a thread's name is only a label for
    debuggers, and the process name is unaffected.
*/
static bool q_thread_name_is_process_name() {
#ifdef __linux__
    return static_cast<pid_t>(syscall(SYS_gettid)) == getpid();
#else
    return false;
#endif
}

// put functions in an unnamed namespace to make them 'static extern "C"'
namespace {
    extern "C" void* q_run_thread(void* arg) {
        ThreadArg* ta = (ThreadArg*)arg;
        // save flags before ta is deleted
        int ta_flags = ta->flags;
        // the count added for this thread when it was started
        if (ta_flags & QTF_EXTERNAL_LIFECYCLE) {
            qore_tp_thread_counter_share = 1;
        } else {
            qore_thread_counter_share = 1;
        }

#ifdef DEBUG
        qore_dbg_hold_thread_start();
#endif
        register_thread(ta->tid, pthread_self(), 0, false, ta->flags);
        printd(5, "q_run_thread() ta: %p TID %d started\n", ta, ta->tid);

        set_tid_thread_name(ta->tid);

        QoreThreadCleanupGuard thread_cleanup;

        {
            // the sandbox of the starting code governs everything this thread runs, including its teardown; the
            // ThreadArg of an external-lifecycle thread outlives the thread, so it is taken from it here
            std::unique_ptr<QoreInheritedSandbox> sandbox(std::move(ta->sandbox));
            QoreInheritedSandboxHelper sandbox_helper(sandbox ? &sandbox->ctx : nullptr);
            // the run-time parse options of the starting code also govern everything this thread runs, including
            // its teardown (qore#6208)
            QoreThreadRuntimeParseOptionsHelper runtime_po_helper(ta->inherit_runtime_po ? &ta->runtime_po : nullptr);
            // the code of the thread has the caller of the starting code as its caller (qore#6852)
            std::unique_ptr<QoreCallerProgramCapture> caller(std::move(ta->caller));
            QoreCallerProgramScope caller_scope(caller.get());

            ExceptionSink xsink;

            {
                ThreadLocalProgramData* tlpd = get_thread_local_program_data();
                if (tlpd) {
                    tlpd->dbgAttach(&xsink);
                }
                ta->run(&xsink);
                // the thread function has returned; everything from here on is teardown
                end_thread_cancellation(true);
                // the thread's work has ended: it stops counting against the sandbox's thread limit
                if (sandbox) {
                    sandbox->releaseSlot();
                }
                if (tlpd) {
                    QoreValue val((AbstractQoreNode*)nullptr);
                    tlpd->dbgExit(nullptr, val, &xsink);
                    // notify debugger that thread is terminated
                    tlpd->dbgDetach(&xsink);
                    // a thread that a debugger cancelled to end its Program ends without an error
                    tlpd->dbgClearTermination(xsink);
                }

                // cleanup thread resources
                purge_thread_resources(&xsink);

                // delete any thread data
                ThreadData* td = thread_data.get();
                td->del(&xsink);

                xsink.handleExceptions();

                printd(4, "q_run_thread(): thread terminating");

                // run any cleanup functions
                qore_thread_cleanup_list_ops(tclist).exec();

                assert(xsink.isException() || !td->active_exceptions);

                // the thread's data is deleted next
                runtime_po_helper.reset();
                // the options' references to Programs are released while the thread's data exists, as releasing the
                // last one deletes the Program (an external-lifecycle ThreadArg outlives the thread)
                ta->runtime_po = QoreThreadRuntimeParseOptions();
                // the caller Program is released while the thread's data exists, as releasing its last dependency
                // reference can delete it
                caller_scope.reset();
                caller.reset();
                sandbox_helper.reset();
                sandbox.reset();

                // the thread is joined by the reaper, not detached, if it is counted in thread_counter (issue #6412)
                if (!(ta_flags & QTF_EXTERNAL_LIFECYCLE)) {
                    thread_list.setJoined(ta->tid);
                }
                // delete internal thread data structure and release TID entry
                thread_list.deleteDataRelease(ta->tid);

                //printd(5, "q_run_thread(): deleting thread params %p\n", ta);
                if (!(ta_flags & QTF_EXTERNAL_LIFECYCLE)) {
                    delete ta;
                }
            }
        }

        thread_cleanup.run();
        // NOTE: do not call OPENSSL_thread_stop() here — returning from the
        // thread function (instead of calling pthread_exit()) already triggers
        // TLS destructors registered by OpenSSL via pthread_key_create(),
        // which handles per-thread state cleanup automatically.  Explicit
        // OPENSSL_thread_stop() acquires OpenSSL's global lock and can cause
        // contention with concurrent TLS handshakes (e.g. QUIC/ngtcp2).
        if (ta_flags & QTF_EXTERNAL_LIFECYCLE) {
            // the reaper releases the count once it has joined this thread
            external_thread_reaper.complete(ta);
        } else {
            q_finish_counted_thread();
        }
        return nullptr;
    }

    extern "C" void* op_background_thread(void* x) {
        BGThreadParams* btp = (BGThreadParams*)x;
        // the count added for this thread when it was started
        qore_thread_counter_share = 1;
#ifdef DEBUG
        qore_dbg_hold_thread_start();
#endif
        // register thread
        register_thread(btp->tid, pthread_self(), btp->pgm);
        printd(5, "op_background_thread() btp: %p TID %d started\n", btp, btp->tid);

        set_tid_thread_name(btp->tid);

        QoreThreadCleanupGuard thread_cleanup;

        {
            // the sandbox of the starting code governs everything this thread runs, including its teardown; it is
            // taken from btp because btp is deleted before the thread's data
            std::unique_ptr<QoreInheritedSandbox> sandbox(std::move(btp->sandbox));
            QoreInheritedSandboxHelper sandbox_helper(sandbox ? &sandbox->ctx : nullptr);
            // the thread runs with the run-time parse options of the starting code, including the restrictions that
            // apply to it, for everything it runs: its Program's thread entry handler and initialization, the
            // background expression and its teardown (qore#6208)
            // taken from btp, which is deleted before the thread's data, so that the Programs that the options name
            // stay referenced while they are installed
            QoreThreadRuntimeParseOptions thread_po(btp->runtime_po);
            btp->runtime_po = QoreThreadRuntimeParseOptions();
            QoreThreadRuntimeParseOptionsHelper runtime_po_helper(&thread_po);
            // the code of the thread has the caller of the starting code as its caller (qore#6852)
            std::unique_ptr<QoreCallerProgramCapture> caller(std::move(btp->caller));
            QoreCallerProgramScope caller_scope(caller.get());
            // a thread that the module cleanup started can enter the Programs of the modules, which the cleanup
            // closes to other threads, for its whole life, including the deletion of its data
            QoreModuleCleanupDelegateHelper cleanup_delegate(btp->module_cleanup_delegate);

            ExceptionSink xsink;

            // register thread in Program object
            btp->startThread(xsink);

            // the thread publishes its lifecycle events to the hub of its Program, which it holds until it has
            // published FINISHED, as the Program can be destroyed once the thread has left it
            ProgramThreadHubHolder hub(qore_program_private::refThreadHub(*btp->pgm));
            int tid = btp->tid;
            int64 thread_id = btp->identity.thread_id;
            thread_data.get()->bg_thread_id = thread_id;
            thread_data.get()->bg_pgm_id = btp->pgm->getProgramId();
            hub->threadStarted(tid, btp->identity);
            {
                // a cancellation request made before the hub was set (by a cancellation wave in startThread(), or
                // by a canceller that had the TID from the starting thread) is published now; later ones are
                // published by their canceller, and by the thread when its code has ended
                lifecycle_cancel_claims_t claims;
                thread_list.setLifecycleHub(tid, *hub, thread_id, btp->pgm->getProgramId(), claims);
                for (const QoreLifecycleCancelClaim& claim : claims) {
                    hub->cancelRequested(thread_id, claim.gen, claim.has_reason ? claim.reason.c_str() : nullptr);
                }
            }
            // how the thread's code ended, the exceptions that ended it, and the first exception of its teardown
            ProgramThreadOutcome outcome = ProgramThreadOutcome::COMPLETED;
            ReferenceHolder<QoreHashNode> error(nullptr);
            int64 exception_count = 0;

            // the thread runs the Program's code for its whole life: it enters the Program here, which runs the
            // Program's thread entry handler, and then the Program's thread initialization code; if the entry handler
            // fails, the thread runs none of the Program's code
            ThreadEntryHandlerFrame entry_frame;
            bool entered = false;
            // code compiled in a Program whose deletion has started, which the expression of the thread is when it
            // runs in another Program, does not run (qore#7202)
            if (runtime_po_helper.foreignCodeRefused()) {
                xsink.raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                    "cannot be accessed at runtime");
            } else try {
                entered = !entry_frame.enter(btp->pgm, &xsink);
            } catch (std::exception& e) {
                // a C++ exception (std::bad_alloc) fails the start as a Qore exception of the entry handler does: the
                // frame has been left without the exit handler, and the thread runs none of the Program's code; it
                // is reported as ProgramThreadCountContextHelper::set() reports it (issues #6233, #6255)
                entered = false;
                if (!xsink) {
                    try {
                        if (entry_frame.handlerFailedWithCppException()) {
                            xsink.raiseException("THREAD-ENTRY-HANDLER-ERROR", "the Program's thread entry handler "
                                "could not be completed: out of memory or an internal error (%s)", e.what());
                        } else {
                            xsink.raiseException("PROGRAM-ENTRY-ERROR", "the thread could not enter Program " QLLD
                                ": out of memory or an internal error (%s)", (int64)btp->pgm->getProgramId(),
                                e.what());
                        }
                    } catch (...) {
                        // nothing more can be recorded
                    }
                }
            }
            if (entered) {
                // the code's exceptions do not end the thread; they are handled here, as they always were
                qore_program_private::doThreadInit(*btp->pgm, nullptr);
            }

            {
                QoreValue rv{};
                ThreadData* td = thread_data.get();

                {
                    CodeContextHelper cch(&xsink, CT_NEWTHREAD, "background operator",
                        btp->getContextObject(), btp->class_ctx, btp->check_obj);
                    QoreInternalCallStackLocationHelper stack_loc(*btp->loc, "<background operator>", CT_NEWTHREAD);
                    // save runtime location of thread creation call
                    td->runtime_loc = btp->loc;

                    // dereference call object if present
                    btp->derefCallObj();

                    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
                    if (tlpd) {
                        tlpd->dbgAttach(&xsink);
                    }
                    // run thread expression; it is the statement of the thread, so its temporaries live until it
                    // returns
                    if (entered) {
                        // the expression runs with the type arguments of the generic code that started the thread,
                        // as it would have in that code (qore#5732); the thread has none of its own
                        BGTypeParamInstantiationHelper type_param_helper(btp->type_param_inst,
                            btp->receiver_type_info);
                        QoreStatementTempScope temps(&xsink);
                        // the calls that the expression makes itself are checked (qore#7087)
                        class BackgroundExpressionFrameHelper {
                        public:
                            BackgroundExpressionFrameHelper(ThreadData* td, const QoreStackLocation* frame) : td(td) {
                                td->bg_expr_frame = frame;
                            }
                            ~BackgroundExpressionFrameHelper() {
                                td->bg_expr_frame = nullptr;
                            }
                        private:
                            ThreadData* td;
                        } bg_expr_frame_helper(td, &stack_loc);
                        rv = btp->exec(&xsink);
                    } else {
                        btp->discardExpression(&xsink);
                    }
                    // the outcome is taken before the teardown adds exceptions to the sink; a cancellation request
                    // made from now on is not published
                    outcome = program_thread_get_outcome(xsink, entered);
                    error = program_thread_event_error(xsink, 0);
                    exception_count = program_thread_count_exceptions(xsink);
                    {
                        // every request claimed for the thread is published before its FINISHED event, also when
                        // its canceller has not published it yet; the hub publishes each claim once
                        lifecycle_cancel_claims_t claims;
                        thread_list.clearLifecycleHub(tid, claims);
                        for (const QoreLifecycleCancelClaim& claim : claims) {
                            hub->cancelRequested(thread_id, claim.gen,
                                claim.has_reason ? claim.reason.c_str() : nullptr);
                        }
                    }
                    // the thread expression has returned; everything from here on is teardown
                    end_thread_cancellation(true);
                    if (tlpd) {
                        // notify return value and notify thread detach to program
                        tlpd->dbgExit(nullptr, rv, &xsink);
                        tlpd->dbgDetach(&xsink);
                        // a thread that a debugger cancelled to end its Program ends without an error
                        tlpd->dbgClearTermination(xsink);
                        // the exceptions of the code are then no longer in the sink
                        if (!xsink.isException()) {
                            exception_count = 0;
                        }
                    }

                    // if there is an object, we dereference the extra reference here
                    btp->derefObj(&xsink);
                }

                // dereference any return value from the background expression
                rv.discard(&xsink);

                // cleanup thread resources
                purge_thread_resources(&xsink);

                // the thread has run its code in the Program: the exit handler runs while the thread still holds the
                // Program's thread count, so the Program is not being destroyed
                entry_frame.exit(&xsink);

                // the thread's work has ended: it stops counting against the sandbox's thread limit before the
                // Program sees it end
                if (sandbox) {
                    sandbox->releaseSlot();
                }
                // the thread leaves its Program, and the location of its code there, before it releases it: the
                // Program can be deleted from then on, and the thread's teardown below runs in no Program of its own
                leave_background_thread_program(td);
                // dereference current Program object
                btp->del();

                assert(xsink.isException() || !td->active_exceptions);

                // delete any thread data
                td->del(&xsink);

                // the first exception added by the teardown, after the exceptions of the code
                ReferenceHolder<QoreHashNode> cleanup_error(program_thread_event_error(xsink, exception_count),
                    nullptr);

                xsink.handleExceptions();

                printd(4, "thread terminating");

                // run any cleanup functions
                qore_thread_cleanup_list_ops(tclist).exec();

                // the thread's data is deleted next; the inherited sandbox stops counting the thread here
                cleanup_delegate.reset();
                runtime_po_helper.reset();
                // released while the thread's data exists, as releasing the last reference deletes the Program
                thread_po = QoreThreadRuntimeParseOptions();
                caller_scope.reset();
                caller.reset();
                sandbox_helper.reset();
                sandbox.reset();

                // the thread has ended: it publishes FINISHED while it still holds its TID, so a thread that reuses
                // the TID cannot publish STARTED first
                hub->threadFinished(thread_id, outcome, error.release(), exception_count, cleanup_error.release());
                hub.reset();

                // the thread is joined by the reaper, not detached (issue #6412)
                thread_list.setJoined(tid);
                // delete internal thread data structure and release TID entry
                thread_list.deleteDataRelease(tid);
            }
        }

        thread_cleanup.run();
#ifdef DEBUG
        // the thread has released its TID and is not counted by thread_list any more (issue #6405)
        qore_dbg_hold_thread_finish();
        // a hold in a thread-local destructor, which runs after this function returns (issue #6412)
        qore_dbg_arm_thread_tls_hold();
#endif
        // NOTE: do not call OPENSSL_thread_stop() here — returning from the
        // thread function triggers TLS destructors automatically (see above).
        q_finish_counted_thread();
        return nullptr;
    }
}

//! creates a native thread with the default attributes and returns the pthread_create() error, if any
/** The stack lock is only held while the thread is created: it guards the default attributes, and its holder takes
    no other lock; the failure paths of the callers take the thread list lock and run cleanup code, which must not
    happen with the stack lock held
*/
static int q_create_native_thread(void* (*f)(void*), void* arg) {
    pthread_t ptid;
#ifdef QORE_MANAGE_STACK
    AutoLocker al(stack_lck);
#endif
    return pthread_create(&ptid, ta_default.get_ptr(), f, arg);
}

QoreValue do_op_background(const QoreValue left, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return do_op_background(rc, left, xsink);
}

//! raises THREAD-CREATION-FAILURE if no thread can be started because the library is being cleaned up
/** qore_cleanup() waits for the threads that thread_counter counts before it sets qore_shutdown and never again, so
    only an external-lifecycle thread can be started after that, until it has waited for those and stopped their
    reaper; Qore code that runs afterwards (the destructors of the objects of a Program that outlives the modules: see
    qore_program_private::clearRemainingPrograms()) cannot start a thread at all (qore#6045)
*/
//! raises SANDBOX-ISOLATION-ERROR if the sandboxes of different tenants govern the code that starts a thread
/** Such code belongs to no tenant, and the thread would keep their composite for good (qore#7009)
*/
static int q_check_thread_start_isolation(ExceptionSink* xsink) {
    if (QoreSandboxComposition::callerIsMixed()) {
        xsink->raiseException("SANDBOX-ISOLATION-ERROR", "code that the sandboxes of more than one isolation domain "
            "govern together cannot start a thread");
        return -1;
    }
    return 0;
}

static int q_check_thread_start_allowed(ExceptionSink* xsink, int flags) {
    if (qore_thread_start_closed.load(std::memory_order_acquire)
            || (qore_shutdown.load(std::memory_order_relaxed) && !(flags & QTF_EXTERNAL_LIFECYCLE))) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "cannot start a thread: the Qore library is being cleaned "
            "up");
        return -1;
    }
    return q_check_thread_start_isolation(xsink);
}

//! raises THREAD-CREATION-FAILURE if a background thread cannot be started because the library is being cleaned up
/** Unlike q_start_thread(), a background expression can start a thread after qore_shutdown has been set: the user
    module cleanup (QMM.delUser()) hands work to other threads (see module-code-cleanup.qtest), so only the Qore code
    that runs once no thread can be started any more is refused (qore#6045)
*/
static int q_check_background_start_allowed(ExceptionSink* xsink) {
    if (qore_thread_start_closed.load(std::memory_order_acquire)) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "cannot start a thread: the Qore library is being cleaned "
            "up");
        return -1;
    }
    return q_check_thread_start_isolation(xsink);
}

QoreValue do_op_background(RuntimeConfig& rc, const QoreValue left, ExceptionSink* xsink) {
    if (!left) {
        return QoreValue();
    }
    if (q_check_background_start_allowed(xsink)) {
        return QoreValue();
    }

    // the new thread inherits the sandbox of the starting code; capturing it counts the thread against the sandbox's
    // thread limit before anything else is done
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    if (QoreInheritedSandbox::capture(xsink, sandbox)) {
        return QoreValue();
    }

    BackgroundClosureCaptureHelper closure_capture(xsink);
    ValueHolder nl(copy_value_and_resolve_lvar_refs(rc, left, xsink), xsink);
    if (*xsink || !nl) {
        return QoreValue();
    }
    // a call of a closure or call reference, or of a method of an object of a class, that code restricted from
    // thread control authored is not started in another thread, whichever code starts it (qore#7056, qore#7087);
    // the copy holds the value of the callee and of the object; code that the new thread computes and that the
    // expression calls itself is checked when it is called (qore_check_background_direct_entry())
    if (nl->getType() == NT_FUNCREFCALL) {
        if (qore_check_thread_callable(nl->get<const CallReferenceCallNode>()->getExp(), QDOM_THREAD_CONTROL,
                "background operator", xsink)) {
            return QoreValue();
        }
    } else if (nl->getType() == NT_OPERATOR) {
        const QoreDotEvalOperatorNode* call = dynamic_cast<const QoreDotEvalOperatorNode*>(nl->getInternalNode());
        if (call && call->getExpression().getType() == NT_OBJECT
                && qore_check_thread_callable(call->getExpression(), QDOM_THREAD_CONTROL, "background operator",
                    xsink)) {
            return QoreValue();
        }
    }

    int tid = get_thread_entry();
    if (tid == -1) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "thread list is full with %d threads", MAX_QORE_THREADS);
        return QoreValue();
    }

    BGThreadParams* tp = new BGThreadParams(nl.release(), tid, closure_capture.takeObjects(), std::move(sandbox),
        xsink);
    if (*xsink) {
        tp->cleanup(xsink);
        tp->del();
        deregister_thread(tid);
        return QoreValue();
    }

    // the reaper joins the thread when it ends (issue #6412)
    external_thread_reaper.ensureStartedQuiet();
    thread_counter.inc();

    int rc_thread = q_create_native_thread(op_background_thread, tp);
    if (rc_thread) {
        tp->cleanup(xsink);
        tp->del();

        qore_counter_ops(thread_counter).dec();
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc_thread, "could not create thread");
        return QoreValue();
    }
    return tid;
}

QoreValue do_op_background_helper(const QoreBackgroundHelperCode& code, LocalVar* const* params,
        const QoreValue* values, size_t num, QoreBackgroundHelperSelf self_mode, int callee, ExceptionSink* xsink) {
    if (q_check_background_start_allowed(xsink)) {
        return QoreValue();
    }
    // the new thread inherits the sandbox of the starting code; capturing it counts the thread against the sandbox's
    // thread limit before anything else is done
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    if (QoreInheritedSandbox::capture(xsink, sandbox)) {
        return QoreValue();
    }

    // the values the expression takes when the thread starts are checked as the AST interpreter checks them when it
    // copies the expression (copy_value_and_resolve_lvar_refs())
    BackgroundClosureCaptureHelper closure_capture(xsink);
    std::unique_ptr<BGThreadHelper> helper(new BGThreadHelper(code));
    helper->params.assign(params, params + num);
    helper->values.reserve(num);
    // the values are released if the thread is not started
    class ValueReleaser {
    public:
        ValueReleaser(std::unique_ptr<BGThreadHelper>& helper, ExceptionSink* xsink)
                : helper(helper), xsink(xsink) {
        }

        ~ValueReleaser() {
            if (helper) {
                helper->discardValues(xsink);
            }
        }

    private:
        std::unique_ptr<BGThreadHelper>& helper;
        ExceptionSink* xsink;
    } value_releaser(helper, xsink);
    for (size_t i = 0; i < num; ++i) {
        // the callee of a call of a closure or call reference is checked, as the AST interpreter checks it
        // (qore#7087); a value that is only an argument is module code's to give to the code that it calls, as for a
        // closure of the module that calls it; when the starting code does not say which value is the callee (a
        // compiled module), every closure and call reference is checked, which refuses more than the AST
        // interpreter (ex: "background f(c, x + 1)" with a closure c of code that may not control threads) (qore#7056)
        // the object of a call of a method is the callee as well (its class's code runs)
        qore_type_t t = values[i].getType();
        if ((t == NT_RUNTIME_CLOSURE || t == NT_FUNCREF || t == NT_OBJECT)
                && (callee == QBH_CALLEE_UNKNOWN || callee == static_cast<int>(i))
                && qore_check_thread_callable(values[i], QDOM_THREAD_CONTROL, "background operator", xsink)) {
            return QoreValue();
        }
        helper->values.push_back(background_check_value_capture(values[i].refSelf(), xsink));
        if (*xsink) {
            return QoreValue();
        }
    }

    int tid = get_thread_entry();
    if (tid == -1) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "thread list is full with %d threads", MAX_QORE_THREADS);
        return QoreValue();
    }

    BGThreadParams* tp = new BGThreadParams(std::move(helper), self_mode, tid, closure_capture.takeObjects(),
        std::move(sandbox), xsink);
    if (*xsink) {
        tp->cleanup(xsink);
        tp->del();
        deregister_thread(tid);
        return QoreValue();
    }

    // the reaper joins the thread when it ends (issue #6412)
    external_thread_reaper.ensureStartedQuiet();
    thread_counter.inc();

    int rc_thread = q_create_native_thread(op_background_thread, tp);
    if (rc_thread) {
        tp->cleanup(xsink);
        tp->del();

        qore_counter_ops(thread_counter).dec();
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc_thread, "could not create thread");
        return QoreValue();
    }
    return tid;
}

//! Captures the sandbox that a thread started with q_start_thread() inherits, unless the flags opt out
static int q_capture_start_thread_sandbox(ExceptionSink* xsink, int flags,
        std::unique_ptr<QoreInheritedSandbox>& sandbox) {
    if (flags & QTF_NO_SANDBOX_INHERIT) {
        return 0;
    }
    return QoreInheritedSandbox::capture(xsink, sandbox);
}

int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg) {
    // see q_check_thread_start_allowed()
    if (q_check_thread_start_allowed(xsink, QTF_NONE)) {
        return -1;
    }
    // the new thread inherits the sandbox of the starting code; capturing it counts the thread against the sandbox's
    // thread limit
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    if (q_capture_start_thread_sandbox(xsink, QTF_NONE, sandbox)) {
        return -1;
    }
    int tid = get_thread_entry();
    //printd(2, "got %d()\n", tid);

    // if can't start thread, then throw exception
    if (tid == -1) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "thread list is full with %d threads", MAX_QORE_THREADS);
        return -1;
    }

    ThreadArg* ta = new ThreadArg(f, arg, tid, QTF_NONE, std::move(sandbox));

    // the reaper joins the thread when it ends (issue #6412)
    external_thread_reaper.ensureStartedQuiet();
    thread_counter.inc();
    int rc = q_create_native_thread(q_run_thread, ta);
    if (rc) {
        delete ta;
        qore_counter_ops(thread_counter).dec();
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc, "could not create thread");
        return -1;
    }

    return tid;
}

size_t q_thread_stack_tls_size() {
#if defined(__GLIBC__) && defined(HAVE_DLFCN_H)
    // computed without a static initialization guard (see QoreLazyValue): threads are started while another thread
    // forks
    static constinit QoreLazyValue<size_t> tls_size_setting([]() -> size_t {
        // __pthread_get_minstack() returns the static TLS size, the guard size, and PTHREAD_STACK_MIN; it is a
        // GLIBC_PRIVATE symbol, so it is looked up at run time
        typedef size_t (*minstack_t)(const pthread_attr_t*);
        minstack_t minstack = reinterpret_cast<minstack_t>(dlsym(RTLD_DEFAULT, "__pthread_get_minstack"));
        if (!minstack) {
            return 0;
        }
        pthread_attr_t attr;
        if (pthread_attr_init(&attr)) {
            return 0;
        }
        size_t min = minstack(&attr);
        pthread_attr_destroy(&attr);
        return min > static_cast<size_t>(PTHREAD_STACK_MIN) ? min - PTHREAD_STACK_MIN : 0;
    });
    return tls_size_setting.get();
#else
    return 0;
#endif
}

int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg, size_t stack_size, int flags) {
    // see q_check_thread_start_allowed()
    if (q_check_thread_start_allowed(xsink, flags)) {
        return -1;
    }
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    if (q_capture_start_thread_sandbox(xsink, flags, sandbox)) {
        return -1;
    }
    if ((flags & QTF_EXTERNAL_LIFECYCLE) && external_thread_reaper.ensureStarted(xsink)) {
        return -1;
    }
    int tid = get_thread_entry();

    if (tid == -1) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "thread list is full with %d threads", MAX_QORE_THREADS);
        return -1;
    }

    // QTF_NO_STACK_GUARD: lightweight threads with custom stack sizes bypass the Qore stack guard
    ThreadArg* ta = new ThreadArg(f, arg, tid, flags | QTF_NO_STACK_GUARD, std::move(sandbox));

    // Create a local pthread attr with the requested stack size
    QorePThreadAttr local_attr;
    int rc = local_attr.setstacksize(stack_size);
    if (rc) {
        delete ta;
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc,
            "could not set thread stack size to %zu", stack_size);
        return -1;
    }

    pthread_t ptid;
    if (flags & QTF_EXTERNAL_LIFECYCLE) {
        tp_thread_counter.inc();
    } else {
        // the reaper joins the thread when it ends (issue #6412)
        external_thread_reaper.ensureStartedQuiet();
        thread_counter.inc();
    }
    if ((rc = pthread_create(&ptid, local_attr.get_ptr(), q_run_thread, ta))) {
        delete ta;
        if (flags & QTF_EXTERNAL_LIFECYCLE) {
            qore_counter_ops(tp_thread_counter).dec();
        } else {
            qore_counter_ops(thread_counter).dec();
        }
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc, "could not create thread");
        return -1;
    }

    return tid;
}

int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg, int flags) {
    // see q_check_thread_start_allowed()
    if (q_check_thread_start_allowed(xsink, flags)) {
        return -1;
    }
    std::unique_ptr<QoreInheritedSandbox> sandbox;
    if (q_capture_start_thread_sandbox(xsink, flags, sandbox)) {
        return -1;
    }
    if ((flags & QTF_EXTERNAL_LIFECYCLE) && external_thread_reaper.ensureStarted(xsink)) {
        return -1;
    }
    int tid = get_thread_entry();

    if (tid == -1) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "thread list is full with %d threads", MAX_QORE_THREADS);
        return -1;
    }

    ThreadArg* ta = new ThreadArg(f, arg, tid, flags, std::move(sandbox));

    if (flags & QTF_EXTERNAL_LIFECYCLE) {
        tp_thread_counter.inc();
    } else {
        // the reaper joins the thread when it ends (issue #6412)
        external_thread_reaper.ensureStartedQuiet();
        thread_counter.inc();
    }
    int rc = q_create_native_thread(q_run_thread, ta);
    if (rc) {
        delete ta;
        if (flags & QTF_EXTERNAL_LIFECYCLE) {
            qore_counter_ops(tp_thread_counter).dec();
        } else {
            qore_counter_ops(thread_counter).dec();
        }
        deregister_thread(tid);
        xsink->raiseErrnoException("THREAD-CREATION-FAILURE", rc, "could not create thread");
        return -1;
    }

    return tid;
}

// returns the default thread stack size for new threads
size_t q_thread_get_stack_size() {
    // make sure accesses to stack info are made locked
    AutoLocker al(stack_lck);
    return qore_thread_stack_size;
}

// returns the stack size for the current thread
size_t q_thread_get_this_stack_size() {
#ifdef QORE_MANAGE_STACK
    ThreadData* td = thread_data.get();
    return td->stack_size;
#else
    return 0;
#endif
}

// returns the default thread stack size set for new threads
size_t q_thread_set_stack_size(size_t size, ExceptionSink* xsink) {
#ifdef QORE_MANAGE_STACK
    // the stack guard is reserved at the end of every thread's stack, so a thread whose stack is no larger than the
    // guard could not run any code: every stack check would fail
    if (size <= QORE_STACK_GUARD) {
        xsink->raiseException("SET-DEFAULT-THREAD-STACK-SIZE-ERROR", "cannot set the default thread stack size to "
            "%lu bytes; it must be larger than the %lu bytes reserved at the end of each thread's stack for the stack "
            "guard", size, (size_t)QORE_STACK_GUARD);
        return 0;
    }
#endif

    // make sure accesses to stack info are made locked
    AutoLocker al(stack_lck);

    int rc = ta_default.setstacksize(size);
    if (rc) {
        xsink->raiseErrnoException("SET-DEFAULT-THREAD-STACK-SIZE-ERROR", rc, "an error occurred setting the default "
            "thread stack size to %ld", size);
        return 0;
    }
    // make sure we check what was actually set
    qore_thread_stack_size = ta_default.getstacksize();

    return qore_thread_stack_size;
}

void q_enforce_thread_size_on_primary_thread() {
#ifdef QORE_MANAGE_STACK
    size_t size;
    {
        AutoLocker al(stack_lck);
        size = qore_thread_stack_size;
    }
    q_enforce_stack_size_on_primary_thread(size, 0);
#endif
}

void q_enforce_stack_size_on_primary_thread(size_t max_size, size_t protected_size) {
#ifdef QORE_MANAGE_STACK
    if (initial_thread == -1) {
        return;
    }
    QoreThreadDataHelper qtdh(initial_thread);
    ThreadData* td = qtdh.get();
    if (td) {
        // make sure accesses to stack info are made locked; the stack lock is a leaf below the thread list (see
        // QoreForkHandlers.h)
        AutoLocker al(stack_lck);
        td->enforcePrimaryStackSize(max_size, protected_size);
    }
#endif
}

//! Returns the number of bytes left in the current thread stack
size_t q_thread_stack_remaining() {
#ifdef QORE_MANAGE_STACK
    ThreadData* td = thread_data.get();
#ifdef STACK_DIRECTION_DOWN
    // a position past the limit (an exhausted stack, or native frames in the stack guard) leaves nothing
    size_t pos = get_stack_pos();
    return pos > td->stack_limit ? pos - td->stack_limit : 0;
#else
    size_t pos = get_stack_pos();
    return td->stack_limit > pos ? td->stack_limit - pos : 0;
#endif // #ifdef STACK_DIRECTION_DOWN
#else
    return 0;
#endif
}

// Returns the number of bytes used in the current thread stack
size_t q_thread_stack_used() {
#ifdef QORE_MANAGE_STACK
    ThreadData* td = thread_data.get();
#ifdef STACK_DIRECTION_DOWN
    return td->stack_start - get_stack_pos();
#else
    return get_stack_pos() - td->stack_start;
#endif // #ifdef STACK_DIRECTION_DOWN
#else
    return 0;
#endif
}

#ifdef QORE_HAVE_THREAD_NAME
#define MAX_THREAD_NAME_SIZE 256
#ifdef QORE_HAVE_PTHREAD_SETNAME_NP_1
void q_set_thread_name(const char* name) {
    pthread_setname_np(name);
}
#elif defined(QORE_HAVE_PTHREAD_SETNAME_NP_2)
void q_set_thread_name(const char* name) {
    pthread_setname_np(pthread_self(), name);
}
#elif defined(QORE_HAVE_PTHREAD_SETNAME_NP_3)
void q_set_thread_name(const char* name) {
    pthread_setname_np(pthread_self(), name, nullptr);
}
#elif defined(QORE_HAVE_PTHREAD_SET_NAME_NP)
void q_set_thread_name(const char* name) {
    pthread_set_name_np(pthread_self(), name);
}
#else
#error no pthread_setname_np()
#endif
//! Gets the name of the given thread; the thread must not end while its name is read
static void q_get_pthread_name(pthread_t ptid, QoreString& str) {
    str.clear();
    str.reserve(MAX_THREAD_NAME_SIZE);
#if defined(QORE_HAVE_PTHREAD_SET_NAME_NP)
    if (!pthread_get_name_np(ptid, (char*)str.c_str(), MAX_THREAD_NAME_SIZE + 1)) {
#else
    if (!pthread_getname_np(ptid, (char*)str.c_str(), MAX_THREAD_NAME_SIZE + 1)) {
#endif
        str.terminate(strlen(str.c_str()));
    } else {
        str.terminate(0);
    }
}

void q_get_thread_name(QoreString& str) {
    q_get_pthread_name(pthread_self(), str);
}

int QoreThreadList::getThreadName(int tid, QoreString& str) {
    // the lock keeps the thread registered, so it does not end while its name is read
    AutoLocker al(lck);
    if (tid <= 0 || tid >= MAX_QORE_THREADS || !entry[tid].active()) {
        return -1;
    }
    q_get_pthread_name(entry[tid].ptid, str);
    return 0;
}

int q_get_thread_name(int tid, QoreString& str) {
    return thread_list.getThreadName(tid, str);
}
#endif

bool q_active_exception() {
    return thread_data.get()->active_exceptions ? true : false;
}

void init_qore_threads() {
    QORE_TRACE("init_qore_threads()");

#ifdef QORE_MANAGE_STACK
    // get default stack size
    ta_default.setstacksize(STACK_SIZE);
    qore_thread_stack_size = STACK_SIZE;
    qore_thread_stack_limit = qore_thread_stack_size - QORE_STACK_GUARD;
#endif // #ifdef QORE_MANAGE_STACK

    // before any other thread exists; see stack_walk_heavy_barrier
    init_stack_walk_barrier();

    // setup parent thread data
    thread_list.activate(initial_thread = get_thread_entry());
    // mark the initial thread as joined so cleanup() does not call pthread_detach();
    // the main thread exits naturally with the process and must not be detached
    thread_list.setJoined(initial_thread);

    // the recursive mutex attribute: initialized by the first recursive lock or the fork handler registry, if not here
    (void)qore_recursive_mutex_attr();

    // set the default thread name for the initial thread, unless that would rename the process
    if (!q_thread_name_is_process_name()) {
        set_tid_thread_name(q_gettid());
    }

    // mark threading as active
    threads_initialized = true;
}

QoreRecursiveThreadLock::QoreRecursiveThreadLock() : QoreThreadLock(qore_recursive_mutex_attr()) {
}

QoreNamespace* get_thread_ns(QoreNamespace &qorens) {
    // create Qore::Thread namespace
    QoreNamespace* Thread = new QoreNamespace("Qore::Thread");

    hashdeclQueueTryResult = init_hashdecl_QueueTryResult(*Thread);
    Thread->addSystemClass(initQueueClass(*Thread));
    Thread->addSystemClass(initAbstractSmartLockClass(*Thread));
    Thread->addSystemClass(initMutexClass(*Thread));
    Thread->addSystemClass(initConditionClass(*Thread));
    Thread->addSystemClass(initRWLockClass(*Thread));
    Thread->addSystemClass(initGateClass(*Thread));
    Thread->addSystemClass(initSequenceClass(*Thread));
    Thread->addSystemClass(initCounterClass(*Thread));
    Thread->addSystemClass(initLazySharedValueClass(*Thread));
    Thread->addSystemClass(initLazySharedMapClass(*Thread));

    Thread->addSystemClass(initAutoLockClass(*Thread));
    Thread->addSystemClass(initThreadCapabilityScopeClass(*Thread));
    Thread->addSystemClass(initAutoGateClass(*Thread));
    Thread->addSystemClass(initAutoReadLockClass(*Thread));
    Thread->addSystemClass(initAutoWriteLockClass(*Thread));

    Thread->addSystemClass(initThreadPoolClass(*Thread));

    Thread->addSystemClass(initAbstractThreadResourceClass(*Thread));
    Thread->addSystemClass(initAbstractPoolableResourceClass(*Thread));
    hashdeclConnectionPoolOptions = init_hashdecl_ConnectionPoolOptions(*Thread);
    hashdeclConnectionPoolStats = init_hashdecl_ConnectionPoolStats(*Thread);
    Thread->addSystemClass(initAbstractConnectionPoolClass(*Thread));

    Thread->addSystemClass(initFutureClass(*Thread));
    Thread->addSystemClass(initFutureImplClass(*Thread));
    Thread->addSystemClass(initPromiseClass(*Thread));
    Thread->addSystemClass(initWaitGroupClass(*Thread));
    Thread->addSystemClass(initSemaphoreClass(*Thread));
    Thread->addSystemClass(initAutoSemaphoreClass(*Thread));
    Thread->addSystemClass(initCancellationScopeClass(*Thread));
    // NOTE: ChannelIterator + Channel are registered later in QoreNamespace.cpp
    // after AbstractIterator is available (ChannelIterator depends on vparent=AbstractIterator)

    return Thread;
}

void ThreadProgramData::clearAllProgramThreadData(ExceptionSink* xsink) {
    // a destructor run by the release of one family's data can save data in the data of a family that was cleared
    // before, which would survive into the thread's next task (qore#7398): the release repeats until a pass finds no
    // data; a destructor that saves data again at each pass would keep it going for ever, so after
    // QORE_TLD_CLEAR_PASSES passes a last one refuses the data that destructors save (see ThreadData::tld_save_refused)
    constexpr unsigned QORE_TLD_CLEAR_PASSES = 16;
    for (unsigned pass = 0; ; ++pass) {
        bool last = pass >= QORE_TLD_CLEAR_PASSES;
        // the thread's save_thread_data() refuses data in the last pass only
        struct SaveRefusal {
            ThreadData* td;
            bool active;
            SaveRefusal(ThreadData* td, bool active) : td(td), active(active) {
                if (active) {
                    assert(!td->tld_save_refused);
                    td->tld_save_refused = true;
                }
            }
            ~SaveRefusal() {
                if (active) {
                    td->tld_save_refused = false;
                }
            }
        } refusal(td, last);

        std::vector<QoreHashNode*> hashes;
        {
            AutoLocker al(pslock);
            hashes.reserve(tld_map.size());
            for (auto& i : tld_map) {
                i.second->ref();
                hashes.push_back(i.second);
            }
        }
        bool cleared = false;
        // no lock is held here: clearing a hash can run destructors, which can use thread-local data and enter
        // Programs
        for (QoreHashNode* h : hashes) {
            if (!h->empty()) {
                cleared = true;
                qore_hash_private::get(*h)->clear(xsink);
            }
            h->deref(xsink);
        }
        // nothing was left to clear, so no destructor ran in this pass: the data is gone; or the last pass cleared
        // everything, and nothing could be saved in it
        if (!cleared || last) {
            break;
        }
    }
}

namespace {
//! Refuses the assignment of the current thread's thread_local variables while the data of its task is cleared
class ThreadLocalVarClearingHelper {
public:
    ThreadLocalVarClearingHelper(ThreadData& td) : td(td) {
        assert(!td.tlv_clearing);
        td.tlv_clearing = true;
    }

    ~ThreadLocalVarClearingHelper() {
        td.tlv_clearing = false;
    }

    ThreadLocalVarClearingHelper(const ThreadLocalVarClearingHelper&) = delete;
    ThreadLocalVarClearingHelper& operator=(const ThreadLocalVarClearingHelper&) = delete;

private:
    ThreadData& td;
};
}

void clear_all_program_thread_local_data() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return;
    }

    // the task this worker was running has finished: end any cancellation aimed at it, both so the
    // destructors and thread-resource cleanup below cannot be aborted, and so the request does not
    // carry over and immediately cancel the next, unrelated task scheduled on this worker
    end_thread_cancellation();

    // NOTE: do NOT clear td->runtime_loc here — it is needed for exception call stack
    // generation if subsequent cleanup code (e.g. object destructors) throws

    // while the task's thread_local values are released, the destructors that the release runs cannot give the
    // thread's thread_local variables values, as at the end of a thread (see thread_local_vars_finalizing()): a
    // destructor that gave a variable a value whose destructor gave it a value again kept the release going for ever
    // between two tasks of a ThreadPool or AsyncIoController worker, and stopWait() never returned; the thread is not
    // finalized, so the clearing of its other data below and its next task assign them again
    {
        ThreadLocalVarClearingHelper tlvch(*td);
        td->releaseThreadLocalVars(nullptr);
    }

    // clear thread-local hash (tld) in all programs this thread has data in
    {
        ExceptionSink xsink;
        td->tpd->clearAllProgramThreadData(&xsink);
        xsink.handleExceptions();
    }

    // purge thread resources
    {
        ExceptionSink xsink;
        purge_thread_resources(&xsink);
        xsink.handleExceptions();
    }

    // the code run above can have assigned variables, or looked them up, which gave the thread entries without
    // values: they are released as the values of the task were
    {
        ThreadLocalVarClearingHelper tlvch(*td);
        td->releaseThreadLocalVars(nullptr);
    }
    td->tlvmap.clear();
}

void delete_thread_local_data() {
    ThreadData* td = thread_data.get();

    // the thread is terminating; cleanup below must not be aborted by a cancellation
    end_thread_cancellation(true);

    // clear runtime location
    td->runtime_loc = nullptr;

    ExceptionSink xsink;
    // delete any thread data
    thread_data.get()->del(&xsink);

    purge_thread_resources(&xsink);
    xsink.handleExceptions();
}

void delete_qore_threads() {
    QORE_TRACE("delete_qore_threads()");

    // mark threading as inactive
    threads_initialized = false;

    // ma_recursive is not destroyed: a recursive lock can still be created, and a child process created with fork()
    // initializes recursive locks again with it, after qore_cleanup() as before qore_init()

    assert(initial_thread > 0);
    thread_list.deleteDataRelease(initial_thread);
    initial_thread = -1;

#ifdef HAVE_MPFR_BUILDOPT_TLS_P
    // only call mpfr_free_cache if MPFR uses TLS
    if (mpfr_buildopt_tls_p())
        mpfr_free_cache();
#endif
}

QoreListNode* get_thread_list() {
    QoreListNode* l = new QoreListNode(bigIntTypeInfo);

    QoreThreadListIterator i;

    while (i.next()) {
        l->push(*i, nullptr);
    }

    return l;
}

QoreHashNode* getAllCallStacks() {
    return thread_list.getAllCallStacks();
}

QoreListNode* qore_get_thread_call_stack() {
    ThreadData* td = thread_data.get();
    return thread_list.getCallStack(td->current_stack_location.load(std::memory_order_relaxed));
}

bool qore_get_caller_program_id(size_t offset, uint64_t& id) {
    ThreadData* td = thread_data.get();
    if (!td) {
        return false;
    }
    // the entry at the offset from the innermost one, as get_thread_call_stack() lists them; nothing is allocated
    for (const QoreStackLocation* w = td->current_stack_location.load(std::memory_order_relaxed); w;
            w = w->getNext()) {
        if (!offset) {
            QoreProgram* pgm = w->getProgram();
            if (!pgm) {
                return false;
            }
            id = pgm->getProgramId();
            return true;
        }
        --offset;
    }
    return false;
}

QoreHashNode* qore_get_parent_caller_location(size_t offset) {
    ThreadData* td = thread_data.get();
    // a thread that is not registered with Qore (module code in a thread of its own) has no call stack (qore#7594)
    if (!td) {
        return nullptr;
    }
    return thread_list.getParentCallerLocation(td->current_stack_location.load(std::memory_order_relaxed), offset);
}

QoreHashNode* QoreThreadList::getAllCallStacks() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(
        qore_get_complex_list_type(hashdeclCallStackInfo->getTypeInfo())), nullptr);

    auto ph = qore_hash_private::get(**h);

    QoreString str;

    ThreadData* own_td = thread_data.get();

    // the thread list lock keeps the data of each listed thread in place while its stack is walked
    QoreThreadListIterator i;
    while (i.next()) {
        // get call stack; a thread that has not registered yet has none, and a foreign thread that is being
        // deregistered (no longer active) is left out as well
        ThreadData* td = getThreadData(*i);
        if (!td) {
            continue;
        }
        ReferenceHolder<QoreListNode> stack(nullptr);
        if (td == own_td) {
            // this thread cannot pop a location while it is in here, so it reads its own stack directly
            const QoreStackLocation* loc = td->current_stack_location.load(std::memory_order_relaxed);
            if (loc) {
                stack = getCallStack(loc);
            }
        } else {
            stack = walkCallStack(td);
        }
        if (stack && !stack->empty()) {
            // make hash entry
            str.clear();
            str.sprintf("%d", *i);
            ph->setKeyValueIntern(str.c_str(), stack.release());
        }
    }

    return h.release();
}

QoreListNode* QoreThreadList::walkCallStack(ThreadData* td) const {
    assert(td != thread_data.get());
    // held for the whole walk: it serializes walks of this stack, and it is what the thread waits on if it pops a
    // location before the walk has finished
    AutoLocker al(td->stack_walk_lck);

    // cleared before stack_walk_lck is released, on every path out of the walk
    class StackWalkFlagHelper {
    public:
        StackWalkFlagHelper(std::atomic_bool& walked) : walked(walked) {
            // the walker's half of the handshake in publish_popped_stack_location(): the flag is stored before the
            // location is loaded, both sequentially consistent
            walked.store(true, std::memory_order_seq_cst);
        }

        ~StackWalkFlagHelper() {
            walked.store(false, std::memory_order_seq_cst);
        }

    private:
        std::atomic_bool& walked;
    } walk_flag(td->stack_walked);

    if (stack_walk_heavy_barrier) {
        // the barrier that the thread's pops leave to the walker; see publish_popped_stack_location()
        stack_walk_barrier();
    }

    const QoreStackLocation* loc = td->current_stack_location.load(std::memory_order_seq_cst);
    return loc ? getCallStack(loc) : nullptr;
}

QoreListNode* QoreThreadList::getCallStack(const QoreStackLocation* stack_location) const {
    ReferenceHolder<QoreListNode> stack(new QoreListNode(hashdeclCallStackInfo->getTypeInfo()), nullptr);

    const QoreStackLocation* w = stack_location;
    while (w) {
        stack->push(getCallStackHash(*w), nullptr);
        w = w->getNext();
    }

    return stack.release();
}

QoreHashNode* QoreThreadList::getParentCallerLocation(const QoreStackLocation* stack_location, size_t offset) const {
    // the frame at the offset from the innermost one, as get_thread_call_stack() lists them (qore#7564)
    for (const QoreStackLocation* w = stack_location; w; w = w->getNext()) {
        if (!offset) {
            return getCallStackHash(*w);
        }
        --offset;
    }
    return nullptr;
}

// static
QoreHashNode* QoreThreadList::getCallStackHash(qore_call_t call_type, const std::string& code,
        const QoreProgramLocation& loc) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclCallStackInfo, nullptr), nullptr);

    qore_hash_private* ph = qore_hash_private::get(**h);

    ph->setKeyValueIntern("function", new QoreStringNode(code));
    ph->setKeyValueIntern("line",     loc.start_line);
    ph->setKeyValueIntern("endline",  loc.end_line);
    ph->setKeyValueIntern("start_column", static_cast<int64>(loc.start_column));
    ph->setKeyValueIntern("end_column", static_cast<int64>(loc.end_column));
    ph->setKeyValueIntern("file",     new QoreStringNode(loc.getFileValue()));
    // do not set "source" to NOTHING as it must be set to a value according to the hashdecl
    {
        const char* src = loc.getSource();
        if (src) {
            ph->setKeyValueIntern("source", new QoreStringNode(src));
        }
    }
    ph->setKeyValueIntern("offset",   loc.offset);
    ph->setKeyValueIntern("lang",     new QoreStringNode(loc.getLanguageValue()));
    ph->setKeyValueIntern("typecode", call_type);
    // CT_RETHROW is only aded manually
    switch (call_type) {
        case CT_USER:
            ph->setKeyValueIntern("type",  new QoreStringNode("user"));
            break;
        case CT_BUILTIN:
            ph->setKeyValueIntern("type",  new QoreStringNode("builtin"));
            break;
        case CT_NEWTHREAD:
            ph->setKeyValueIntern("type",  new QoreStringNode("new-thread"));
            break;
        case CT_RETHROW:
            ph->setKeyValueIntern("type",  new QoreStringNode("rethrow"));
            break;
        case CT_UNUSED:
        default:
            assert(false);
    }

    return h.release();
}

// static
QoreHashNode* QoreThreadList::getCallStackHash(const QoreStackLocation& stack_loc) {
    ReferenceHolder<QoreHashNode> h(getCallStackHash(stack_loc.getCallType(), stack_loc.getCallName(),
        stack_loc.getLocation()), nullptr);

    QoreProgram* pgm = stack_loc.getProgram();
    if (pgm) {
        qore_hash_private* ph = qore_hash_private::get(**h);

        ph->setKeyValueIntern("programid", pgm->getProgramId());
        const AbstractStatement* statement = stack_loc.getStatement();
        if (statement) {
            unsigned long sid = pgm->getStatementId(statement);
            if (sid) {
                ph->setKeyValueIntern("statementid", sid);
            }
        }
    }

    return h.release();
}

// The thread's data is taken out of the list under lck BEFORE it is deleted: getAllCallStacks() reads the data of
// every listed thread under lck, and it used to find the pointer to data that had already been freed, in the window
// between the delete and the lock.
void QoreThreadList::deleteData(int tid) {
    // the thread's releases from here on take the locking path: its TID's slot can be given to a new thread
    qore_robject_hazard_unregister();
    {
        AutoLocker al(lck);
        entry[tid].thread_data = nullptr;
        // the thread is leaving while its TID stays reserved; its wakeup channel goes with it
        entry[tid].closeCancelWakeup();
    }

    rc_tls_set_call_site_ptr(nullptr);
    delete thread_data.get();
    thread_data.set(nullptr);
}

void QoreThreadList::deleteDataRelease(int tid, bool foreign) {
    // the thread's releases from here on take the locking path: its TID's slot can be given to a new thread
    qore_robject_hazard_unregister();
    {
        AutoLocker al(lck);
        entry[tid].thread_data = nullptr;
    }

    rc_tls_set_call_site_ptr(nullptr);
    delete thread_data.get();
    thread_data.set(nullptr);

    bool last;
    {
        AutoLocker al(lck);
        last = releaseIntern(tid, !foreign);
    }
    notifyJoiners();
    if (last) {
        afterLastRelease();
    }
}

int QoreThreadList::joinThread(int tid, int64 timeout_ms, ExceptionSink* xsink) {
    if (tid <= 0 || tid >= MAX_QORE_THREADS) {
        // no such thread can be running
        return 0;
    }
    if (tid == q_gettid()) {
        xsink->raiseException("THREAD-JOIN-ERROR", "thread_join(): a thread cannot join itself (TID %d)", tid);
        return -1;
    }

    // the deadline is fixed once, as a wakeup is not necessarily for this thread
    std::chrono::steady_clock::time_point deadline;
    if (timeout_ms >= 0) {
        deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    }

    // lock order: join_lck, then lck (qore_check_cancel() in the wait takes lck)
    AutoLocker jl(join_lck);
    uint64_t count;
    {
        AutoLocker al(lck);
        if (entry[tid].available()) {
            return 0;
        }
        // a different count means that the thread has been released, even if its TID was given to another thread
        // since
        count = entry[tid].release_count;
    }

    while (true) {
        int rc;
        if (timeout_ms < 0) {
            rc = join_cond.waitWithInterrupt(&join_lck, xsink);
        } else {
            int64 remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) {
                return released(tid, count) ? 0 : ETIMEDOUT;
            }
            rc = join_cond.waitWithInterrupt(&join_lck, remaining, xsink);
        }
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            return -1;
        }
        if (released(tid, count)) {
            return 0;
        }
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            return ETIMEDOUT;
        }
    }
}

void QoreThreadList::deleteDataReleaseSignalThread() {
    // the thread's releases from here on take the locking path: its TID's slot can be given to a new thread
    qore_robject_hazard_unregister();
    thread_data.get()->del(nullptr);
    {
        AutoLocker al(lck);
        entry[0].thread_data = nullptr;
    }

    rc_tls_set_call_site_ptr(nullptr);
    delete thread_data.get();
    thread_data.set(nullptr);

    AutoLocker al(lck);
    entry[0].joined = true;
    releaseIntern(0);
}

q_user_tld::q_user_tld(void* data, q_thread_local_destructor destructor) : data(data), destructor(destructor) {
}

int q_get_unique_thread_local_data_key() {
    return u_tld_seq.next();
}

void q_save_thread_local_data(int key, void* data, q_thread_local_destructor destructor) {
    ThreadData* td = thread_data.get();
    u_tld_map_t::iterator i = td->u_tld_map.lower_bound(key);
    if (i != td->u_tld_map.end() && i->first == key) {
        // the data saved before is replaced (a map insertion would keep it, freed, with its destructor), and its
        // destructor runs after the new data is stored, so that it can use this API, also for this key; the moves
        // cannot fail, so that the old data is not freed while the entry still holds it (qore#7075)
        q_user_tld old(std::move(i->second));
        i->second.data = data;
        i->second.destructor = std::move(destructor);
        if (old.destructor) {
            old.destructor(old.data);
        }
        return;
    }
    td->u_tld_map.insert(i, u_tld_map_t::value_type(key, {data, destructor}));
}

void* q_swap_thread_local_data(int key, void* new_data, q_thread_local_destructor destructor, bool run_destructor) {
    void* rv;
    ThreadData* td = thread_data.get();
    u_tld_map_t::iterator i = td->u_tld_map.lower_bound(key);
    if (i != td->u_tld_map.end() && i->first == key) {
        rv = i->second.data;
        // the destructor of the old data runs after the new data is stored, as in q_save_thread_local_data()
        // (qore#7075)
        q_user_tld old(std::move(i->second));
        i->second.data = new_data;
        i->second.destructor = std::move(destructor);
        if (old.destructor && run_destructor) {
            old.destructor(old.data);
        }
    } else {
        rv = nullptr;
        td->u_tld_map.insert(i, u_tld_map_t::value_type(key, {new_data, destructor}));
    }
    return rv;
}

void* q_get_thread_local_data(int key) {
    ThreadData* td = thread_data.get();
    u_tld_map_t::iterator i = td->u_tld_map.find(key);
    return i == td->u_tld_map.end() ? nullptr : i->second.data;
}

q_user_tld* q_get_thread_local_data_all(int key) {
    ThreadData* td = thread_data.get();
    u_tld_map_t::iterator i = td->u_tld_map.find(key);
    return i == td->u_tld_map.end() ? nullptr : &i->second;
}

int q_remove_thread_local_data(int key, q_user_tld& data, bool run_destructor) {
    ThreadData* td = thread_data.get();
    u_tld_map_t::iterator i = td->u_tld_map.find(key);
    if (i == td->u_tld_map.end()) {
        return -1;
    }
    data = i->second;
    td->u_tld_map.erase(i);
    if (run_destructor && data.destructor) {
        data.destructor(data.data);
    }
    return 0;
}

// --- Thread Cancellation API ---

#ifdef DEBUG
thread_local std::function<void()>* qore_dbg_cancel_before_publish = nullptr;
#endif

//! returns true if a cancellation request with the given scope applies to the code of a background thread's Program
/** A request scoped to another Program applies only while the thread runs that Program's code, so it is not
    published: the thread's FINISHED event reports whether it ended the thread.
*/
static bool qore_lifecycle_cancel_applies(const ThreadEntry& e, qore_program_id_t scope_pgm_id) {
    return e.lifecycle_hub && (!scope_pgm_id || scope_pgm_id == e.lifecycle_pgm_id);
}

//! returns true if a request that applies to the code of a background thread's Program is pending; lck must be held
static bool qore_lifecycle_cancel_pending(ThreadEntry& e) {
    return e.lifecycle_hub && (e.cancel_unscoped.load(std::memory_order_relaxed)
        || e.findScopedCancel(e.lifecycle_pgm_id));
}

//! claims a pending cancellation request of a background thread for its lifecycle event; called with lck held
/** Called when the thread sets its hub, for a request made before: the unscoped request if there is one, else the
    request scoped to the thread's Program

    @return true if a request was claimed
*/
static bool qore_claim_pending_lifecycle_cancel(ThreadEntry& e) {
    const QoreStringNode* reason;
    if (e.cancel_unscoped.load(std::memory_order_relaxed)) {
        reason = e.cancel_reason;
    } else if (const QoreScopedCancelRequest* r = e.findScopedCancel(e.lifecycle_pgm_id)) {
        reason = r->reason;
    } else {
        return false;
    }
    QoreLifecycleCancelClaim claim;
    if (reason) {
        claim.reason = reason->c_str();
        claim.has_reason = true;
    }
    e.lifecycle_cancels.reserve(e.lifecycle_cancels.size() + 1);
    claim.gen = ++e.lifecycle_cancel_gen;
    e.lifecycle_cancels.push_back(std::move(claim));
    return true;
}

void ThreadEntry::clearCancelState(unsigned bits) {
    cancel_requested.fetch_and(~bits, std::memory_order_release);
    if (bits & QCR_THREAD_CANCEL) {
        cancel_unscoped.store(false, std::memory_order_release);
        if (cancel_reason) {
            cancel_reason->deref();
            cancel_reason = nullptr;
        }
        for (QoreScopedCancelRequest& r : cancel_scoped) {
            if (r.reason) {
                r.reason->deref();
            }
        }
        cancel_scoped.clear();
    }
}

int QoreThreadList::cancelThread(int tid, const char* reason, qore_program_id_t scope_pgm_id) {
    // a new request to a background thread whose code runs is claimed under the lock and published to its Program's
    // lifecycle subscriptions after the lock is released; the thread publishes its claims as well before it ends, so
    // a request is published even if the thread ends first
    ProgramThreadHubHolder hub;
    int64 thread_id = 0;
    QoreLifecycleCancelClaim claim;
    {
        AutoLocker al(lck);
        if (tid <= 0 || tid >= MAX_QORE_THREADS) {
            return -1;
        }
        // a thread that has been started but is not running yet (the TID returned by background or q_start_thread()
        // before the new thread registers itself) keeps the request; ThreadEntry::activate() leaves it in place, so
        // it takes effect at the thread's first cancellation check point instead of being dropped
        if (!entry[tid].active() && entry[tid].status != QTS_NA) {
            return -1;
        }
        ThreadEntry& e = entry[tid];
        // everything that can fail is done before the request is recorded: if an allocation fails, the exception
        // propagates to the requester and the thread's pending requests are unchanged.  A scoped request is never
        // recorded as an unscoped one instead, as that would let it reach code outside its scope
        SimpleRefHolder<QoreStringNode> new_reason(reason ? new QoreStringNode(reason) : nullptr);
        // a request made while one that applies to the thread's Program is pending is not a new one
        bool claim_it = qore_lifecycle_cancel_applies(e, scope_pgm_id) && !qore_lifecycle_cancel_pending(e);
        // the entry's copy of the claim, moved into the entry once the request is recorded
        QoreLifecycleCancelClaim entry_claim;
        if (claim_it) {
            if (reason) {
                claim.reason = reason;
                claim.has_reason = true;
            }
            entry_claim = claim;
            e.lifecycle_cancels.reserve(e.lifecycle_cancels.size() + 1);
        }
        QoreScopedCancelRequest* slot = nullptr;
        if (scope_pgm_id) {
            slot = e.findScopedCancel(scope_pgm_id);
            if (!slot) {
                // the last step that can fail; nothing below throws
                e.cancel_scoped.push_back({scope_pgm_id, nullptr});
                slot = &e.cancel_scoped.back();
            }
        }
        // a repeat request from the same requester replaces its reason if it gives one
        QoreStringNode*& reason_ref = slot ? slot->reason : e.cancel_reason;
        if (new_reason) {
            if (reason_ref) {
                reason_ref->deref();
            }
            reason_ref = new_reason.release();
        }
        if (!slot) {
            // publish the request before the request flag; the target reads it without the lock only after
            // observing the flag, so this release store pairs with the acquire load in hasUnscopedCancelRequest()
            e.cancel_unscoped.store(true, std::memory_order_release);
        }
        // seq_cst pairs with seq_cst on the waiter side (register waiting_on, then check flag) to
        // defeat the lost-wakeup race in QoreCondition::waitWithInterrupt
        e.cancel_requested.fetch_or(QCR_THREAD_CANCEL, std::memory_order_seq_cst);
        // wake the target if it's blocked (or about to block) in a cancellable condition wait
        wakeCondWaiter(tid);
        // wake the target if it's blocked in qore_cancellable_poll(); the waiter clears waiting_fd under
        // lck before it drains or closes the channel
        signalWaitingFd(tid);
        if (claim_it) {
            claim.gen = entry_claim.gen = ++e.lifecycle_cancel_gen;
            // capacity was reserved above, and the move does not allocate
            e.lifecycle_cancels.push_back(std::move(entry_claim));
            e.lifecycle_hub->ref();
            hub.set(e.lifecycle_hub);
            thread_id = e.lifecycle_thread_id;
        }
    }
    if (hub) {
#ifdef DEBUG
        // tests delay the publication until the thread has ended (dbg_cancel_thread_after_end())
        if (qore_dbg_cancel_before_publish) {
            (*qore_dbg_cancel_before_publish)();
        }
#endif
        hub->cancelRequested(thread_id, claim.gen, claim.has_reason ? claim.reason.c_str() : nullptr);
        // the claim is published; the thread no longer needs it, unless it has already taken it to publish it itself,
        // and once it has been removed, the hub need not keep its generation to detect a second publication
        if (releaseLifecycleCancelClaim(tid, thread_id, claim.gen)) {
            hub->cancelClaimReleased(thread_id, claim.gen);
        }
    }
    return 0;
}

#ifdef DEBUG
size_t QoreThreadList::getLifecycleCancelClaimCount(int tid) {
    if (tid <= 0 || tid >= MAX_QORE_THREADS) {
        return 0;
    }
    AutoLocker al(lck);
    return entry[tid].lifecycle_cancels.size();
}
#endif

bool QoreThreadList::releaseLifecycleCancelClaim(int tid, int64 thread_id, uint64_t gen) {
    AutoLocker al(lck);
    ThreadEntry& e = entry[tid];
    // the TID may have been released and reused since the claim was made
    if (e.lifecycle_thread_id != thread_id) {
        return false;
    }
    for (lifecycle_cancel_claims_t::iterator i = e.lifecycle_cancels.begin(), end = e.lifecycle_cancels.end();
            i != end; ++i) {
        if (i->gen == gen) {
            e.lifecycle_cancels.erase(i);
            return true;
        }
    }
    return false;
}

void QoreThreadList::setLifecycleHub(int tid, ProgramThreadHub* hub, int64 thread_id, qore_program_id_t pgm_id,
        lifecycle_cancel_claims_t& claims) {
    assert(tid > 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(lck);
    ThreadEntry& e = entry[tid];
    assert(!e.lifecycle_hub);
    e.lifecycle_hub = hub;
    e.lifecycle_thread_id = thread_id;
    e.lifecycle_pgm_id = pgm_id;
    // a request made before the hub was set was not claimed by its canceller; the thread publishes it itself now
    if ((e.cancel_requested.load(std::memory_order_seq_cst) & QCR_THREAD_CANCEL)
        && qore_claim_pending_lifecycle_cancel(e)) {
        claims.swap(e.lifecycle_cancels);
    }
}

void QoreThreadList::clearLifecycleHub(int tid, lifecycle_cancel_claims_t& claims) {
    assert(tid > 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(lck);
    ThreadEntry& e = entry[tid];
    e.lifecycle_hub = nullptr;
    e.lifecycle_thread_id = 0;
    e.lifecycle_pgm_id = 0;
    claims.swap(e.lifecycle_cancels);
}

void QoreThreadList::requestSandboxLimit(const std::vector<int>& tids) {
    if (tids.empty()) {
        return;
    }
    AutoLocker al(lck);
    for (int tid : tids) {
        assert(tid > 0 && tid < MAX_QORE_THREADS);
        // seq_cst pairs with the waiter side exactly as in cancelThread()
        entry[tid].cancel_requested.fetch_or(QCR_SANDBOX_LIMIT, std::memory_order_seq_cst);
        // a limit also ends the waits of a trusted destructor
        wakeCondWaiter(tid, true);
        signalWaitingFd(tid, true);
    }
}

void QoreThreadList::requestSandboxLimit(int tid) {
    assert(tid > 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(lck);
    entry[tid].cancel_requested.fetch_or(QCR_SANDBOX_LIMIT, std::memory_order_seq_cst);
    // a limit also ends the waits of a trusted destructor
    wakeCondWaiter(tid, true);
    signalWaitingFd(tid, true);
}

int QoreThreadList::requestScopeCancel(int tid, uint64_t serial) {
    if (tid <= 0 || tid >= MAX_QORE_THREADS) {
        return -1;
    }
    AutoLocker al(lck);
    ThreadEntry& e = entry[tid];
    // the owner has ended: a thread with its TID now is not the owner (its scopes were released when it ended)
    if (!e.active() || e.release_count != serial) {
        return -1;
    }
    // seq_cst pairs with the waiter side exactly as in cancelThread()
    e.cancel_requested.fetch_or(QCR_SCOPE_CANCEL, std::memory_order_seq_cst);
    // not a limit: a wait that only a sandbox limit can end (in a trusted destructor) is not woken
    wakeCondWaiter(tid);
    signalWaitingFd(tid);
    return 0;
}

//! Returns the outermost requested scope of the thread, or nullptr; takes no lock and does not change the list
static const qore_cancel_scope* qore_find_requested_scope(const ThreadData* td) {
    for (const qore_cancel_scope* s = td->cancel_scope_head; s; s = s->next) {
        if (s->getState() == qore_cancel_scope::REQUESTED) {
            return s;
        }
    }
    return nullptr;
}

bool QoreThreadList::clearScopeCancel(int tid, const ThreadData* td) {
    assert(tid > 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(lck);
    if (td && qore_find_requested_scope(td)) {
        return false;
    }
    entry[tid].clearCancelState(QCR_SCOPE_CANCEL);
    return true;
}

bool QoreThreadList::clearSandboxLimit(int tid, const QoreSandboxBudgetStack& budgets) {
    assert(tid > 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(lck);
    // only the thread itself flags a memory limit, so that needs no lock, but it is checked here as well
    if (budgets.findExpired() || budgets.isIsolationRefused() || qore_sb_find_over_limit()) {
        return false;
    }
    entry[tid].clearCancelState(QCR_SANDBOX_LIMIT);
    return true;
}

void QoreThreadList::signalWaitingFd(int tid, bool limit) {
#ifdef HAVE_POLL
    int fd = entry[tid].waiting_fd.load(std::memory_order_seq_cst);
    // a wait that only a sandbox limit can end is not woken for anything else: it would deliver nothing
    if (fd >= 0 && (limit || !entry[tid].waiting_fd_limits_only.load(std::memory_order_relaxed))) {
#ifdef DEBUG
        ++entry[tid].dbg_cancel_wakes;
#endif
        qore_cancel_wakeup_signal(fd);
    }
#endif
}

int QoreThreadList::getCancelWakeupFd(int tid) {
#ifdef HAVE_POLL
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    assert(entry[tid].waiting_fd.load(std::memory_order_relaxed) == -1);
    pid_t pid = getpid();
    AutoLocker al(lck);
    ThreadEntry& te = entry[tid];
    if (te.wake_fd != -1) {
        if (te.wake_pid == pid) {
            return te.wake_fd;
        }
        // inherited from the parent process over fork(): a child must never share its channel with
        // its parent, so that a cancellation in either process cannot wake the other
        te.closeCancelWakeup();
    }
    int fd = qore_cancel_wakeup_create();
    if (fd < 0) {
        return -1;
    }
    te.wake_fd = fd;
    te.wake_pid = pid;
    return fd;
#else
    errno = ENOSYS;
    return -1;
#endif
}

void QoreThreadList::clearCurrentWaitingFd(int tid) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
#ifdef DEBUG
    // before the registration is cleared and outside the lock: see unregisterCondWait()
    dbgNoteWait(tid, false);
#endif
    AutoLocker al(lck);
    entry[tid].waiting_fd.store(-1, std::memory_order_seq_cst);
}

#ifdef DEBUG
void QoreThreadList::dbgNoteWait(int tid, bool in_wait) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    AutoLocker al(dbg_wait_lck);
    entry[tid].dbg_in_wait.store(in_wait);
    if (in_wait) {
        dbg_wait_cond.broadcast();
    }
}

bool QoreThreadList::dbgWaitForWait(int tid, int64 timeout_ms) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AutoLocker al(dbg_wait_lck);
    while (!entry[tid].dbg_in_wait.load()) {
        int64 remaining_ms = (deadline_us - q_get_monotonic_us()) / 1000;
        if (remaining_ms <= 0
            || dbg_wait_cond.wait(&dbg_wait_lck, static_cast<int>(std::min<int64>(remaining_ms, INT_MAX)))) {
            if (!entry[tid].dbg_in_wait.load()) {
                return false;
            }
        }
    }
    return true;
}

int64 q_get_cancel_wake_count(int tid) {
    if (tid < 0) {
        tid = q_gettid();
    }
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return 0;
    }
    return thread_list.dbgGetCancelWakes(tid);
}

bool QoreThreadList::dbgCancelInWait(int tid, const char* reason, int64 timeout_ms) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    AutoLocker al(dbg_wait_lck);
    while (!entry[tid].dbg_in_wait.load()) {
        int64 remaining_ms = (deadline_us - q_get_monotonic_us()) / 1000;
        if (remaining_ms <= 0
            || dbg_wait_cond.wait(&dbg_wait_lck, static_cast<int>(std::min<int64>(remaining_ms, INT_MAX)))) {
            if (!entry[tid].dbg_in_wait.load()) {
                return false;
            }
        }
    }
    // the thread cannot leave its registered wait while the debug lock is held (it notes the end of the wait first),
    // so the request is delivered to that wait
    return !qore_cancel_thread(tid, reason);
}

bool q_cancel_in_cancellable_wait(int tid, const char* reason, int64 timeout_ms) {
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return false;
    }
    return thread_list.dbgCancelInWait(tid, reason, timeout_ms);
}

bool QoreThreadList::dbgWaitForIdleThreads(int64 max_threads, int64 timeout_ms, ExceptionSink* xsink) {
    if (max_threads < 0 || max_threads > MAX_QORE_THREADS || timeout_ms < 0 || timeout_ms > INT_MAX) {
        return false;
    }
    const int64 deadline = q_get_monotonic_us() + timeout_ms * 1000;
    for (;;) {
        {
            AutoLocker al(join_lck);
            while (getNumThreads() > max_threads) {
                int64 remaining = deadline - q_get_monotonic_us();
                if (remaining <= 0 || join_cond.waitWithInterrupt(&join_lck, (remaining + 999) / 1000, xsink)
                        == QORE_COND_RESULT_INTERRUPTED) {
                    return false;
                }
            }
        }
        // An external worker can release its TID before its native join completes.
        if (!tp_thread_counter.getCount()) {
            return true;
        }
        int64 remaining = deadline - q_get_monotonic_us();
        if (remaining <= 0 || tp_thread_counter.waitForZero(xsink, (remaining + 999) / 1000)) {
            return false;
        }
    }
}

bool q_wait_for_cancellable_wait(int tid, int64 timeout_ms) {
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return false;
    }
    return thread_list.dbgWaitForWait(tid, timeout_ms);
}
#endif

void QoreThreadList::wakeAllWaiters() {
    AutoLocker al(lck);
    for (int t = 0; t < MAX_QORE_THREADS; ++t) {
        wakeCondWaiter(t);
        signalWaitingFd(t);
    }
}

// --- cancellable condition waits ---
//
// A waiter holds its mutex from its check for a cancellation request until pthread_cond_wait() releases it, so a
// broadcast made in that window without the mutex would be lost.  A canceller therefore only broadcasts after it
// has held the mutex: at once if it can take the mutex without blocking, otherwise through the condition waker
// thread, which blocks on the mutex until the waiter releases it.  The canceller itself never blocks on a waiter's
// mutex, so a canceller holding that mutex (or anything its holder waits for) cannot deadlock.
//
// Lock order: a waiter's mutex -> the wait registry lock (cond_waker.lck); thread_list.lck -> the wait registry
// lock; the waker thread never blocks on a waiter's mutex while holding the wait registry lock.
namespace {
class QoreCondWaker {
public:
    ~QoreCondWaker() {
        // qore_cleanup() stops the thread; this covers a host that reaches static destruction without it
        stop();
    }

    //! the lock guarding the wait registry fields of every ThreadEntry and the waker's queue
    QoreThreadLock lck;
    //! signalled when a wakeup handed to the waker has completed
    QoreCondition done;

    //! Starts the waker thread in this process if it is not running; lck must be held
    int ensureStarted() {
        pid_t pid = getpid();
        if (started && started_pid == pid) {
            return 0;
        }
        if (started) {
            // forked: the thread does not exist in this process, and nothing in the child can be queued, since
            // the only thread that exists here was running fork() and not waiting
            started = false;
            head = tail = -1;
        }
        // it runs no Qore code and handles no signals (qore#6433)
        int rc = q_create_native_worker(&native_id, entry, this);
        if (rc) {
            errno = rc;
            return -1;
        }
        started = true;
        started_pid = pid;
        return 0;
    }

    //! Queues a wakeup of the given entry's waiter; lck must be held and the waker started
    void queue(ThreadEntry* entries, int tid, void* cond, QoreCondBroadcastFn broadcast, pthread_mutex_t* m) {
        assert(started && started_pid == getpid());
        ThreadEntry& te = entries[tid];
        if (te.wake_queued) {
            // the queued wakeup has not taken the mutex yet, so it covers this request too
            return;
        }
        te.wake_cond = cond;
        te.wake_broadcast = broadcast;
        te.wake_mutex = m;
        te.wake_queued = true;
        te.wake_next = -1;
        if (tail == -1) {
            head = tid;
        } else {
            entries[tail].wake_next = tid;
        }
        tail = tid;
        cond_ready.signal();
    }

    void stop() {
        {
            AutoLocker al(lck);
            if (!started || started_pid != getpid()) {
                return;
            }
            stopping = true;
            cond_ready.signal();
        }
        int rc = pthread_join(native_id, nullptr);
        if (rc) {
            fprintf(stderr, "qore: cannot join the condition waker thread: %s\n", strerror(rc));
            abort();
        }
        AutoLocker al(lck);
        started = stopping = false;
    }

    //! makes the waker usable in the child after fork(), where its thread does not exist
    /** The lock was acquired before fork(); the thread is started again when it is next needed (see ensureStarted())
    */
    void forkChild() {
        started = stopping = false;
        head = tail = -1;
        qore_condition_ops(done).reinitAfterFork();
        qore_condition_ops(cond_ready).reinitAfterFork();
        // held by this thread since the prepare handler: released (issue #6817)
        lck.unlock();
    }

private:
    QoreCondition cond_ready;
    pthread_t native_id{};
    pid_t started_pid = 0;
    int head = -1;
    int tail = -1;
    bool started = false;
    bool stopping = false;

    static void* entry(void* arg) {
        static_cast<QoreCondWaker*>(arg)->run();
        return nullptr;
    }

    void run();
};
}

static QoreCondWaker cond_waker;

void QoreCondWaker::run() {
#ifdef QORE_HAVE_THREAD_NAME
    q_set_thread_name("qore-cond-waker");
#endif
    ThreadEntry* entries = thread_list.getEntryArray();
    SafeLocker sl(lck);
    while (true) {
        while (head == -1 && !stopping) {
            cond_ready.wait(lck);
        }
        if (head == -1) {
            return;
        }
        int tid = head;
        ThreadEntry& te = entries[tid];
        head = te.wake_next;
        if (head == -1) {
            tail = -1;
        }
        te.wake_next = -1;
        te.wake_queued = false;
        te.wake_busy = true;
        void* cond = te.wake_cond;
        QoreCondBroadcastFn broadcast = te.wake_broadcast;
        pthread_mutex_t* m = te.wake_mutex;
        sl.unlock();
        // the waiter cannot return from its wait while wake_busy is set, so the condition and mutex are alive;
        // holding the mutex means that the waiter has either blocked (and the broadcast wakes it) or not yet
        // checked for the request (and will see it)
        pthread_mutex_lock(m);
        pthread_mutex_unlock(m);
        broadcast(cond);
        sl.lock();
        te.wake_busy = false;
        if (!te.wake_queued) {
            te.wake_cond = nullptr;
            te.wake_broadcast = nullptr;
            te.wake_mutex = nullptr;
        }
        done.broadcast();
    }
}

void QoreThreadList::forkChild(int tid) {
    // the threads of the parent other than the forking thread do not exist in the child
    for (int i = 0; i < MAX_QORE_THREADS; ++i) {
        if (i != tid && !entry[i].available()) {
            entry[i].abandonAfterFork();
        }
    }
    num_threads = (tid > 0 && !entry[tid].available()) ? 1 : 0;
    // the main thread ends the process when it ends; a child that another thread created has no main thread and ends
    // when its last thread that runs Qore code ends (qore#7613)
    fork_child_without_main = fork_thread_not_main;
    fork_child_ending.store(false, std::memory_order_relaxed);
    // held by this thread since forkPrepare(): released, so that the release is seen (by ThreadSanitizer, which
    // otherwise considers it held by this thread for the rest of the child's life; issue #6817), as
    // QoreForkThreadLock::child() does
    lck.unlock();
    // the joiners of the parent do not exist in the child, and one of them may have held join_lck
    join_lck.reinitAfterFork();
    qore_condition_ops(join_cond).reinitAfterFork();
#ifdef DEBUG
    // a thread of the parent may have held the lock of dbgNoteWait(), which every cancellable wait takes
    dbg_wait_lck.reinitAfterFork();
    qore_condition_ops(dbg_wait_cond).reinitAfterFork();
#endif
}

void qore_fork_child_threads_ended() {
    // as with exit() in a process whose only thread runs Qore code
    qore_exit_process_intern(0, true);
}

bool qore_fork_thread_is_not_main(bool process_without_main) {
    ThreadData* td = thread_data.get();
    // a foreign thread goes on with the code of the application that it belongs to; the main thread is the thread that
    // initialized the library, which its application (the qore binary, an embedding application) ends the process in
    return td && td->tid > 0 && !td->foreign && (process_without_main || td->tid != initial_thread);
}

int qore_fork_get_tid() {
    ThreadData* td = thread_data.get();
    return td ? td->tid : -1;
}

namespace {
//! the fork handler of the thread list: only the forking thread exists in the child
class QoreThreadListForkHandler : public QoreForkHandler {
public:
    QoreThreadListForkHandler() : QoreForkHandler(QFLR_THREAD_LIST, "thread_list") {
    }

    void prepare() noexcept override {
        thread_list.forkPrepare();
    }

    void parent() noexcept override {
        thread_list.forkParent();
    }

    void child() noexcept override {
        thread_list.forkChild(qore_fork_get_tid());
    }
};

//! the fork handler of the process-wide thread counters: the child keeps only the forking thread's share
/** Otherwise the child's exit and the end of its Programs would wait for threads that do not exist in it
*/
class QoreThreadCountersForkHandler : public QoreForkHandler {
public:
    QoreThreadCountersForkHandler() : QoreForkHandler(QFLR_THREAD_COUNTERS, "thread_counters") {
    }

    void prepare() noexcept override {
        qore_counter_ops(thread_counter).lockForFork();
        qore_counter_ops(tp_thread_counter).lockForFork();
    }

    void parent() noexcept override {
        qore_counter_ops(tp_thread_counter).unlockForFork();
        qore_counter_ops(thread_counter).unlockForFork();
    }

    void child() noexcept override {
        // held by this thread since prepare(): released (issue #6817)
        qore_counter_ops(tp_thread_counter).releaseAfterFork(qore_tp_thread_counter_share);
        qore_counter_ops(thread_counter).releaseAfterFork(qore_thread_counter_share);
    }
};

//! the fork handler of the condition waker: its thread is started again in the child when it is needed
class QoreCondWakerForkHandler : public QoreForkHandler {
public:
    QoreCondWakerForkHandler() : QoreForkHandler(QFLR_COND_WAKER, "cond_waker") {
    }

    void prepare() noexcept override {
        cond_waker.lck.lock();
    }

    void parent() noexcept override {
        cond_waker.lck.unlock();
    }

    void child() noexcept override {
        cond_waker.forkChild();
    }
};

//! the fork handler of the external thread reaper: its thread is started again in the child when it is needed
class QoreThreadReaperForkHandler : public QoreForkHandler {
public:
    QoreThreadReaperForkHandler() : QoreForkHandler(QFLR_LEAF, "external_thread_reaper") {
    }

    void prepare() noexcept override {
        external_thread_reaper.forkPrepare();
    }

    void parent() noexcept override {
        external_thread_reaper.forkParent();
    }

    void child() noexcept override {
        external_thread_reaper.forkChild();
    }
};

QoreThreadListForkHandler thread_list_fork_handler;
QoreThreadCountersForkHandler thread_counters_fork_handler;
QoreCondWakerForkHandler cond_waker_fork_handler;
QoreThreadReaperForkHandler thread_reaper_fork_handler;
QoreForkThreadLock stack_lck_fork_handler(stack_lck, QFLR_STACK, "stack_lck");
QoreForkThreadLock u_tld_seq_fork_handler(u_tld_seq, QFLR_LEAF, "u_tld_seq");
}

void qore_stop_cond_waker() {
    cond_waker.stop();
}

int QoreThreadList::registerCondWait(int tid, void* cond, QoreCondBroadcastFn broadcast, pthread_mutex_t* m,
        bool limits_only) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    {
        AutoLocker al(cond_waker.lck);
        // the waker must be available before the thread can be woken through it
        if (cond_waker.ensureStarted()) {
            return -1;
        }
        ThreadEntry& te = entry[tid];
        assert(!te.waiting_on && !te.wake_queued && !te.wake_busy);
        te.waiting_on = cond;
        te.waiting_broadcast = broadcast;
        te.waiting_mutex = m;
        te.waiting_limits_only = limits_only;
    }
#ifdef DEBUG
    // noted outside the registry lock: dbgCancelInWait() requests the cancellation with the debug lock held
    dbgNoteWait(tid, true);
#endif
    return 0;
}

void QoreThreadList::unregisterCondWait(int tid, pthread_mutex_t* m) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
#ifdef DEBUG
    // before the registration is cleared and outside the registry lock: a request that dbgCancelInWait() is making
    // is delivered to the registered wait first
    dbgNoteWait(tid, false);
#endif
    SafeLocker sl(cond_waker.lck);
    ThreadEntry& te = entry[tid];
    assert(te.waiting_mutex == m);
    te.waiting_on = nullptr;
    te.waiting_broadcast = nullptr;
    te.waiting_mutex = nullptr;
    te.waiting_limits_only = false;
    if (!te.wake_queued && !te.wake_busy) {
        return;
    }
    // a wakeup with the waker thread uses the condition and mutex: release the mutex so that it can complete,
    // wait for it, and then reacquire the mutex (never while holding the registry lock)
    pthread_mutex_unlock(m);
    while (te.wake_queued || te.wake_busy) {
        cond_waker.done.wait(cond_waker.lck);
    }
    sl.unlock();
    pthread_mutex_lock(m);
}

void QoreThreadList::wakeCondWaiter(int tid, bool limit) {
    AutoLocker al(cond_waker.lck);
    ThreadEntry& te = entry[tid];
    // a wait that only a sandbox limit can end is not woken for anything else: it would deliver nothing
    if (!te.waiting_on || (te.waiting_limits_only && !limit)) {
        return;
    }
#ifdef DEBUG
    ++te.dbg_cancel_wakes;
#endif
    // the registration cannot be cleared while the registry lock is held, so the condition and mutex are alive
    if (!pthread_mutex_trylock(te.waiting_mutex)) {
        // the waiter is not between its check for the request and its wait
        pthread_mutex_unlock(te.waiting_mutex);
        te.waiting_broadcast(te.waiting_on);
        return;
    }
    // the mutex is held - possibly by the waiter about to block, or by the caller: hand the wakeup to the waker
    // thread, which was started when the waiter registered
    cond_waker.queue(entry, tid, te.waiting_on, te.waiting_broadcast, te.waiting_mutex);
}

#ifndef NDEBUG
namespace qore_fast_route_guard {
    thread_local int depth = 0;
    thread_local int* probe = nullptr;

    void violation(const char* where) {
        if (probe) {
            ++*probe;
            return;
        }
        fprintf(stderr, "FATAL: %s() was reached from inside an HTTP fast route: fast routes run on an async I/O "
            "thread and must not run Qore code or block (see design/http-server-fast-routes.md)\n", where);
        fflush(stderr);
        abort();
    }
}
#endif

int qore_fast_route_guard_probe(const char* kind, const ResolvedCallReferenceNode* cb, ExceptionSink* xsink) {
#ifdef NDEBUG
    (void)kind;
    (void)cb;
    (void)xsink;
    return -1;
#else
    // a kind with the prefix "abort-" is run without counting, so that the guard aborts the process
    bool counting = true;
    if (!strncmp(kind, "abort-", 6)) {
        counting = false;
        kind += 6;
    }
    struct ProbeHolder {
        int violations = 0;
        FastRouteScope scope;
        explicit ProbeHolder(bool counting) {
            if (counting) {
                qore_fast_route_guard::probe = &violations;
            }
        }
        ~ProbeHolder() {
            qore_fast_route_guard::probe = nullptr;
        }
    } probe(counting);

    if (!strcmp(kind, "code")) {
        if (cb) {
            ValueHolder rv(cb->invoke(nullptr, xsink), xsink);
        }
    } else if (!strcmp(kind, "wait")) {
        pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
        QoreCondition cond;
        pthread_mutex_lock(&m);
        qore_cond_wait_cancellable(cond, &m, 1, xsink, "guard test");
        pthread_mutex_unlock(&m);
    } else if (strcmp(kind, "none")) {
        xsink->raiseException("FAST-ROUTE-GUARD-TEST-ERROR", "unknown kind '%s'", kind);
        return 0;
    }
    return probe.violations;
#endif
}

//! Returns true if only a sandbox limit can be delivered to the current thread's waits now
/** In the destructor of a trusted class, a thread cancellation and a program interrupt are deferred, so a wait made
    there is registered to be woken only by a sandbox limit (see ThreadEntry::waiting_limits_only)
*/
static bool qore_cancel_limits_only() {
    ThreadData* td = thread_data.get();
    return td && td->dtor_cancel_defer_count;
}

//! The implementation of the cancellable condition waits, for any kind of condition variable with a pthread mutex
/** @param cond the condition, woken with \a broadcast by a cancellation
    @param broadcast wakes every waiter of \a cond
    @param m the mutex that the caller holds and waits with
    @param wait blocks on the condition, releasing \a m and holding it again when it returns; returns non-zero on a
    timeout

    See qore_cond_wait_cancellable() for the other parameters and the return value.
*/
template <typename Wait>
static int qore_cond_wait_cancellable_intern(void* cond, QoreCondBroadcastFn broadcast, pthread_mutex_t* m,
        ExceptionSink* xsink, const char* operation, int (*before_block)(void*), void* before_block_arg,
        Wait wait) {
    // a fast route must never block
    QORE_ASSERT_NOT_IN_FAST_ROUTE();
    // a request made before the wait
    if (qore_check_cancel(xsink, operation)) {
        return QORE_COND_RESULT_INTERRUPTED;
    }
    int tid = q_gettid();
    // a thread unknown to Qore cannot be cancelled, and nothing can be delivered while cancellation is deferred or
    // once no other thread can run (the condition waker has been stopped for good: see qore_thread_start_closed)
    if (tid < 0 || tid >= MAX_QORE_THREADS || qore_is_cancel_deferred()
            || qore_thread_start_closed.load(std::memory_order_acquire)) {
        if (before_block && before_block(before_block_arg)) {
            return QORE_COND_RESULT_SUCCESS;
        }
        return wait() ? QORE_COND_RESULT_TIMEOUT : QORE_COND_RESULT_SUCCESS;
    }
#ifdef DEBUG
    if (void (*register_hook)() = qore_cond_wait_register_hook.load()) {
        register_hook();
    }
#endif
    if (thread_list.registerCondWait(tid, cond, broadcast, m, qore_cancel_limits_only())) {
        if (xsink) {
            xsink->raiseErrnoException("THREAD-CREATION-FAILURE", errno, "%s: cannot start the condition waker "
                "thread that wakes cancelled threads", operation);
            return QORE_COND_RESULT_INTERRUPTED;
        }
        // without an exception sink the failure cannot be reported: the wait is not a cancellation point
        if (before_block && before_block(before_block_arg)) {
            return QORE_COND_RESULT_SUCCESS;
        }
        return wait() ? QORE_COND_RESULT_TIMEOUT : QORE_COND_RESULT_SUCCESS;
    }
    // a request made after the registration: either this check sees it, or the canceller sees the registration and
    // wakes the wait once it has held the mutex, which this thread holds until it blocks
    if (qore_check_cancel(xsink, operation)) {
        thread_list.unregisterCondWait(tid, m);
        return QORE_COND_RESULT_INTERRUPTED;
    }
    // the caller's own condition, made with the same ordering: a thread that sets what it reads and then wakes this
    // one either is seen here, or sees the registration
    if (before_block && before_block(before_block_arg)) {
        thread_list.unregisterCondWait(tid, m);
        return QORE_COND_RESULT_SUCCESS;
    }
#ifdef DEBUG
    void (*hook)() = qore_cond_wait_window_hook.load();
    if (hook) {
        hook();
    }
#endif
    int rc = wait();
    thread_list.unregisterCondWait(tid, m);
    // woken by a request, or a request made while waking up
    if (qore_check_cancel(xsink, operation)) {
        return QORE_COND_RESULT_INTERRUPTED;
    }
    return rc ? QORE_COND_RESULT_TIMEOUT : QORE_COND_RESULT_SUCCESS;
}

static void qore_condition_broadcast(void* cond) {
    static_cast<QoreCondition*>(cond)->broadcast();
}

int qore_cond_wait_cancellable(QoreCondition& cond, pthread_mutex_t* m, int64 timeout_ms, ExceptionSink* xsink,
        const char* operation, int (*before_block)(void*), void* before_block_arg) {
    return qore_cond_wait_cancellable_intern(&cond, qore_condition_broadcast, m, xsink, operation, before_block,
        before_block_arg, [&cond, m, timeout_ms]() { return cond.wait2(m, timeout_ms); });
}

// the registry tries, locks and unlocks the mutex of a registered wait as a pthread mutex
static_assert(std::is_same<std::mutex::native_handle_type, pthread_mutex_t*>::value,
    "std::mutex must be a pthread mutex for its waits to be registered for a cancellation wakeup");

static void qore_std_condition_broadcast(void* cond) {
    static_cast<std::condition_variable*>(cond)->notify_all();
}

int qore_cond_wait_cancellable(std::condition_variable& cond, std::unique_lock<std::mutex>& l,
        const std::chrono::steady_clock::time_point* deadline, ExceptionSink* xsink, const char* operation) {
    assert(l.owns_lock());
    return qore_cond_wait_cancellable_intern(&cond, qore_std_condition_broadcast, l.mutex()->native_handle(), xsink,
        operation, nullptr, nullptr, [&cond, &l, deadline]() {
            if (!deadline) {
                cond.wait(l);
                return 0;
            }
            return cond.wait_until(l, *deadline) == std::cv_status::timeout ? 1 : 0;
        });
}

#ifdef DEBUG
std::atomic<void (*)()> qore_cond_wait_window_hook{nullptr};
std::atomic<void (*)()> qore_cond_wait_register_hook{nullptr};
#endif

void QoreThreadList::clearCancel(int tid, qore_program_id_t scope_pgm_id) {
    // the lock serializes cancel_reason handling against a concurrent cancelThread() call, which
    // would otherwise be able to replace (and deref) the string between our read and our deref
    AutoLocker al(lck);
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return;
    }
    if (!scope_pgm_id) {
        clearCancelIntern(tid);
        return;
    }
    // a clear with a sandbox scope withdraws only its own Program's request
    ThreadEntry& e = entry[tid];
    scoped_cancel_requests_t& v = e.cancel_scoped;
    for (scoped_cancel_requests_t::iterator i = v.begin(), end = v.end(); i != end; ++i) {
        if (i->pgm_id == scope_pgm_id) {
            if (i->reason) {
                i->reason->deref();
            }
            v.erase(i);
            break;
        }
    }
    if (v.empty() && !e.cancel_unscoped.load(std::memory_order_relaxed)) {
        e.cancel_requested.fetch_and(~QCR_THREAD_CANCEL, std::memory_order_release);
    }
}

bool QoreThreadList::takeCancelRequest(int tid, const ThreadData* td, cancel_scope_applies_t applies,
        QoreStringNode** reason) {
    if (reason) {
        *reason = nullptr;
    }
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return false;
    }
    AutoLocker al(lck);
    ThreadEntry& e = entry[tid];
    if (e.cancel_unscoped.load(std::memory_order_relaxed)) {
        if (reason && e.cancel_reason) {
            *reason = e.cancel_reason->stringRefSelf();
        }
        return true;
    }
    // every scoped request is evaluated, whatever the order of the requests: those that do not apply to the current
    // code are dropped, and the oldest of those that apply is selected; the order of the others is kept
    scoped_cancel_requests_t& v = e.cancel_scoped;
    scoped_cancel_requests_t::iterator keep = v.begin();
    for (scoped_cancel_requests_t::iterator i = v.begin(), end = v.end(); i != end; ++i) {
        if (applies(td, i->pgm_id)) {
            *keep++ = *i;
        } else if (i->reason) {
            i->reason->deref();
        }
    }
    v.erase(keep, v.end());
    if (!v.empty()) {
        if (reason && v.front().reason) {
            *reason = v.front().reason->stringRefSelf();
        }
        return true;
    }
    // no request is pending any more; a new one is made under the lock and sets the flag again
    assert(v.empty());
    e.cancel_requested.fetch_and(~QCR_THREAD_CANCEL, std::memory_order_release);
    return false;
}

//! Returns the scope to apply to a cancellation request issued by the current thread
/** Returns 0 for an unscoped request: the caller has no Program context (i.e. it is host code
    embedding the library), or it runs in an unrestricted Program — one with no sandbox manager
    governing it or any of its enclosing caller Programs.  An unrestricted Program can already
    terminate the process outright, so scoping its cancellation requests would protect nothing.

    Otherwise the ID of the sandboxed Program is returned, and the request is only honored if the
    target thread is executing in that Program or in a call that originated in it (see
    check_cancel_in_scope()).  This is what prevents sandboxed code from reaching threads that
    never entered it, while still allowing it to cancel threads running its own code.

    The sandboxed Program is the Program the governing sandbox manager was found on, which is not
    necessarily the current Program: when unrestricted library or module code is called from
    sandboxed code, the manager is found on an enclosing caller Program.  Scoping the request to
    the current Program in that case would widen it to every thread that has entered the (possibly
    shared) module Program, including threads that never entered the sandboxed Program.
*/
static qore_program_id_t get_cancel_scope_pgm_id() {
    qore_program_id_t pgm_id = 0;
    QoreSandboxManager* sm = find_thread_sandbox_manager_ref_intern(&pgm_id);
    if (!sm) {
        return 0;
    }
    sm->deref(nullptr);
    // the manager is owned by the Program it was found on, therefore the Program ID cannot be 0 here
    assert(pgm_id);
    return pgm_id;
}

//! Returns true if a cancellation request scoped to the given Program applies to the current thread
/** Called by the target thread itself (under thread_list.lck, from QoreThreadList::takeCancelRequest()): the
    Program-context chain consists of stack-allocated ProgramThreadCountContextHelper objects in this thread's own
    frames.  Takes no lock and does not throw.
*/
static bool cancel_scope_applies(const ThreadData* td, qore_program_id_t scope) {
    assert(scope);
    if (td) {
        // 1) the current program context
        if (td->current_pgm && td->current_pgm->getProgramId() == scope) {
            return true;
        }
        // 2) enclosing caller programs via the program-context (call) stack, innermost first; a
        // thread executing a call that originated in the requesting Program is in scope wherever
        // it currently is
        for (const ProgramThreadCountContextHelper* ch = td->current_pgm_ctx; ch; ch = ch->getOldContext()) {
            const QoreProgram* pgm = ch->getOldProgram();
            if (pgm && pgm->getProgramId() == scope) {
                return true;
            }
        }
        // 3) call program context fallback; matches qore_find_thread_sandbox_manager_ref()
        if (td->call_program_context && td->call_program_context->getProgramId() == scope) {
            return true;
        }
        // 4) a thread that inherited the requesting Program's sandbox from the code that started it runs on that
        // Program's behalf wherever it currently is
        for (const auto* frame = td->sandbox_provenance; frame; frame = frame->getPrevious()) {
            const auto& ids = frame->getContext()->program_ids;
            if (std::binary_search(ids.begin(), ids.end(), scope)) {
                return true;
            }
        }
        for (const auto* context : {td->sandbox_context, td->inherited_sandbox_context}) {
            if (context && std::binary_search(context->program_ids.begin(), context->program_ids.end(), scope)) {
                return true;
            }
        }
    }
    return false;
}

//! Evaluates the pending cancellation requests of the current thread against its Program context
/** Must be called by the target thread itself.

    An unscoped request applies wherever the thread is.  Otherwise the requests scoped to a Program are evaluated;
    those that do not apply are dropped, so that the steady-state cost of a cancellation check point remains a single
    atomic load.  A request of another requester is never affected by that.

    @param tid the current thread's TID
    @param reason if not nullptr, set to a reference to the reason of the request that applies, if any; the caller
    owns it

    @return true if a request applies to this thread, false if there was no request in scope
*/
static bool check_cancel_in_scope(int tid, QoreStringNode** reason = nullptr) {
    // an unscoped request needs no lock unless its reason is needed
    if (!reason && thread_list.hasUnscopedCancelRequest(tid)) {
        return true;
    }
    return thread_list.takeCancelRequest(tid, thread_data.get(), cancel_scope_applies, reason);
}

#ifdef DEBUG
//! the number of cancellation checks of the current thread that looked up its governing sandbox manager; see
//! q_get_cancel_sandbox_lookup_count()
static thread_local int64 cancel_sandbox_lookup_count = 0;

//! the number of walks of the current thread's cancellation scopes made by its cancellation checks; see
//! qore_cancel_scope_dbg_walk_count()
static thread_local int64 cancel_scope_walk_count = 0;

int64 qore_cancel_scope_dbg_walk_count() {
    return cancel_scope_walk_count;
}

//! the scope that the next check of the current thread that finds no requested scope requests in its clear window
static thread_local qore_cancel_scope* cancel_scope_clear_window = nullptr;
//! the number of times the current thread reached the clear window with a scope set
static thread_local int64 cancel_scope_clear_window_count = 0;

void qore_cancel_scope_dbg_set_clear_window(qore_cancel_scope* scope) {
    if (cancel_scope_clear_window) {
        cancel_scope_clear_window->deref();
    }
    cancel_scope_clear_window = scope;
}

int64 qore_cancel_scope_dbg_clear_window_count() {
    return cancel_scope_clear_window_count;
}

void qore_cancel_scope_dbg_drop_bit() {
    int tid = q_gettid();
    if (tid > 0 && tid < MAX_QORE_THREADS) {
        thread_list.getEntry(tid).cancel_requested.fetch_and(~QCR_SCOPE_CANCEL, std::memory_order_seq_cst);
    }
}
#endif

void qore_cancel_after_fork() {
    ThreadData* td = thread_data.get();
    if (!td || td->tid <= 0) {
        return;
    }
    int tid = td->tid;
    if (qore_find_requested_scope(td)) {
        thread_list.requestScopeCancel(tid, thread_list.getEntry(tid).release_count);
    }
    if (td->sandbox_budgets.findExpired()) {
        thread_list.requestSandboxLimit(tid);
    }
}

//! Checks the program-level interrupt of the governing sandbox; only called while an interrupt is requested of any
//! manager (see qore_sandbox_interrupt_count)
static bool qore_check_program_interrupt(ExceptionSink* xsink, const char* operation) {
#ifdef DEBUG
    ++cancel_sandbox_lookup_count;
#endif
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
    if (smh) {
        if (xsink) {
            if (smh->checkIOInterrupt(xsink, operation)) {
                return true;
            }
        } else if (smh->isInterruptRequested()) {
            return true;
        }
    }
    return false;
}

QoreHashNode* qore_make_thread_cancel_info(const qore_cancel_scope* scope, const QoreStringNode* reason, int tid,
        bool full, bool typed) {
    assert(hashdeclThreadCancelInfo);
    // the argument of THREAD-CANCELLED is an untyped hash (qore#8313): handlers of any exception read keys of \c arg
    // that another error has (ex: "ex.arg.status_code ?? -1"), which raise INVALID-MEMBER on a hashdecl
    ReferenceHolder<QoreHashNode> h(typed ? new QoreHashNode(hashdeclThreadCancelInfo, nullptr)
        : new QoreHashNode(autoTypeInfo), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);
    // the reason and the ID of a scope are only given to the code of the Program that created it
    QoreValue scope_id;
    if (scope) {
        if (full) {
            reason = scope->getRequestReason();
            scope_id = scope->getId();
        } else {
            reason = nullptr;
        }
    }
    // every key of ThreadCancelInfo, also in the untyped hash, so that both have the same keys
    ph->setKeyValueIntern("source", new QoreStringNode(scope ? "scope" : "thread"));
    ph->setKeyValueIntern("reason", reason ? reason->stringRefSelf() : nullptr);
    ph->setKeyValueIntern("scope_id", scope_id);
    ph->setKeyValueIntern("expired", scope ? scope->isExpired() : false);
    ph->setKeyValueIntern("tid", static_cast<int64>(tid));
    return h.release();
}

//! Returns the ID of the Program whose code the current thread runs, for cancellation scopes: the Program that compiled
//! the code that runs in another Program (qore#7202), or the current Program
static qore_program_id_t qore_cancel_scope_code_program_id(ThreadData* td) {
    if (const QoreProgram* code_pgm = qore_foreign_calling_code_program()) {
        return code_pgm->getProgramId();
    }
    return qore_current_program_id(td);
}

//! Raises THREAD-CANCELLED for an external request (\a scope nullptr) or the request of a scope
/** The reason and the ID of a scope are given only where the code of the Program that created it runs (\a full);
    any other code sees that a scope was requested, and whether by its deadline
*/
static void qore_raise_thread_cancelled(ExceptionSink* xsink, const char* operation, int tid,
        const qore_cancel_scope* scope, const QoreStringNode* reason, bool full = true) {
    ReferenceHolder<QoreHashNode> arg(scope ? scope->getArg(full, tid)
        : qore_make_thread_cancel_info(nullptr, reason, tid), nullptr);
    SimpleRefHolder<QoreStringNodeMaker> desc;
    if (!scope) {
        if (reason) {
            desc = new QoreStringNodeMaker("%s: thread %d cancelled: %s", operation, tid, reason->c_str());
        } else {
            desc = new QoreStringNodeMaker("%s: thread %d cancelled", operation, tid);
        }
    } else if (!full) {
        desc = new QoreStringNodeMaker("%s: thread %d cancelled by a cancellation scope%s", operation, tid,
            scope->isExpired() ? ": deadline exceeded" : "");
    } else {
        desc = new QoreStringNodeMaker("%s: thread %d cancelled by cancellation scope %lld", operation, tid,
            static_cast<long long>(scope->getId()));
        if (scope->isExpired()) {
            desc->sprintf(": deadline of %lld ms exceeded",
                static_cast<long long>(scope->getTimeoutMs() > 0 ? scope->getTimeoutMs() : 0));
        }
        if (const QoreStringNode* r = scope->getRequestReason()) {
            desc->sprintf(": %s", r->c_str());
        }
    }
    xsink->raiseExceptionArg("THREAD-CANCELLED", arg.release(), desc.release());
}

//! Delivers the request of the outermost requested scope of the current thread; called if @ref QCR_SCOPE_CANCEL is set
/** Unlinks the scopes released on other threads that the walk meets; if no scope is requested, the bit is a stale
    hint and is cleared (see QoreThreadList::clearScopeCancel())
*/
static bool qore_check_scope_cancel(ThreadData* td, int tid, ExceptionSink* xsink, const char* operation) {
#ifdef DEBUG
    ++cancel_scope_walk_count;
#endif
    td->sweepCancelScopes();
    const qore_cancel_scope* scope = qore_find_requested_scope(td);
    if (!scope) {
#ifdef DEBUG
        if (qore_cancel_scope* s = cancel_scope_clear_window) {
            // a request made by another thread between the walk and the clear (a test hook)
            cancel_scope_clear_window = nullptr;
            ++cancel_scope_clear_window_count;
            s->request("clear window", false);
            s->deref();
        }
#endif
        if (thread_list.clearScopeCancel(tid, td)) {
            return false;
        }
        // a request made since the walk: the bit stays set, and the request is delivered now
        scope = qore_find_requested_scope(td);
        if (!scope) {
            // released since then on another thread: delivered nothing; the bit is cleared at the next check
            return false;
        }
    }
    if (xsink) {
        qore_raise_thread_cancelled(xsink, operation, tid, scope, nullptr,
            scope->isCreatorProgram(qore_cancel_scope_code_program_id(td)));
    }
    return true;
}

#ifdef DEBUG
//! the number of cancellation checks that the current thread has made; see q_get_cancel_check_count()
static thread_local int64 cancel_check_count = 0;

int64 q_get_cancel_check_count() {
    return cancel_check_count;
}

int64 q_get_cancel_sandbox_lookup_count() {
    return cancel_sandbox_lookup_count;
}
#endif

// the check of qore_check_cancel() for the thread's data
template <bool check_sandbox>
static bool qore_check_cancel_intern(ThreadData* td, ExceptionSink* xsink, const char* operation) {
    // a cleanup critical section must be able to complete on a cancelled or interrupted thread;
    // the pending request is deliberately left untouched here, so the first cancellation point
    // after the deferral scope ends raises it with the original reason and scope
    if (td && td->cancel_defer_count) {
        return false;
    }
    // check thread-level cancellation first (cheap: one atomic load); the scope of a pending
    // request is only evaluated in the rare case that a request is actually pending
    // NOTE: when destroying objects in the static namespace this can run after the thread data has
    // been destroyed, in which case q_gettid() reports TID 0, which is never cancel-requested
    int tid = td ? td->tid : 0;
    unsigned bits = thread_list.getCancelBits(tid);
    // an expired sandbox call budget first: it cannot be cleared by the thread and ends the whole call
    if (check_sandbox && (bits & QCR_SANDBOX_LIMIT) && td) {
        // code of another tenant entered in a trusted build: it must not run (qore#6536)
        if (td->sandbox_budgets.isIsolationRefused()) {
            if (xsink) {
                td->sandbox_budgets.raiseIsolation(xsink, operation);
            }
            return true;
        }
        if (const QoreSandboxCallBudget* budget = td->sandbox_budgets.findExpired()) {
            if (xsink) {
                td->sandbox_budgets.raise(budget, xsink, operation);
            }
            return true;
        }
        // a memory limit: raised until the memory in use is below the limit again
        if (const QoreSandboxMemoryAccount* account = qore_sb_find_over_limit()) {
            if (xsink) {
                qore_sb_raise_memory_limit(account, xsink, operation);
            }
            return true;
        }
        // the thread has left the call since the bit was set (or the TID was reused): the bit is stale
        thread_list.clearSandboxLimit(tid, td->sandbox_budgets);
    }
    // the destructor of a trusted class completes on a cancelled or interrupted thread; the request is left untouched
    // and raised after the destructor returns.  A sandbox limit was checked above: it is never deferred here, so a
    // destructor running in a sandbox call cannot run unbounded (see "Destructors" in
    // design/cooperative-cancellation.md)
    if (td && td->dtor_cancel_defer_count) {
        return false;
    }
    // one test for both requests that raise THREAD-CANCELLED, so that a check with no request pending makes no more
    // tests than before cancellation scopes existed
    if (bits & (QCR_THREAD_CANCEL | QCR_SCOPE_CANCEL)) {
        if (bits & QCR_THREAD_CANCEL) {
            // the reason of the request that applies is taken with it under the lock; the reference is held while
            // formatting, as a concurrent cancelThread() call could otherwise replace and free the string
            QoreStringNode* reason_ptr = nullptr;
            bool in_scope = check_cancel_in_scope(tid, xsink ? &reason_ptr : nullptr);
            ReferenceHolder<QoreStringNode> reason(reason_ptr, nullptr);
            if (in_scope) {
                if (xsink) {
                    qore_raise_thread_cancelled(xsink, operation, tid, nullptr, *reason);
                }
                return true;
            }
        }
        if (bits & QCR_SCOPE_CANCEL) {
            // a Program interrupt is broader than the request of a scope, which only bounds the code in the scope
            if (check_sandbox && qore_sandbox_interrupt_count.load(std::memory_order_seq_cst)
                && qore_check_program_interrupt(xsink, operation)) {
                return true;
            }
            return td && qore_check_scope_cancel(td, tid, xsink, operation);
        }
    }

    // check program-level interrupt: the governing sandbox, never suppressed by a policy barrier; the governing manager
    // is looked up only while an interrupt is requested of any manager, so a check with no request pending makes no
    // lookup (see qore_sandbox_interrupt_count)
    if (!check_sandbox || !qore_sandbox_interrupt_count.load(std::memory_order_seq_cst)) {
        return false;
    }
    return qore_check_program_interrupt(xsink, operation);
}

//! the check of qore_check_cancel_impl() when a request may be pending: out of line, as its frame (the strings of the
//! exceptions that it raises) is not needed by the check that finds none
template <bool check_sandbox>
static QORE_INTERN_NOINLINE bool qore_check_cancel_pending(ThreadData* td, ExceptionSink* xsink,
        const char* operation) {
    if (!qore_check_cancel_intern<check_sandbox>(td, xsink, operation)) {
        return false;
    }
    // a cancellation or an interrupt raised in the thread is counted: see qore_get_cancel_raise_count()
    if (xsink && td) {
        ++td->cancel_raise_count;
    }
    return true;
}

template <bool check_sandbox>
static bool qore_check_cancel_impl(ThreadData* td, ExceptionSink* xsink, const char* operation) {
#ifdef DEBUG
    ++cancel_check_count;
#endif
    // no request of the thread and no interrupt requested of any manager: the check finds nothing (as
    // qore_check_cancel_intern() would, which makes the same loads first), without its frame (qore#7936)
    if (!thread_list.getCancelBits(td ? td->tid : 0)
            && (!check_sandbox || !qore_sandbox_interrupt_count.load(std::memory_order_seq_cst))) {
        return false;
    }
    return qore_check_cancel_pending<check_sandbox>(td, xsink, operation);
}

bool qore_check_cancel(ExceptionSink* xsink, const char* operation) {
    return qore_check_cancel_impl<true>(thread_data.get(), xsink, operation);
}

bool qore_check_thread_cancel(ExceptionSink& xsink, const char* operation) {
    return qore_check_cancel_impl<false>(thread_data.get(), &xsink, operation);
}

// the inline poll of native code reads the words with 32-bit atomic loads (see "Inline polls of native code" in
// design/cooperative-cancellation.md)
static_assert(sizeof(std::atomic<unsigned>) == 4 && alignof(std::atomic<unsigned>) == 4
    && std::atomic<unsigned>::is_always_lock_free, "the thread's cancellation word must be a lock-free 32-bit word");
static_assert(sizeof(std::atomic<int>) == 4 && alignof(std::atomic<int>) == 4
    && std::atomic<int>::is_always_lock_free, "the sandbox interrupt count must be a lock-free 32-bit word");

//! the word of an inline poll that has no thread's word to read: never 0, so every poll makes the full check
static const std::atomic<unsigned> qore_cancel_poll_unresolved{QCR_ALL};

extern "C" DLLEXPORT void qore_rt_check_cancel_poll(ExceptionSink* xsink, const char* operation,
        QoreCancelPollWords* words) {
    assert(words);
    // the full check first: it makes the decision of a poll that found a word set, as qore_check_cancel() made it at
    // every poll before
    ThreadData* td = thread_data.get();
    qore_check_cancel_impl<true>(td, xsink, operation);
    // the words that the following polls of the invocation read: the thread's request bits as getCancelBits() reads
    // them, and the count of requested interrupts; without thread data (when objects in the static namespace are
    // destroyed after it), or with an invalid TID, a word that is never 0, so every poll makes the full check
    const std::atomic<unsigned>* bits = td ? thread_list.getCancelWord(td->tid) : nullptr;
    words->thread_bits = bits ? bits : &qore_cancel_poll_unresolved;
    words->interrupt_count = &qore_sandbox_interrupt_count;
}

unsigned qore_get_cancel_raise_count() {
    ThreadData* td = thread_data.get();
    return td ? td->cancel_raise_count : 0;
}

bool qore_check_io_interrupt(ExceptionSink* xsink, const char* operation) {
    return qore_check_cancel(xsink, operation);
}

// documented in qore_thread_intern.h
void qore_request_current_thread_cancel(const char* reason, qore_program_id_t scope_pgm_id) {
    thread_list.cancelThread(q_gettid(), reason, scope_pgm_id);
}

int qore_cancel_thread(int tid, const char* reason) {
    return thread_list.cancelThread(tid, reason, get_cancel_scope_pgm_id());
}

void qore_clear_thread_cancel() {
    // code with a sandbox scope withdraws only the request of its own Program (see QoreThreadList::clearCancel())
    thread_list.clearCancel(q_gettid(), get_cancel_scope_pgm_id());
}

int qore_push_cancel_deferral() {
    ThreadData* td = thread_data.get();
    if (!td) {
        return -1;
    }
    ++td->cancel_defer_count;
    return 0;
}

void qore_pop_cancel_deferral() {
    ThreadData* td = thread_data.get();
    if (td) {
        // an unbalanced pop would wrap the counter and leave the thread permanently uncancellable,
        // so the underflow is refused in release builds as well
        assert(td->cancel_defer_count);
        if (td->cancel_defer_count) {
            --td->cancel_defer_count;
        }
    }
}

bool qore_is_cancel_deferred() {
    ThreadData* td = thread_data.get();
    // only a full deferral: while the destructor of a trusted class runs, a sandbox limit can still be delivered, so
    // waits must stay registered for a wakeup then
    return td && td->cancel_defer_count;
}

QoreDestructorCancelHelper::QoreDestructorCancelHelper(bool sandboxed) : td(thread_data.get()) {
    if (!td) {
        return;
    }
    if (!sandboxed) {
        ++td->dtor_cancel_defer_count;
        pushed = true;
        return;
    }
    // sandboxed code never runs under a deferral, neither one of a trusted destructor that releases the object nor
    // one in effect where the object is released (thread teardown, a cleanup critical section)
    saved_defer = td->cancel_defer_count;
    saved_dtor_defer = td->dtor_cancel_defer_count;
    td->cancel_defer_count = 0;
    td->dtor_cancel_defer_count = 0;
    suspended = true;
    // a request that a cancellation point would deliver now: the destructor is skipped; the request stays pending
    skip_dtor = qore_check_cancel(nullptr, "destructor");
}

QoreDestructorCancelHelper::~QoreDestructorCancelHelper() {
    if (pushed) {
        // an underflow would leave the thread permanently uncancellable, so it is refused in release builds as well
        assert(td->dtor_cancel_defer_count);
        if (td->dtor_cancel_defer_count) {
            --td->dtor_cancel_defer_count;
        }
    } else if (suspended) {
        // added, not assigned, as in ProgramThreadCountContextHelper::restoreDeferral(): the code run in between
        // restored the depths it changed
        assert(!td->dtor_cancel_defer_count);
        td->cancel_defer_count += saved_defer;
        td->dtor_cancel_defer_count += saved_dtor_defer;
    }
}

#ifdef HAVE_POLL
//! the remaining part of a poll timeout in milliseconds: -1 for none, 0 if the deadline has passed
static int qore_poll_remaining_ms(int timeout_ms, int64 deadline_us) {
    if (timeout_ms <= 0) {
        return timeout_ms;
    }
    int64 remaining_us = deadline_us - q_get_monotonic_us();
    if (remaining_us <= 0) {
        return 0;
    }
    int64 remaining_ms = (remaining_us + 999) / 1000;
    return remaining_ms > INT_MAX ? INT_MAX : static_cast<int>(remaining_ms);
}

int qore_cancellable_poll(struct pollfd* fds, unsigned nfds, int timeout_ms, ExceptionSink* xsink,
        const char* operation) {
    assert(xsink);
    assert(fds || !nfds);
    if (qore_check_cancel(xsink, operation)) {
        return QORE_POLL_CANCELLED;
    }

    int64 deadline_us = timeout_ms > 0 ? q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000 : 0;

#ifdef DARWIN
    // a wait on a named pipe uses select(2), since poll(2) misses its hang-up (see QorePollCompat.h); the wakeup
    // channel, a kqueue, works with both
    bool use_select = qore_poll_needs_select(fds, nfds);
#endif

    // no cancellation can be delivered while it is deferred, and a thread unknown to Qore cannot be cancelled,
    // so the wait is a plain poll(); EINTR resumes it for the rest of the timeout
    int tid = q_gettid();
    if (tid < 0 || tid >= MAX_QORE_THREADS || qore_is_cancel_deferred()) {
        while (true) {
            int remaining_ms = qore_poll_remaining_ms(timeout_ms, deadline_us);
#ifdef DARWIN
            int rc = use_select ? qore_select_poll(fds, nfds, remaining_ms) : poll(fds, nfds, remaining_ms);
#else
            int rc = poll(fds, nfds, remaining_ms);
#endif
            if (rc >= 0 || errno != EINTR) {
                return rc;
            }
            if (timeout_ms > 0 && !qore_poll_remaining_ms(timeout_ms, deadline_us)) {
                return 0;
            }
        }
    }

    // a registration made with qore_cancel_wakeup_register() is already active on this thread: the channel is
    // registered for the whole of it, so this wait neither registers nor unregisters it, and drains it only to
    // continue after a wakeup that delivers nothing (see qore_cancel_wakeup_check())
    ThreadEntry& te = thread_list.getEntry(tid);
    bool nested = te.wake_reg_depth > 0;
    int wake_fd = nested ? te.wake_fd : thread_list.getCancelWakeupFd(tid);
    if (wake_fd < 0) {
        xsink->raiseErrnoException("THREAD-ERROR", errno, "%s: cannot create the cancellation wakeup channel for "
            "thread %d", operation, tid);
        return QORE_POLL_CANCELLED;
    }

    // the caller's descriptors and the wakeup channel, which is always the last entry
    pollfd local_pfds[4];
    std::vector<pollfd> heap_pfds;
    pollfd* pfds = local_pfds;
    if (nfds + 1 > sizeof local_pfds / sizeof local_pfds[0]) {
        try {
            heap_pfds.resize(nfds + 1);
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return QORE_POLL_CANCELLED;
        }
        pfds = heap_pfds.data();
    }

    while (true) {
        for (unsigned i = 0; i < nfds; ++i) {
            pfds[i] = fds[i];
            pfds[i].revents = 0;
        }
        pfds[nfds].fd = wake_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;

        // register, then check: either this check sees a request delivered before the registration, or the
        // canceller sees the registration and signals the channel (seq_cst on both sides)
        if (!nested) {
            thread_list.setCurrentWaitingFd(tid, wake_fd, qore_cancel_limits_only());
        }
        int rc = 0;
        int poll_errno = 0;
        bool cancelled = qore_check_cancel(xsink, operation);
        if (!cancelled) {
            int remaining_ms = qore_poll_remaining_ms(timeout_ms, deadline_us);
#ifdef DARWIN
            rc = use_select ? qore_select_poll(pfds, nfds + 1, remaining_ms) : poll(pfds, nfds + 1, remaining_ms);
#else
            rc = poll(pfds, nfds + 1, remaining_ms);
#endif
            poll_errno = errno;
        }
        if (!nested) {
            // once this returns, nothing can signal the channel any more, so draining it leaves it empty for the
            // next wait, whether or not it was signalled
            thread_list.clearCurrentWaitingFd(tid);
            qore_cancel_wakeup_drain(wake_fd);
        } else if (rc > 0 && pfds[nfds].revents) {
            // drain before the check below: a request made after the drain signals the channel again
            qore_cancel_wakeup_drain(wake_fd);
        }

        if (cancelled || qore_check_cancel(xsink, operation)) {
            return QORE_POLL_CANCELLED;
        }
        if (rc < 0) {
            if (poll_errno == EINTR) {
                if (timeout_ms > 0 && !qore_poll_remaining_ms(timeout_ms, deadline_us)) {
                    return 0;
                }
                continue;
            }
            errno = poll_errno;
            return -1;
        }

        int ready = rc;
        if (rc && pfds[nfds].revents) {
            --ready;
        }
        if (ready || !rc) {
            for (unsigned i = 0; i < nfds; ++i) {
                fds[i].revents = pfds[i].revents;
            }
            return ready;
        }
        // woken with no request to deliver (a request out of this thread's scope, which has now been dropped, or
        // a cleared program interrupt): wait again for the rest of the timeout
        if (!timeout_ms || (timeout_ms > 0 && !qore_poll_remaining_ms(timeout_ms, deadline_us))) {
            for (unsigned i = 0; i < nfds; ++i) {
                fds[i].revents = 0;
            }
            return 0;
        }
    }
}

int qore_cancel_wakeup_register(ExceptionSink* xsink, const char* operation) {
    assert(xsink);
    if (qore_check_cancel(xsink, operation)) {
        return -1;
    }
    int tid = q_gettid();
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        // a thread unknown to Qore cannot be cancelled
        return QORE_CANCEL_WAKEUP_NONE;
    }
    ThreadEntry& te = thread_list.getEntry(tid);
    if (te.wake_reg_depth) {
        // nested: the outer registration is in effect
        ++te.wake_reg_depth;
        return te.wake_fd;
    }
    int wake_fd = thread_list.getCancelWakeupFd(tid);
    if (wake_fd < 0) {
        xsink->raiseErrnoException("THREAD-ERROR", errno, "%s: cannot create the cancellation wakeup channel for "
            "thread %d", operation, tid);
        return -1;
    }
    // register, then check: either the check sees a request made before the registration, or the canceller sees the
    // registration and signals the channel
    thread_list.setCurrentWaitingFd(tid, wake_fd, qore_cancel_limits_only());
    if (qore_check_cancel(xsink, operation)) {
        thread_list.clearCurrentWaitingFd(tid);
        qore_cancel_wakeup_drain(wake_fd);
        return -1;
    }
    te.wake_reg_depth = 1;
    return wake_fd;
}

int qore_cancel_wakeup_check(ExceptionSink* xsink, const char* operation) {
    assert(xsink);
    int tid = q_gettid();
    if (tid >= 0 && tid < MAX_QORE_THREADS) {
        ThreadEntry& te = thread_list.getEntry(tid);
        assert(te.wake_reg_depth > 0);
        if (te.wake_reg_depth > 0) {
            // the requester stores the request before it signals the channel: a signal drained here is followed by
            // the check below, and one made after the drain makes the descriptor readable again
            qore_cancel_wakeup_drain(te.wake_fd);
        }
    }
    return qore_check_cancel(xsink, operation) ? -1 : 0;
}

void qore_cancel_wakeup_unregister() {
    int tid = q_gettid();
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return;
    }
    ThreadEntry& te = thread_list.getEntry(tid);
    assert(te.wake_reg_depth > 0);
    if (te.wake_reg_depth <= 0 || --te.wake_reg_depth) {
        return;
    }
    // nothing can signal the channel after this, so draining it leaves it empty for the next wait
    thread_list.clearCurrentWaitingFd(tid);
    qore_cancel_wakeup_drain(te.wake_fd);
}
#else
int qore_cancellable_poll(struct pollfd* fds, unsigned nfds, int timeout_ms, ExceptionSink* xsink,
        const char* operation) {
    (void)fds;
    (void)nfds;
    (void)timeout_ms;
    if (qore_check_cancel(xsink, operation)) {
        return QORE_POLL_CANCELLED;
    }
    errno = ENOSYS;
    return -1;
}

int qore_cancel_wakeup_register(ExceptionSink* xsink, const char* operation) {
    return qore_check_cancel(xsink, operation) ? -1 : QORE_CANCEL_WAKEUP_NONE;
}

int qore_cancel_wakeup_check(ExceptionSink* xsink, const char* operation) {
    return qore_check_cancel(xsink, operation) ? -1 : 0;
}

void qore_cancel_wakeup_unregister() {
}
#endif

int qore_cancellable_sleep(int64 usecs, ExceptionSink* xsink, const char* operation) {
    assert(xsink);
    if (qore_check_cancel(xsink, operation)) {
        return -1;
    }
    if (usecs <= 0) {
        return 0;
    }
    // a quiescent wait: no type read through a derived type is held across it (issue #6419)
    QoreTypeQuiescentWaitHelper qwh;
    // no cancellation can be delivered while it is deferred
    if (qore_is_cancel_deferred()) {
        return qore_usleep(usecs);
    }

    // the whole milliseconds are slept in a condition wait, which cancellation interrupts at once (see
    // QoreCondition::waitWithInterrupt()); a remainder of less than a millisecond is slept as it is
    int64 deadline_us = q_get_monotonic_us() + usecs;
    QoreThreadLock lck;
    QoreCondition cond;
    AutoLocker al(lck);
    while (true) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return 0;
        }
        if (remaining_us < 1000) {
            return qore_usleep(remaining_us);
        }
        // the exception is raised here so that it names the operation
        if (cond.waitWithInterrupt(&lck, remaining_us / 1000) == QORE_COND_RESULT_INTERRUPTED
            && qore_check_cancel(xsink, operation)) {
            return -1;
        }
    }
}

bool qore_is_thread_cancel_requested() {
    int tid = q_gettid();
    // an external request or the request of an active cancellation scope: a sandbox limit is reported by the
    // exception that qore_check_cancel() raises
    unsigned bits = thread_list.getCancelBits(tid);
    if ((bits & QCR_THREAD_CANCEL) && check_cancel_in_scope(tid)) {
        return true;
    }
    if (bits & QCR_SCOPE_CANCEL) {
        ThreadData* td = thread_data.get();
        return td && qore_find_requested_scope(td);
    }
    return false;
}

QoreHashNode* qore_thread_cancel_info() {
    int tid = q_gettid();
    unsigned bits = thread_list.getCancelBits(tid);
    if (bits & QCR_THREAD_CANCEL) {
        QoreStringNode* reason_ptr = nullptr;
        bool in_scope = check_cancel_in_scope(tid, &reason_ptr);
        ReferenceHolder<QoreStringNode> reason(reason_ptr, nullptr);
        if (in_scope) {
            return qore_make_thread_cancel_info(nullptr, *reason, tid, true, true);
        }
    }
    if (bits & QCR_SCOPE_CANCEL) {
        ThreadData* td = thread_data.get();
        if (td) {
            if (const qore_cancel_scope* scope = qore_find_requested_scope(td)) {
                return qore_make_thread_cancel_info(scope, nullptr, tid,
                    scope->isCreatorProgram(qore_cancel_scope_code_program_id(td)), true);
            }
        }
    }
    return nullptr;
}

//! the next ID of a cancellation scope
static std::atomic<int64> qore_cancel_scope_next_id{1};

qore_cancel_scope::qore_cancel_scope(int tid, uint64_t serial, int64 timeout_ms, QoreStringNode* reason)
        : id(qore_cancel_scope_next_id.fetch_add(1, std::memory_order_relaxed)), tid(tid), serial(serial),
        timeout_ms(timeout_ms), reason(reason) {
    if (timeout_ms > 0) {
        deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
        int us;
        int64 secs = q_epoch_us(us);
        wall_deadline_us = secs * 1000000 + us + timeout_ms * 1000;
    }
    // the memory of the scope is charged to the sandbox call that creates it, if it has a memory limit
    sb.sync(sizeof(*this) + (reason ? reason->size() : 0));
}

qore_cancel_scope::~qore_cancel_scope() {
    assert(!linked);
    if (timeout_ms > 0) {
        // the watchdog acts only on scopes that it could reference, so after this nothing refers to the scope
        qore_watchdog.unschedule(this);
    }
    if (req_reason) {
        req_reason->deref();
    }
    if (reason) {
        reason->deref();
    }
    for (std::atomic<QoreHashNode*>* a : {&arg_full, &arg_redacted}) {
        if (QoreHashNode* h = a->load(std::memory_order_acquire)) {
            h->deref(nullptr);
        }
    }
    sb.release();
}

QoreHashNode* qore_cancel_scope::getArg(bool full, int t) const {
    std::atomic<QoreHashNode*>& a = full ? arg_full : arg_redacted;
    QoreHashNode* h = a.load(std::memory_order_acquire);
    if (!h) {
        // only the owner creates it; a reader on another thread sees it once it is stored
        h = qore_make_thread_cancel_info(this, nullptr, t, full);
        a.store(h, std::memory_order_release);
    }
    return h->hashRefSelf();
}

bool qore_cancel_scope::tryRef() {
    int count = refs.load(std::memory_order_relaxed);
    while (count > 0) {
        if (refs.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void qore_cancel_scope::deref() {
    if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        delete this;
    }
}

bool qore_cancel_scope::isOwner() const {
    return q_gettid() == tid && thread_list.getEntry(tid).release_count == serial;
}

bool qore_cancel_scope::win(QoreStringNode* r, bool exp) {
    uint8_t expected = ACTIVE;
    if (!state.compare_exchange_strong(expected, REQUESTING, std::memory_order_acq_rel)) {
        if (r) {
            r->deref();
        }
        return false;
    }
    // only the winner gets here: the reason is set once, before the state that publishes it
    req_reason = r ? r : (reason ? reason->stringRefSelf() : nullptr);
    expired.store(exp, std::memory_order_release);
    requested.store(true, std::memory_order_release);
    expected = REQUESTING;
    // fails only if the scope has been released meanwhile, which then delivers nothing
    state.compare_exchange_strong(expected, REQUESTED, std::memory_order_acq_rel);
    return true;
}

void qore_cancel_scope::publish() {
    // the state is REQUESTED before the bit is set under the thread list lock (see QoreThreadList::clearScopeCancel())
    if (getState() == REQUESTED) {
        thread_list.requestScopeCancel(tid, serial);
    }
}

bool qore_cancel_scope::request(const char* r, bool exp) {
    if (getState() != ACTIVE) {
        return false;
    }
    // allocated before anything is changed
    QoreStringNode* rs = r ? new QoreStringNode(r) : nullptr;
    if (!win(rs, exp)) {
        return false;
    }
    if (timeout_ms > 0) {
        // the deadline has nothing more to do
        qore_watchdog.unschedule(this);
    }
    publish();
    return true;
}

void qore_cancel_scope::release() {
    uint8_t old = state.exchange(RELEASED, std::memory_order_acq_rel);
    if (old != RELEASED && timeout_ms > 0) {
        qore_watchdog.unschedule(this);
    }
    // the owner unlinks it at once; on another thread it stays linked until the owner's next walk or its end
    // linked is only read by the owner: isOwner() is false at once on any other thread (another TID), which never
    // reads it, as the owner writes it without a lock
    if (isOwner() && linked) {
        ThreadData* td = thread_data.get();
        assert(td);
        td->unlinkCancelScope(this);
        // the list's reference; the caller holds another one
        deref();
    }
}

int qore_cancel_scope::schedule() {
    assert(timeout_ms > 0);
    AutoLocker al(qore_watchdog.lck);
    if (qore_watchdog.ensureStartedLocked()) {
        // errno is set
        return -1;
    }
    if (qore_watchdog.scheduleLocked(this, deadline_us)) {
        // the event map could not grow
        errno = ENOMEM;
        return -1;
    }
    return 0;
}

int64 qore_cancel_scope::onEvent(int64 now) {
    // never throws: the request needs no allocation
    fire_pending = win(nullptr, true);
    return 0;
}

void qore_cancel_scope::fireEvent() {
    if (fire_pending) {
        fire_pending = false;
        publish();
    }
}

#ifdef DEBUG
bool qore_cancel_scope::dbgFire() {
    {
        AutoLocker al(qore_watchdog.lck);
        if (!isScheduled()) {
            return false;
        }
        qore_watchdog.unscheduleLocked(this);
    }
    if (!win(nullptr, true)) {
        return false;
    }
    publish();
    return true;
}
#endif

qore_cancel_scope* qore_cancel_scope_enter(int64 timeout_ms, const char* reason, ExceptionSink* xsink) {
    assert(xsink);
    ThreadData* td = thread_data.get();
    if (!td || td->tid <= 0) {
        xsink->raiseException("CANCELLATION-SCOPE-ERROR", "a cancellation scope can only be created in a thread "
            "registered with Qore");
        return nullptr;
    }
    // the scopes released by other threads do not count
    td->sweepCancelScopes();
    if (td->cancel_scope_count >= QORE_CANCEL_SCOPE_MAX_PER_THREAD) {
        xsink->raiseException("CANCELLATION-SCOPE-ERROR", "thread %d already has %u active cancellation scopes, the "
            "most a thread can have", td->tid, QORE_CANCEL_SCOPE_MAX_PER_THREAD);
        return nullptr;
    }
    size_t size = sizeof(qore_cancel_scope) + (reason ? strlen(reason) + sizeof(QoreStringNode) : 0);
    if (qore_sb_check_alloc(size, xsink, "CancellationScope")) {
        return nullptr;
    }
    qore_cancel_scope* scope;
    try {
        SimpleRefHolder<QoreStringNode> r(reason ? new QoreStringNode(reason) : nullptr);
        scope = new qore_cancel_scope(td->tid, thread_list.getEntry(td->tid).release_count, timeout_ms,
            r.release());
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return nullptr;
    }
    if (timeout_ms > 0 && scope->schedule()) {
        xsink->raiseErrnoException("CANCELLATION-SCOPE-ERROR", errno, "cannot schedule the deadline of the "
            "cancellation scope with the watchdog thread");
        scope->deref();
        return nullptr;
    }
    // the reason and the ID of the scope are given to the code of this Program only
    scope->setCreatorProgramId(qore_cancel_scope_code_program_id(td));
    // the list's reference
    scope->ref();
    td->linkCancelScope(scope);
    if (!timeout_ms) {
        // requested at once
        scope->request(nullptr, true);
    }
    return scope;
}

void qore_cancel_scope_leave(qore_cancel_scope* scope) {
    if (scope) {
        scope->release();
        scope->deref();
    }
}

bool qore_cancel_scope_cancel(qore_cancel_scope* scope, const char* reason) {
    if (!scope) {
        return false;
    }
    try {
        return scope->request(reason, false);
    } catch (std::bad_alloc&) {
        return false;
    }
}

void qore_cancel_scope_ref(qore_cancel_scope* scope) {
    if (scope) {
        scope->ref();
    }
}

void qore_cancel_scope_deref(qore_cancel_scope* scope) {
    if (scope) {
        scope->deref();
    }
}

bool qore_cancel_scope_is_requested(const qore_cancel_scope* scope) {
    return scope && scope->isRequested();
}

int64 qore_cancel_scope_get_id(const qore_cancel_scope* scope) {
    return scope ? scope->getId() : 0;
}

bool qore_cancel_scope_exception_is_own(const qore_cancel_scope* scope, const QoreValue err, const QoreValue arg) {
    // the error can be an inline short string, which has no QoreStringNode
    QoreStringDataHelper err_str(err);
    if (!err_str || strcmp(err_str.c_str(), "THREAD-CANCELLED")) {
        return false;
    }
    if (arg.getType() != NT_HASH) {
        return false;
    }
    // the argument of the scope's own exceptions, not a hash that names the scope
    return scope->isOwnArg(arg.get<const QoreHashNode>());
}

bool qore_cancel_scope_owns_exception(const qore_cancel_scope* scope, const ExceptionSink& xsink) {
    if (!scope || !xsink) {
        return false;
    }
    // the accessors only read the top exception
    ExceptionSink& x = const_cast<ExceptionSink&>(xsink);
    return qore_cancel_scope_exception_is_own(scope, x.getExceptionErr(), x.getExceptionArg());
}
