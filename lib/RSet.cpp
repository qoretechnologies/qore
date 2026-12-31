/* -*- indent-tabs-mode: nil -*- */
/*
    RSet.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/lvalue_ref.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreAllocFailure.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <condition_variable>

// ---------------------------------------------------------------------------------------------------------------
// Runtime scan accounting and scan waits; see design/dgc.md "Diagnosing scan contention"
// ---------------------------------------------------------------------------------------------------------------

#ifdef DEBUG
//! a Counter decremented when the next scan starts waiting for another thread; see q_set_scan_wait_notify()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> scan_wait_notify_lock_storage;
static QoreThreadLock& scan_wait_notify_lock = scan_wait_notify_lock_storage.value;
static Counter* scan_wait_notify = nullptr;
static QoreNeverDestroyed<QoreForkThreadLock> scan_wait_notify_fork_handler(scan_wait_notify_lock, QFLR_LEAF,
    "scan_wait_notify");

void q_set_scan_wait_notify(Counter* c) {
    Counter* old;
    {
        AutoLocker al(scan_wait_notify_lock);
        old = scan_wait_notify;
        scan_wait_notify = c;
        if (c) {
            c->ref();
        }
    }
    if (old) {
        old->deref();
    }
}

//! decrements and releases the Counter set with q_set_scan_wait_notify(), if any
static void notify_scan_wait() {
    Counter* c;
    {
        AutoLocker al(scan_wait_notify_lock);
        c = scan_wait_notify;
        scan_wait_notify = nullptr;
    }
    if (c) {
        ExceptionSink xsink;
        c->dec(&xsink);
        c->deref();
    }
}
#endif

namespace {
//! one row of the accounting table: a scan root name and its counters
/** Every member has a constant initializer, so the table is initialized before any code runs and needs no
    destruction: it can be read from the exit handler whatever has been torn down by then.
*/
struct ScanAcctSlot {
    std::atomic<const char*> name{nullptr};
    std::atomic<uint64_t> scans{0};
    std::atomic<uint64_t> deferred{0};
    std::atomic<uint64_t> already{0};
    std::atomic<uint64_t> restarts{0};
    std::atomic<uint64_t> exclusive{0};
    std::atomic<uint64_t> nodes{0};
    std::atomic<uint64_t> unsealed{0};
    std::atomic<uint64_t> total_ns{0};
    std::atomic<uint64_t> wait_ns{0};
    std::atomic<uint64_t> max_ns{0};
};

//! the number of rows; the last one collects every root that does not fit in the others
constexpr unsigned ScanAcctSlots = 1024;
ScanAcctSlot scan_acct_slots[ScanAcctSlots];
constexpr const char* ScanAcctOverflow = "<other>";

uint64_t scan_acct_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

//! returns the row for a root name, claiming a free one without a lock the first time the name is seen
ScanAcctSlot& scan_acct_slot(const char* name) {
    if (!name) {
        name = "<unknown>";
    }
    // FNV-1a
    uint64_t h = 1469598103934665603ull;
    for (const char* p = name; *p; ++p) {
        h ^= static_cast<unsigned char>(*p);
        h *= 1099511628211ull;
    }
    constexpr unsigned probe_slots = ScanAcctSlots - 1;
    for (unsigned i = 0; i < probe_slots; ++i) {
        ScanAcctSlot& slot = scan_acct_slots[(h + i) % probe_slots];
        const char* n = slot.name.load(std::memory_order_acquire);
        if (!n) {
            // names are copied, because a class name is freed with its Program, and never freed: the table lives
            // as long as the process and holds at most one copy of each distinct name
            char* copy = strdup(name);
            if (!copy) {
                break;
            }
            if (slot.name.compare_exchange_strong(n, copy, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return slot;
            }
            // another thread claimed the row first; n is now its name
            free(copy);
        }
        if (!strcmp(n, name)) {
            return slot;
        }
    }
    ScanAcctSlot& overflow = scan_acct_slots[ScanAcctSlots - 1];
    const char* n = nullptr;
    overflow.name.compare_exchange_strong(n, ScanAcctOverflow, std::memory_order_acq_rel, std::memory_order_acquire);
    return overflow;
}

//! returns the path of the accounting file, with the process id appended, or an empty string if not enabled
std::string scan_acct_path() {
    QoreEnvironmentValue spec_holder("QORE_SCAN_STATS");
    const char* spec = spec_holder.c_str();
    if (!spec || !*spec) {
        return std::string();
    }
    // every process that inherits the environment writes its own file
    return std::string(spec) + "." + std::to_string(static_cast<long>(getpid()));
}

void scan_acct_dump() {
    std::string path = scan_acct_path();
    FILE* f = qore_fopen_internal(path.c_str(), "w");
    if (!f) {
        return;
    }
    fprintf(f, "%-52s %10s %10s %10s %9s %9s %12s %14s %12s %10s %12s\n", "scan_root", "scans", "deferred",
        "already", "restarts", "exclusive", "nodes", "total_ms", "wait_ms", "max_us", "unsealed");
    for (const QoreScanAccountingRecord& r : qore_scan_accounting_snapshot()) {
        fprintf(f, "%-52s %10llu %10llu %10llu %9llu %9llu %12llu %14.1f %12.1f %10.1f %12llu\n", r.root.c_str(),
            static_cast<unsigned long long>(r.scans), static_cast<unsigned long long>(r.deferred),
            static_cast<unsigned long long>(r.already), static_cast<unsigned long long>(r.restarts),
            static_cast<unsigned long long>(r.exclusive), static_cast<unsigned long long>(r.nodes),
            r.total_ns / 1e6, r.wait_ns / 1e6, r.max_ns / 1e3, static_cast<unsigned long long>(r.unsealed));
    }
    fclose(f);
}

//! true if QORE_SCAN_STATS was set at startup; the exit handler writes the table then
const bool scan_acct_on = [] {
    if (scan_acct_path().empty()) {
        return false;
    }
    atexit(scan_acct_dump);
    return true;
}();

//! the kinds of outcome of a scan started at an object
enum class ScanOutcome {
    Scanned,
    Deferred,
    Already,
    //! collided with a lock held by a thread that does not exist in a child of fork(); see RSetHelper::failed()
    Failed,
};

//! accounts one scan when accounting is enabled; the counters are written once, when the scan ends
class ScanAcctHelper {
public:
    ScanAcctHelper(bool& acct, const uint64_t& nodes, const uint64_t& unsealed, const RObject& obj) : nodes(nodes),
            unsealed(unsealed) {
        if (!scan_acct_on) {
            return;
        }
        on = true;
        acct = true;
        // the name of an object's class or of a closure-bound variable outlives the scan
        name = obj.getName();
        start = scan_acct_now_ns();
    }

    ~ScanAcctHelper() {
        if (!on) {
            return;
        }
        uint64_t elapsed = scan_acct_now_ns() - start;
        ScanAcctSlot& slot = scan_acct_slot(name);
        switch (outcome) {
            // a failed scan ran a pass, which is counted with its restart
            case ScanOutcome::Scanned:
            case ScanOutcome::Failed: slot.scans.fetch_add(1, std::memory_order_relaxed); break;
            case ScanOutcome::Deferred: slot.deferred.fetch_add(1, std::memory_order_relaxed); break;
            case ScanOutcome::Already: slot.already.fetch_add(1, std::memory_order_relaxed); break;
        }
        slot.restarts.fetch_add(restarts, std::memory_order_relaxed);
        slot.exclusive.fetch_add(exclusive, std::memory_order_relaxed);
        slot.nodes.fetch_add(nodes, std::memory_order_relaxed);
        slot.unsealed.fetch_add(unsealed, std::memory_order_relaxed);
        slot.total_ns.fetch_add(elapsed, std::memory_order_relaxed);
        slot.wait_ns.fetch_add(wait_ns, std::memory_order_relaxed);
        uint64_t max = slot.max_ns.load(std::memory_order_relaxed);
        while (elapsed > max && !slot.max_ns.compare_exchange_weak(max, elapsed, std::memory_order_relaxed)) {
        }
    }

    void setOutcome(ScanOutcome o) {
        outcome = o;
    }

    void restarted() {
        ++restarts;
    }

    void restartedExclusive() {
        ++exclusive;
    }

    bool enabled() const {
        return on;
    }

    void addWait(uint64_t ns) {
        wait_ns += ns;
    }

private:
    const uint64_t& nodes;
    //! set when the scan commits; see RSetHelper::acct_unsealed
    const uint64_t& unsealed;
    const char* name = nullptr;
    uint64_t start = 0;
    uint64_t wait_ns = 0;
    uint64_t restarts = 0;
    uint64_t exclusive = 0;
    ScanOutcome outcome = ScanOutcome::Scanned;
    bool on = false;
};

//! The fork handler of a leaf lock of the collector that also drops what the collector records for the threads that
//! do not exist in a child process created with fork(); see design/fork-handlers.md, "What the child repairs"
/** The lock is acquired before fork(), and the state that the fixup repairs is changed under it or only by the thread
    it belongs to, so the state is consistent in the child.  The fixup runs after the lock and its conditions have been
    made usable again, while only the forking thread runs; like every fork handler, it must not throw, allocate memory
    or take another registered lock.
*/
class CollectorForkStdMutex : public QoreForkStdMutex {
public:
    //! the fixup, called with the TID of the forking thread (-1 for a thread without Qore thread data)
    typedef void (*fixup_t)(int fork_tid) noexcept;

    CollectorForkStdMutex(std::mutex& m, const char* name, std::initializer_list<std::condition_variable*> conds,
            fixup_t fixup) : QoreForkStdMutex(m, QFLR_LEAF, name, QFLM_ACQUIRE, conds), fixup(fixup) {
    }

    void child() noexcept override {
        QoreForkStdMutex::child();
        fixup(qore_fork_get_tid());
    }

private:
    fixup_t fixup;
};

// the fixups of the collector's per-thread state in a child process created with fork(); see below
void scan_waits_fork_child(int fork_tid) noexcept;
void scan_slots_fork_child(int fork_tid) noexcept;
void hazard_slots_fork_child(int fork_tid) noexcept;

//! the threads waiting in a scan, by thread id
/** Written only on the path where a scan already blocks waiting for another thread, so a plain mutex costs nothing
    that matters; it is a leaf lock.
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> scan_wait_lock_storage;
std::mutex& scan_wait_lock = scan_wait_lock_storage.value;
std::map<int, QoreScanWaitRecord>* scan_waits = nullptr;
// the scan bookkeeping can be used in a child process created with fork() (see QoreForkHandlers.h), where it no longer
// lists the threads that do not exist
CollectorForkStdMutex scan_wait_fork_handler(scan_wait_lock, "scan_waits", {}, scan_waits_fork_child);

//! Drops the records of the threads that do not exist in a child process created with fork()
/** Their waits do not go on in the child, where a thread that gets the TID of one of them would be listed as waiting
    until it made a scan wait of its own.  The forking thread does not wait in a scan, so it has no record.
*/
void scan_waits_fork_child(int fork_tid) noexcept {
    if (!scan_waits) {
        return;
    }
    // erasing frees the nodes, which a child handler may do (the thread list frees the entries of the other threads)
    for (auto i = scan_waits->begin(); i != scan_waits->end();) {
        if (i->first == fork_tid) {
            ++i;
        } else {
            i = scan_waits->erase(i);
        }
    }
}

//! registers the current thread as waiting in a scan while it exists
class ScanWaitHelper {
public:
    ScanWaitHelper(const RObject& root, const std::string& wait_on, int owner_tid, bool scan_wait, uint64_t restarts,
            uint64_t nodes) : tid(q_gettid()) {
        QoreScanWaitRecord rec{tid, root.getName() ? root.getName() : "<unknown>", wait_on, owner_tid,
            q_clock_getmicros_monotonic(), scan_wait, restarts, nodes};
        {
            std::lock_guard<std::mutex> lg(scan_wait_lock);
            if (!scan_waits) {
                // never freed, so that a dump at any point of process teardown finds it
                scan_waits = new std::map<int, QoreScanWaitRecord>;
            }
            (*scan_waits)[tid] = std::move(rec);
        }
#ifdef DEBUG
        // outside the registry lock, so that a test woken by this can read the registry at once
        notify_scan_wait();
#endif
    }

    ~ScanWaitHelper() {
        std::lock_guard<std::mutex> lg(scan_wait_lock);
        scan_waits->erase(tid);
    }

private:
    int tid;
};

//! The scan a thread is running, and what it waits for; see design/dgc.md, "A scan waits for the scan it collided
//! with to complete"
/** A scan that cannot take an rsection that another scan holds waits until that scan completes, not until it
    releases the rsection: a scan releases every rsection it holds at each rollback too, and a scan woken by that
    restarts beside the scan it collided with, so that scans of one graph from different roots that keep colliding
    never complete.

    Only the slot's thread writes scan and release_waiting; wait_tid and wait_scan are written and read under the
    lock of scan_done_wait().  Zero-initialized static storage, like the hazard slots: a page is only touched once a
    TID it holds a slot for has scanned.
*/
struct ScanSlot {
    //! the scan the thread is running (RSetHelper::scan_id), or 0
    std::atomic<uint64_t> scan{0};
    //! true while the scan waits for an rsection to be released by something other than a scan
    /** That holder can be waiting in turn for a thread that waits for this scan to complete - a thread that held a
        write lock or an rsection before its own scan started - so the scans waiting for this one stop waiting and
        start over, exactly as when every wait was for a release.
    */
    std::atomic<bool> release_waiting{false};
    //! the number of threads waiting for the slot's scan to complete or to start waiting for a release
    std::atomic<unsigned> waiters{0};
    //! the thread whose scan this thread's scan waits for, when it waits for one to complete
    int wait_tid = -1;
    //! the scan it waits for, or 0
    uint64_t wait_scan = 0;
};

ScanSlot scan_slots[MAX_QORE_THREADS];

//! the sequence number of the last scan started; a scan's number is never reused
std::atomic<uint64_t> scan_id_seq{0};

//! the lock and condition of the threads waiting for scans to complete; only taken when a thread waits
/** The fork handler makes them usable in a child process created with fork() (see QoreForkHandlers.h): a child would
    otherwise inherit the lock held by a thread that does not exist in it, or the condition with the waiters of such
    threads, which a broadcast waits for forever (glibc).  The child handler also resets the scan slots of the threads
    that do not exist in the child (scan_slots_fork_child()).
*/
struct ScanDoneWait {
    std::mutex lock;
    std::condition_variable cond;
#ifdef DEBUG
    //! the threads in q_dbg_wait_scan_done_waiters(), which a thread that starts waiting wakes
    unsigned dbg_watchers = 0;
#endif
    CollectorForkStdMutex fork_handler{lock, "scan_done_wait", {&cond}, scan_slots_fork_child};
};

// Constructed and registered before threads start, without a function-local static initialization guard that a
// forked child could inherit from another thread; never destroyed, as scans run during process exit
ScanDoneWait* const scan_done_wait_state = new ScanDoneWait;

//! Returns the process-lifetime lock and condition, both reinitialized by the fork handler in a child
ScanDoneWait& scan_done_wait() {
    return *scan_done_wait_state;
}

//! Returns the slot of a thread, or nullptr for a TID that has none
/** TID 0 is never assigned to a thread: q_gettid() returns it for every thread whose thread data has been destroyed,
    so it has no slot, as more than one thread can use it at once.
*/
ScanSlot* get_scan_slot(int tid) {
    return tid > 0 && tid < MAX_QORE_THREADS ? &scan_slots[tid] : nullptr;
}

//! Wakes the threads waiting for the slot's scan, if any, after it has completed or started waiting for a release
/** The state was stored before this, sequentially consistent, and a waiter announces itself in waiters before it
    reads the state, so either the waiter sees the state or this sees the waiter.
*/
void scan_slot_changed(ScanSlot& slot) {
    if (slot.waiters.load(std::memory_order_seq_cst)) {
        ScanDoneWait& w = scan_done_wait();
        std::lock_guard<std::mutex> l(w.lock);
        w.cond.notify_all();
    }
}

//! Marks the thread's scan as running while it exists, and as complete when it is destroyed or done() is called
class ScanRunHelper {
public:
    ScanRunHelper(uint64_t id) : slot(get_scan_slot(q_gettid())) {
        if (slot) {
            // a scan started while another is running in the same thread restores it when it completes
            prev = slot->scan.load(std::memory_order_relaxed);
            slot->scan.store(id, std::memory_order_seq_cst);
        }
    }

    ~ScanRunHelper() {
        done();
    }

    //! Marks the scan as complete, and wakes the threads waiting for it
    void done() {
        if (!slot) {
            return;
        }
        assert(!slot->release_waiting.load(std::memory_order_relaxed));
        slot->scan.store(prev, std::memory_order_seq_cst);
        scan_slot_changed(*slot);
        slot = nullptr;
    }

private:
    ScanSlot* slot;
    uint64_t prev = 0;
};

//! Marks the thread's scan as waiting for a release while it exists, which ends the waits of the scans waiting for it
class ScanReleaseWaitHelper {
public:
    ScanReleaseWaitHelper() : slot(get_scan_slot(q_gettid())) {
        if (slot) {
            slot->release_waiting.store(true, std::memory_order_seq_cst);
            scan_slot_changed(*slot);
        }
    }

    ~ScanReleaseWaitHelper() {
        if (slot) {
            slot->release_waiting.store(false, std::memory_order_seq_cst);
        }
    }

private:
    ScanSlot* slot;
};

//! Waits for another thread's scan to complete or to start waiting for a release
/** @param owner_tid the thread running the scan
    @param owner_scan the scan
    @param id the waiting scan

    @return false if the wait would close a cycle of scans waiting for each other, which can happen when scans collide
    with each other at once, before either has rolled back; the scan then starts over at once instead, as every other
    scan of the cycle waits and holds nothing.  True once the scan waited for has completed or started waiting for a
    release.

    Deadlock-free: a scan that waits holds no rsection, so no scan collides with it; every wait is registered under
    the lock of scan_done_wait(), and one that would close a cycle is not made, so the waits form chains, each of
    which ends in a running scan or in one waiting for a release, which ends the waits of the scans waiting for it.
*/
bool wait_scan_complete(int owner_tid, uint64_t owner_scan, uint64_t id) {
    ScanSlot* target = get_scan_slot(owner_tid);
    ScanSlot* self = get_scan_slot(q_gettid());
    // only a scan with a number records it on an rsection or waits for a recorded one, and only a thread with a slot
    // numbers its scans (see RSetHelper::RSetHelper() and qore_rsection_priv::setConflictIntern()), so both have one
    assert(target && self);
    if (!target || !self) {
        return false;
    }

    ScanDoneWait& w = scan_done_wait();
    std::unique_lock<std::mutex> l(w.lock);
    // follow the scans that the scan waited for is waiting for; at most one per thread unless there is a cycle
    {
        int tid = owner_tid;
        uint64_t scan = owner_scan;
        for (int steps = 0; steps < MAX_QORE_THREADS; ++steps) {
            if (scan == id) {
                return false;
            }
            const ScanSlot& s = scan_slots[tid];
            if (s.scan.load(std::memory_order_seq_cst) != scan || !s.wait_scan) {
                break;
            }
            tid = s.wait_tid;
            scan = s.wait_scan;
        }
    }

    self->wait_tid = owner_tid;
    self->wait_scan = owner_scan;
    target->waiters.fetch_add(1, std::memory_order_seq_cst);
#ifdef DEBUG
    if (w.dbg_watchers) {
        w.cond.notify_all();
    }
#endif
    while (target->scan.load(std::memory_order_seq_cst) == owner_scan
        && !target->release_waiting.load(std::memory_order_seq_cst)) {
        w.cond.wait(l);
    }
    target->waiters.fetch_sub(1, std::memory_order_relaxed);
    self->wait_tid = -1;
    self->wait_scan = 0;
    return true;
}

//! Counts a scan in progress at its root while it exists; see RObject::scan_awaiting
class ScanAwaitHelper {
public:
    ScanAwaitHelper(RObject& obj) : obj(obj) {
        obj.scan_awaiting.fetch_add(1, std::memory_order_relaxed);
    }

    ~ScanAwaitHelper() {
        obj.scan_awaiting.fetch_sub(1, std::memory_order_relaxed);
    }

private:
    RObject& obj;
};
}

// a thread makes one scan at a time; see RObject::scan_awaiting
static_assert(MAX_QORE_THREADS < 65536, "RObject::scan_awaiting cannot count a wait by every thread");

#ifdef DEBUG
namespace {
//! counts a thread in a debug wait on a condition while it exists, also if the wait throws; the lock is held whenever
//! the count changes
class DbgWatchHelper {
public:
    explicit DbgWatchHelper(unsigned& watchers) : watchers(watchers) {
        ++watchers;
    }

    ~DbgWatchHelper() {
        --watchers;
    }

    DbgWatchHelper(const DbgWatchHelper&) = delete;
    DbgWatchHelper& operator=(const DbgWatchHelper&) = delete;

private:
    unsigned& watchers;
};
}

bool q_dbg_wait_scan_complete(std::initializer_list<QoreDbgScanSlot> slots, int tid, uint64_t scan, uint64_t self) {
    ScanSlot* own = get_scan_slot(q_gettid());
    assert(own && !own->scan.load(std::memory_order_relaxed));
    // restores every slot used, also if the wait throws
    auto restore = [&]() {
        ScanDoneWait& w = scan_done_wait();
        std::lock_guard<std::mutex> l(w.lock);
        for (const QoreDbgScanSlot& s : slots) {
            ScanSlot& fs = scan_slots[s.tid];
            fs.scan.store(0, std::memory_order_relaxed);
            fs.release_waiting.store(false, std::memory_order_relaxed);
            fs.wait_tid = -1;
            fs.wait_scan = 0;
        }
        own->scan.store(0, std::memory_order_relaxed);
    };
    {
        ScanDoneWait& w = scan_done_wait();
        std::lock_guard<std::mutex> l(w.lock);
        for (const QoreDbgScanSlot& s : slots) {
            assert(get_scan_slot(s.tid) && s.tid != q_gettid());
            ScanSlot& fs = scan_slots[s.tid];
            fs.scan.store(s.scan, std::memory_order_relaxed);
            fs.release_waiting.store(s.release_waiting, std::memory_order_relaxed);
            fs.wait_tid = s.wait_tid;
            fs.wait_scan = s.wait_scan;
        }
        own->scan.store(self, std::memory_order_relaxed);
    }
    bool rv;
    try {
        rv = wait_scan_complete(tid, scan, self);
    } catch (...) {
        restore();
        throw;
    }
    restore();
    return rv;
}


bool q_dbg_wait_scan_done_waiters(int tid, unsigned n, int timeout_ms) {
    ScanSlot* slot = get_scan_slot(tid);
    if (!slot) {
        return false;
    }
    ScanDoneWait& w = scan_done_wait();
    std::unique_lock<std::mutex> l(w.lock);
    DbgWatchHelper wh(w.dbg_watchers);
    // a waiter counts itself under the lock and releases it only in the wait on the condition
    return w.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [slot, n]() {
        return slot->waiters.load(std::memory_order_seq_cst) >= n;
    });
}
#endif

bool qore_scan_accounting_enabled() {
    return scan_acct_on;
}

std::vector<QoreScanAccountingRecord> qore_scan_accounting_snapshot() {
    std::vector<QoreScanAccountingRecord> rv;
    if (!scan_acct_on) {
        return rv;
    }
    for (const ScanAcctSlot& slot : scan_acct_slots) {
        const char* n = slot.name.load(std::memory_order_acquire);
        if (!n) {
            continue;
        }
        QoreScanAccountingRecord r;
        r.root = n;
        r.scans = slot.scans.load(std::memory_order_relaxed);
        r.deferred = slot.deferred.load(std::memory_order_relaxed);
        r.already = slot.already.load(std::memory_order_relaxed);
        r.restarts = slot.restarts.load(std::memory_order_relaxed);
        r.exclusive = slot.exclusive.load(std::memory_order_relaxed);
        r.nodes = slot.nodes.load(std::memory_order_relaxed);
        r.unsealed = slot.unsealed.load(std::memory_order_relaxed);
        r.total_ns = slot.total_ns.load(std::memory_order_relaxed);
        r.wait_ns = slot.wait_ns.load(std::memory_order_relaxed);
        r.max_ns = slot.max_ns.load(std::memory_order_relaxed);
        rv.push_back(std::move(r));
    }
    return rv;
}

std::vector<QoreScanWaitRecord> qore_scan_wait_snapshot() {
    std::vector<QoreScanWaitRecord> rv;
    std::lock_guard<std::mutex> lg(scan_wait_lock);
    if (scan_waits) {
        for (const auto& i : *scan_waits) {
            rv.push_back(i.second);
        }
    }
    return rv;
}

//! prints the threads waiting in a scan to stderr; meant to be called from a debugger attached to the process
/** A process stopped in a debugger can be stopped while another of its threads holds the registry lock, so the lock
    is only tried: calling this can never hang the process.
*/
extern "C" DLLEXPORT void qore_dump_scan_waits() {
    std::unique_lock<std::mutex> ul(scan_wait_lock, std::try_to_lock);
    if (!ul.owns_lock()) {
        fprintf(stderr, "qore_dump_scan_waits(): the scan wait registry is being updated; try again\n");
        return;
    }
    int64_t now = q_clock_getmicros_monotonic();
    size_t count = scan_waits ? scan_waits->size() : 0;
    fprintf(stderr, "%zu thread(s) waiting in a scan\n", count);
    if (scan_waits) {
        for (const auto& i : *scan_waits) {
            const QoreScanWaitRecord& r = i.second;
            fprintf(stderr, "  TID %d: scan of %s waits for %s held by TID %d for %.3f ms (%s; restarts: %llu, "
                "nodes: %llu)\n", r.tid, r.root.c_str(), r.wait_on.c_str(), r.owner_tid, (now - r.since_us) / 1000.0,
                r.scan_wait ? "until its scan completes" : "until it is released",
                static_cast<unsigned long long>(r.restarts), static_cast<unsigned long long>(r.nodes));
        }
    }
}

#ifdef DEBUG
//! the number of objects that recursive-reference scans have entered in the current thread
static thread_local int64 scan_object_count = 0;

int64 q_get_scan_object_count() {
    return scan_object_count;
}

//! the number of references that recursive-reference scans have followed in the current thread
static thread_local int64 scan_edge_count = 0;

int64 q_get_scan_edge_count() {
    return scan_edge_count;
}

//! the number of regions whose dependencies scans in the current thread have walked
static thread_local int64 region_walk_count = 0;

int64 q_get_region_walk_count() {
    return region_walk_count;
}

//! the number of recursive sets that scans in the current thread have created
static thread_local int64 rset_create_count = 0;

int64 q_get_rset_create_count() {
    return rset_create_count;
}

//! the number of times a scan in the current thread gave up a pass and waited to start over
static thread_local int64 rset_restart_count = 0;

int64 q_get_rset_restart_count() {
    return rset_restart_count;
}

//! the number of times a dereference in the current thread took an object's exclusive r-section
static thread_local int64 deref_rsection_count = 0;

int64 q_get_deref_rsection_count() {
    return deref_rsection_count;
}

void q_inc_deref_rsection_count() {
    ++deref_rsection_count;
}

//! the number of dereferences in the current thread that took the locking path
static thread_local int64 deref_locked_count = 0;

int64 q_get_deref_locked_count() {
    return deref_locked_count;
}
#endif

// the stamp is in the padding after the weak reference count, so that RObject does not grow (64-bit builds)
namespace {
struct RObjectLayoutWithoutStamp {
    virtual ~RObjectLayoutWithoutStamp() = default;
    RSectionLock rml;
    QoreReferenceCounter tRefs;
    QoreThreadLock rlck;
};
struct RObjectLayoutWithStamp {
    virtual ~RObjectLayoutWithStamp() = default;
    RSectionLock rml;
    QoreReferenceCounter tRefs;
    uint32_t fork_gen;
    QoreThreadLock rlck;
};
}
static_assert(sizeof(void*) != 8 || sizeof(RObjectLayoutWithStamp) == sizeof(RObjectLayoutWithoutStamp),
    "RObject::fork_gen must fit in the padding after RObject::tRefs");

void RObject::repairForkIntern() noexcept {
    assert(forkStale());
#ifdef DEBUG
    qore_dbg_fork_repairs.fetch_add(1, std::memory_order_relaxed);
#endif
    printd(5, "RObject::repairForkIntern() this: %p generation %u -> %u: dropping %d scan waiter(s), %d dereference "
        "waiter(s), %d invalidation waiter(s) and %u invalidation(s) of threads that do not exist in this process\n",
        this, fork_gen, qore_fork_vanished_generation, rwaiting, ref_waiting, rref_waiting, rref_wait);
    if (rwaiting || ref_waiting || rref_waiting) {
        rwaiting = 0;
        ref_waiting = 0;
        rref_waiting = 0;
#ifdef DEBUG
        dbg_del_waiting = 0;
#endif
        qore_condition_ops(rcond).reinitAfterFork();
    }
    // An invalidation of a thread that does not exist here may not have marked the set stale yet (checkDeferScan()
    // counts it before it marks the set); it is not marked here either: the graph change it was made for was itself
    // made by that thread, which may also have vanished after the change and before its scan, with nothing counted,
    // so a set that describes the graph before a change of a vanished thread is possible in a child either way.  The
    // object's next scan, or a change made by a thread of this process, finds or marks it as usual.
    rref_wait = 0;
    fork_gen = qore_fork_vanished_generation;
}

RObject::~RObject() {
   assert(!rset.load(std::memory_order_relaxed));
   // a condition destroyed with the waiters of threads that do not exist in this child of fork() waits for them for
   // ever (glibc): a scan of such a thread can hold the scan lock that they wait for, and a deletion takes no scan
   // lock; one load of a global in a process that has never forked.  No other thread uses the object now, so rlck,
   // which such a thread can hold as well, is not taken
   if (qore_fork_vanished_generation) {
       checkForkIntern();
   }
   // an object that is destroyed only removes edges, so its region stays current
   uintptr_t w = region_word.load(std::memory_order_acquire);
   assert(!(w & 1));
   if (w) {
       RRegion::deref(reinterpret_cast<RRegion*>(w));
   }
}

void RRegion::deref(RRegion* r) noexcept {
    if (!r || r->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) {
        return;
    }
    // Iterative and allocation-free: once a region's reference count reaches 0, this thread owns it exclusively, so
    // it can be threaded through the intrusive deref_next list without heap allocation or unbounded recursion
    // (qore#9057).
    RRegion* head = r;
    r->deref_next = nullptr;
    while (head) {
        RRegion* x = head;
        head = x->deref_next;
        for (RRegion* d : x->deps) {
            if (d->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                d->deref_next = head;
                head = d;
            }
        }
        for (RObject* o : x->closed_deps) {
            o->tDeref();
        }
        delete x;
    }
}
static_assert(noexcept(RRegion::deref(nullptr)), "RRegion::deref() must be noexcept");

// the lock bit of RObject::region_word; see RObject::invalidateRegion()
static RRegion* region_lock(std::atomic<uintptr_t>& word) {
    uintptr_t w = word.load(std::memory_order_relaxed);
    while (true) {
        if (w & 1) {
            // held for a few instructions by another thread
            w = word.load(std::memory_order_relaxed);
            continue;
        }
        if (word.compare_exchange_weak(w, w | 1, std::memory_order_seq_cst, std::memory_order_relaxed)) {
            return reinterpret_cast<RRegion*>(w);
        }
    }
}

static void region_unlock(std::atomic<uintptr_t>& word, RRegion* r) {
    word.store(reinterpret_cast<uintptr_t>(r), std::memory_order_seq_cst);
}

void RObject::invalidateRegion() {
    RRegion* r = region_lock(region_word);
    if (r) {
        r->invalidate();
    }
    region_unlock(region_word, r);
}

RRegion* RObject::getRegionRef(int& comp) {
    if (!region_word.load(std::memory_order_acquire)) {
        return nullptr;
    }
    RRegion* r = region_lock(region_word);
    if (r) {
        r->ref();
        comp = region_comp;
    }
    region_unlock(region_word, r);
    return r;
}

void RObject::setRegion(RRegion* r, int comp) {
    RRegion* old = region_lock(region_word);
    region_comp = r ? comp : -1;
    region_unlock(region_word, r);
    if (old && old != r) {
        // the region's other objects can still reach this one, whose edges it no longer tracks
        old->invalidate();
    }
    if (old) {
        RRegion::deref(old);
    }
}

namespace {
// take and release the weak reference of a list, hash, closure or reference of a recursive set; defined below
void qore_dgc_node_weak_ref(AbstractQoreNode* n);
void qore_dgc_node_weak_deref(AbstractQoreNode* n);
}

RSetDerefHelper::~RSetDerefHelper() {
    // Releasing a shared container does not necessarily release its objects. Dereferencing every retained
    // member gives any surviving subcycle its own collection opportunity after the initiator is destroyed.
    // These normal dereferences also preserve objects resurrected by a user destructor.
    for (RObject* obj : objects) {
        obj->releaseCycleReference(xsink);
    }
    releaseDecision();
}

bool RSetDerefHelper::recordDecision(RSet& rs, RObject& initiator, bool* alloc_failed) {
    assert(!decided);
    bool retain = rs.nodeCount() > 0;
    // pre-allocate all storage before mutating any member's collect_pending/tRef or any node's weak ref so an OOM
    // leaves shared state untouched and never escapes a noexcept destructor path (qore#9057); retry once immediately
    // on transient OOM so the last external release collects an unreachable cycle without needing another deref
    for (int oom_attempt = 0; ; ++oom_attempt) {
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            // value-initialized: the entry after the last one recorded has neither a member nor a node
            decided = new DecidedValue[rs.size() + rs.nodeCount() + 1]();
            if (retain) {
                assert(objects.empty());
#ifdef DEBUG
                qore_dbg_dgc_alloc_fail_point();
#endif
                objects.reserve(rs.size());
            }
            break;
        } catch (const std::bad_alloc&) {
            delete[] decided;
            decided = nullptr;
            if (oom_attempt == 0) {
                continue;
            }
            if (alloc_failed) {
                *alloc_failed = true;
            }
            return false;
        }
    }
    size_t n = 0;
    for (RObject* member : rs) {
        if (member == &initiator) {
            continue;
        }
        bool changed;
        {
            AutoLocker al(member->rlck);
            int r = member->references.load(std::memory_order_acquire);
            // a reference taken or released since the decision read the count: the scan finds the graph as it is
            changed = r != member->rcount;
            if (!changed) {
                // the member's rset is the set, which is valid: its releases are made in the locking path, which
                // counts them, and from now on also once a scan has replaced its set
                member->collect_pending.fetch_add(1, std::memory_order_relaxed);
                // kept allocated until releaseDecision(): the set's weak reference is released when it is
                // invalidated
                member->tRef();
                decided[n++] = DecidedValue{member, nullptr, r, member->locked_releases, true};
            }
        }
        if (changed) {
            // the set holds weak references to the members and nodes recorded: none is freed here
            releaseDecision();
            return false;
        }
    }
    for (std::vector<RSet::SetNode>::const_iterator i = rs.nodeBegin(), e = rs.nodeEnd(); i != e; ++i) {
        // a reference taken or released since the decision read the count
        if (i->node->reference_count() != i->internal) {
            releaseDecision();
            return false;
        }
        // the set's weak reference is released when it is invalidated
        qore_dgc_node_weak_ref(i->node);
        decided[n++] = DecidedValue{nullptr, i->node, i->internal, 0, false};
    }
    if (retain) {
        // the other members are retained until the initiator has been deleted (see RSet::canDelete()); the retention
        // is part of the count with which the collection is decided.  A dereference that decides again after
        // abandoning a collection still retains the members of the first decision, whose retention is a reference
        // from outside the set, so no second decision can reach this point while they are retained; objects was
        // pre-reserved above, so add() cannot throw here
        for (DecidedValue* d = decided; d->obj || d->node; ++d) {
            if (d->obj) {
                add(d->obj);
                ++d->decided;
            }
        }
    }
    return true;
}

bool RSetDerefHelper::referencedSinceDecision() {
    // a decided collection is always recorded (RSet::canDelete())
    assert(decided);
    bool rv = false;
    for (DecidedValue* d = decided; d->obj || d->node; ++d) {
        if (d->obj) {
            if (!d->pending) {
                continue;
            }
            AutoLocker al(d->obj->rlck);
            d->obj->collect_pending.fetch_sub(1, std::memory_order_relaxed);
            d->pending = false;
            int since = static_cast<int>(d->obj->locked_releases - d->releases);
            if (d->obj->references.load(std::memory_order_acquire) + since > d->decided) {
                printd(QRO_LVL, "RSetDerefHelper::referencedSinceDecision() member %p '%s' referenced since the "
                    "decision\n", d->obj, d->obj->getName());
                rv = true;
            }
        } else if (d->node->reference_count() > d->decided) {
            printd(QRO_LVL, "RSetDerefHelper::referencedSinceDecision() node %p (%s) referenced since the "
                "decision\n", d->node, get_type_name(d->node));
            rv = true;
        }
    }
    return rv;
}

void RSetDerefHelper::releaseDecisionIntern() {
    assert(decided);
    for (DecidedValue* d = decided; d->obj || d->node; ++d) {
        if (d->obj) {
            if (d->pending) {
                AutoLocker al(d->obj->rlck);
                d->obj->collect_pending.fetch_sub(1, std::memory_order_relaxed);
            }
            d->obj->tDeref();
        } else {
            qore_dgc_node_weak_deref(d->node);
        }
    }
    delete[] decided;
    decided = nullptr;
}

namespace {
// the nesting depth of the deletions of objects and closure-bound variables that are made recursively; a deeper
// deletion is deferred
constexpr unsigned QORE_OBJECT_DELETE_RECURSION_DEPTH = 16;

//! The deletion state of a thread, in one thread-local object, so that a function that reads several of its members
//! computes the address of the thread's data once
struct ObjectDeleteState {
    //! the nesting depth of the deletions in progress in this thread since the innermost deletion loop, if any; one
    //! that started beyond the stack limit counts as QORE_OBJECT_DELETE_RECURSION_DEPTH levels
    unsigned delete_depth = 0;
    //! the number of destructors running in this thread; see RObject::DestructorRunHelper
    unsigned destructor_depth = 0;
    //! the number of destructors running in this thread when a stack check that failed in a destructor moved the
    //! stack limit to the floor of the slice of the stack guard, or 0 (destructor_stack_floor, qore#6861)
    unsigned floor_depth = 0;
};

// constant-initialized, so that its reads need no TLS initialization guard
constinit thread_local ObjectDeleteState object_delete_state;

//! An object or closure-bound variable whose deletion is deferred to a deletion loop
struct DeferredObjectDelete {
    RObject* obj;
    // the stack that the recursion replaced by the deferral would have used; see QoreElidedStackHelper
    size_t elided;
    // the other members of the object's collected recursive set, which are released after the object's deletion
    std::vector<RObject*> retained;
};

typedef std::vector<std::deque<DeferredObjectDelete>> deferred_delete_stack_t;

//! The deletion loop of a thread
struct ObjectDeleteLoop {
    // the last queue holds the objects and variables deferred while deleting the one that the loop is deleting,
    // which are deleted before the remaining ones of the previous queues, in the depth-first order of the recursion
    deferred_delete_stack_t stack;
    // the stack elided for the deletion that the loop is making
    size_t elided = 0;
    // the stack position from which the loop makes the deletion
    size_t pos = 0;
    // the number of destructors running in the thread when the loop started the deletion
    unsigned destructor_depth = 0;
};

// the deletion loop of this thread, if any
thread_local ObjectDeleteLoop* object_delete_loop = nullptr;

//! Counts a deletion that is made while it exists
/** A deletion that starts beyond a thread's stack limit runs in the stack guard, as do the ones that the release of its
    object's data makes, as the destructors of builtin classes do not check the stack (see QCEF_BUILTIN_DESTRUCTOR):
    they are all deferred, so that a chain of them uses the stack of a few levels only
*/
class ObjectDeleteDepthHelper {
public:
    ObjectDeleteDepthHelper() : ObjectDeleteDepthHelper(object_delete_state) {
    }

    //! for a caller that has the thread's state already
    explicit ObjectDeleteDepthHelper(ObjectDeleteState& state) : state(state),
            step(__builtin_expect(q_thread_stack_reserve_exceeded(0), 0) ? QORE_OBJECT_DELETE_RECURSION_DEPTH : 1) {
        state.delete_depth += step;
    }

    ~ObjectDeleteDepthHelper() {
        state.delete_depth -= step;
    }

private:
    ObjectDeleteState& state;
    unsigned step;
};

class ObjectDeleteLoopHelper {
public:
    // while a destructor runs on the slice of the stack guard, the depth has an offset that makes every deletion
    // deferred (see set_destructor_floor_depth()); the depth is saved without it and restored with the offset in force
    // then, as the floor can be set while the loop runs (by a stack check of the loop's own code) and remain set after
    // it, and the loop's own deletions are not recursive either while it is set
    explicit ObjectDeleteLoopHelper(ObjectDeleteLoop* loop) : old_loop(object_delete_loop),
            old_depth(object_delete_state.delete_depth
                - (object_delete_state.floor_depth ? QORE_OBJECT_DELETE_RECURSION_DEPTH : 0)) {
        object_delete_loop = loop;
        object_delete_state.delete_depth = object_delete_state.floor_depth ? QORE_OBJECT_DELETE_RECURSION_DEPTH : 0;
    }

    ~ObjectDeleteLoopHelper() {
        object_delete_loop = old_loop;
        object_delete_state.delete_depth = old_depth
            + (object_delete_state.floor_depth ? QORE_OBJECT_DELETE_RECURSION_DEPTH : 0);
    }

private:
    ObjectDeleteLoop* old_loop;
    unsigned old_depth;
};
}

unsigned q_object_destructor_depth() {
    return object_delete_state.destructor_depth;
}

unsigned q_destructor_floor_depth() {
    return object_delete_state.floor_depth;
}

// sets the number of destructors running when the floor was set (0: not set)
static void set_destructor_floor_depth(ObjectDeleteState& state, unsigned depth) {
    // while a destructor runs on the slice of the stack guard (destructor_stack_floor, qore#6861), no object is
    // deleted recursively: the deletions that its release makes could recurse into the rest of the guard, which is
    // kept for raising STACK-LIMIT-EXCEEDED and the native frames of the functions called, and exhaust it; the
    // deletions are deferred to a deletion loop, which makes them one after the other
    if (depth && !state.floor_depth) {
        state.delete_depth += QORE_OBJECT_DELETE_RECURSION_DEPTH;
    } else if (!depth && state.floor_depth) {
        assert(state.delete_depth >= QORE_OBJECT_DELETE_RECURSION_DEPTH);
        state.delete_depth -= QORE_OBJECT_DELETE_RECURSION_DEPTH;
    }
    state.floor_depth = depth;
}

void q_set_destructor_floor_depth(unsigned depth) {
    set_destructor_floor_depth(object_delete_state, depth);
}

RObject::DestructorRunHelper::DestructorRunHelper() : state(&object_delete_state) {
    ++static_cast<ObjectDeleteState*>(state)->destructor_depth;
}

// restores the stack limit that the floor replaced (qore#6861); out of line, so that the end of a destructor computes
// the address of the thread's deletion state once
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void destructor_floor_leave(ObjectDeleteState& state) {
    q_destructor_stack_floor_leave();
    set_destructor_floor_depth(state, 0);
}

RObject::DestructorRunHelper::~DestructorRunHelper() {
    ObjectDeleteState& s = *static_cast<ObjectDeleteState*>(state);
    assert(s.destructor_depth);
    unsigned depth = s.destructor_depth--;
    // the destructor that was running when the floor was set returns: the stack limit is restored (qore#6861)
    if (__builtin_expect(s.floor_depth == depth, 0)) {
        destructor_floor_leave(s);
    }
}


void RObject::deleteOrDefer(ExceptionSink* xsink, RSetDerefHelper& cleanup) {
    // while a destructor runs on the slice of the stack guard, the depth is beyond the maximum: see
    // q_set_destructor_floor_depth()
    ObjectDeleteState& state = object_delete_state;
    if (state.delete_depth < QORE_OBJECT_DELETE_RECURSION_DEPTH) {
        // the depth of the thread's state, which is not looked up again
        ObjectDeleteDepthHelper dh(state);
        deleteNow(xsink);
        return;
    }

    if (object_delete_loop) {
        // the enclosing deletion loop deletes the object after the one that it is deleting.  When a destructor that
        // started during that deletion is still running, the recursion from the loop to here runs through user code,
        // which the stack bounds: the stack it uses is accounted for.  Otherwise it releases data, which is what the
        // deferral makes iterative: the object is deleted as deep as the one the loop is deleting
        size_t elided = object_delete_loop->elided;
        if (object_delete_state.destructor_depth > object_delete_loop->destructor_depth) {
            elided += QoreElidedStackHelper::getStackUsedSince(object_delete_loop->pos);
        }
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            object_delete_loop->stack.back().push_back(DeferredObjectDelete{this, elided, {}});
            cleanup.take(object_delete_loop->stack.back().back().retained);
            return;
        } catch (const std::bad_alloc&) {
            // object is already marked destroying with its deletion reference taken; cannot abandon it, so fall back
            // to direct deletion without letting std::bad_alloc escape a destructor path (qore#9057)
            ObjectDeleteDepthHelper dh(state);
            deleteNow(xsink);
            return;
        }
    }

    // a thread's stack may be much smaller than a chain of objects and closures, so this deletion starts a loop that
    // deletes more deeply nested ones without recursion; it makes the first deletion from this frame, so nothing is
    // elided for it
    ObjectDeleteLoop loop;
    deferred_delete_stack_t& stack = loop.stack;
    try {
#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        stack.emplace_back();
        stack.back().push_back(DeferredObjectDelete{this, 0, {}});
        cleanup.take(stack.back().back().retained);
    } catch (const std::bad_alloc&) {
        stack.clear();
        ObjectDeleteDepthHelper dh(state);
        deleteNow(xsink);
        return;
    }

    // a governed object popped from the loop starts a per-owner release scope that stays active until every object
    // deferred from its subtree is drained, without spanning sibling host objects (qore#9788)
    QoreObjectReleaseBudgetGuard release_budget;
    size_t release_budget_depth = 0;
    ObjectDeleteLoopHelper lh(&loop);
    while (!stack.empty()) {
        if (stack.back().empty()) {
            stack.pop_back();
            if (release_budget.isActive() && stack.size() < release_budget_depth) {
                release_budget.reset();
            }
            continue;
        }
        DeferredObjectDelete d = std::move(stack.back().front());
        stack.back().pop_front();
        // the objects and variables deferred while deleting this one are deleted next; an empty last queue is
        // reused, so that a chain takes one queue however long it is
        bool isolated_subtree = stack.back().empty();
        if (!isolated_subtree) {
            try {
#ifdef DEBUG
                qore_dbg_dgc_alloc_fail_point();
#endif
                stack.emplace_back();
                isolated_subtree = true;
            } catch (const std::bad_alloc&) {
                // reuse stack.back() on OOM rather than letting std::bad_alloc escape (qore#9057)
            }
        }
        if (isolated_subtree && !release_budget.isActive()) {
            d.obj->activateReleaseBudget(release_budget);
            if (release_budget.isActive()) {
                release_budget_depth = stack.size();
            }
        }
        // stack checks account for the frames of the recursion that the deferral replaced, so that a destructor
        // recursing without end raises STACK-LIMIT-EXCEEDED as it would have without the deferral
        QoreElidedStackHelper esh(d.elided);
        loop.elided = d.elided;
        loop.pos = QoreElidedStackHelper::getStackPos();
        loop.destructor_depth = object_delete_state.destructor_depth;
        {
            ObjectDeleteDepthHelper dh;
            d.obj->deleteNow(xsink);
        }
        // as RSetDerefHelper does, the retained members are released after the deletion
        for (RObject* obj : d.retained) {
            obj->releaseCycleReference(xsink);
        }
    }
}

bool RObject::scanCheck(RSetHelper& rsh, AbstractQoreNode* n) {
    return rsh.checkNode(n);
}

void RObject::setRSet(RSet* rs, int rcnt, bool closed, unsigned seen_edge_gen, unsigned seen_remove_gen,
        bool advance_generation) {
    assert(rml.checkRSectionExclusive());
    // the lock-free dereference path reads rset alone and infers rcount from it; see RObject::rset
    assert(rs || !rcnt);
    printd(QRO_LVL, "RObject::setRSet() this: %p %s rs: %p rcnt: %d closed: %d\n", this, getName(), rs, rcnt,
        (int)closed);
    RSet* old = rset.load(std::memory_order_relaxed);
    if (old) {
        // invalidating the rset removes the weak references to all contained objects and marks them as not closed
        old->invalidateDeref();
    }
    rcount = rcnt;
    // set after the old set is invalidated, which clears this flag for every object of that set
    if (rclosed.exchange(closed ? rs : nullptr, std::memory_order_relaxed) && !closed) {
        // the regions that depend on the object's set being closed are no longer current
        RRegion::closedSetLeft();
    }
    // record the edge generation the scan read before following the object's edges; see edgesUnchangedSinceScan()
    scan_edge_gen.store(seen_edge_gen, std::memory_order_relaxed);
    // and the removal generation; see RSet::removalsUnchangedSinceScan()
    scan_remove_gen.store(seen_remove_gen, std::memory_order_relaxed);
    if (rs) {
        rs->ref();
        // we make a weak reference from the rset to the object to ensure that it does not disappear while the rset is
        // valid
        tRef();
    }
    // The set is published last, with release ordering, so that everything that goes with it is already in
    // place for the dereference path that reads it with no lock.  That dereference only distinguishes a null
    // set from a non-null one and takes the rsection for anything else, where it reads all of this again.
    rset.store(rs, std::memory_order_release);
    // increment transaction count
    if (advance_generation) {
        ++rcycle;
    }
}

void RObject::derefRealIntern() {
    assert(rrefs > 0);
    // Before allowing the real references to reach zero, we need to ensure that any rset invalidation action has
    // completed.  tryFastDeref() decrements rrefs without rlck, but never to zero, so with rlck held only this
    // function takes the last real reference away and rref_wait cannot change underneath it; the count is still
    // decremented with a compare-and-swap, so that a concurrent lock-free decrement between the test and the
    // decrement cannot make this the one that reaches zero without having waited.
    int r = rrefs.load(std::memory_order_relaxed);
    while (true) {
        assert(r > 0);
        if (r == 1 && rref_wait) {
            // invalidations and waiters counted before fork() do not exist in this child; see repairForkIntern()
            if (forkStale()) {
                repairForkIntern();
                continue;
            }
            ++rref_waiting;
#ifdef DEBUG
            if (dbg_rcond_wait_t hook = dbg_rcond_wait.load(std::memory_order_acquire)) {
                hook(this);
            }
#endif
            rcond.wait(rlck);
            --rref_waiting;
            r = rrefs.load(std::memory_order_relaxed);
            continue;
        }
        if (rrefs.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            break;
        }
    }
}

#ifdef DEBUG
std::atomic<RObject::dbg_after_fast_real_release_t> RObject::dbg_after_fast_real_release{nullptr};
std::atomic<RObject::dbg_before_deref_scan_t> RObject::dbg_before_deref_scan{nullptr};
std::atomic<RObject::dbg_scan_contended_t> RObject::dbg_scan_contended{nullptr};
std::atomic<RObject::dbg_deref_decides_t> RObject::dbg_deref_decides{nullptr};
std::atomic<RObject::dbg_before_fast_release_t> RObject::dbg_before_fast_release{nullptr};
std::atomic<RObject::dbg_hazard_wait_t> RObject::dbg_hazard_wait{nullptr};
std::atomic<RObject::dbg_rcond_wait_t> RObject::dbg_rcond_wait{nullptr};
std::atomic<RObject::dbg_invalidation_t> RObject::dbg_invalidation{nullptr};
std::atomic<RSetHelper::dbg_root_locked_t> RSetHelper::dbg_root_locked{nullptr};
std::atomic<RSetHelper::dbg_root_locked_t> RSetHelper::dbg_scan_walked{nullptr};
#endif

namespace {
// Hazard slots: see design/dgc.md, "A lock-free release and a scan that commits a set: hazard slots"

//! Set in a hazard slot by a scan that waits for the slot's release to finish
constexpr uintptr_t HAZARD_WAITER = 1;

//! The size of a hazard slot: one cache line, so that a thread's publications never share a line with another's
#if defined(__aarch64__) || defined(__powerpc64__)
constexpr size_t HAZARD_SLOT_SIZE = 128;
#else
constexpr size_t HAZARD_SLOT_SIZE = 64;
#endif

//! A thread's hazard slot; only its thread writes the object and the generation, a waiting scan only sets the flag
struct alignas(HAZARD_SLOT_SIZE) RObjectHazardSlot {
    //! the RObject whose reference the thread is releasing with no lock, with HAZARD_WAITER when a scan waits, or 0
    std::atomic<uintptr_t> obj{0};
    //! advanced before each publication, so that a scan waits for the release that it saw, not for later ones
    std::atomic<unsigned> gen{0};
};

static_assert(sizeof(RObjectHazardSlot) == HAZARD_SLOT_SIZE, "a hazard slot fills its cache line exactly");
static_assert(alignof(RObject) >= 2, "HAZARD_WAITER is stored in the low bit of an RObject pointer");

//! One slot for each thread ID, as many as the thread list has entries (MAX_QORE_THREADS)
/** Zero-initialized static storage: a page is only touched once a TID it holds a slot for has been used.
*/
RObjectHazardSlot hazard_slots[MAX_QORE_THREADS];

//! One more than the highest TID that has registered its slot; the slots a scan reads
std::atomic<int> hazard_slot_limit{0};

//! The calling thread's slot, or nullptr when the thread has none
/** A pointer, so trivially destructible: releases run after the thread's thread_local destructors (see
    t_deref_inprogress).
*/
thread_local RObjectHazardSlot* t_hazard_slot = nullptr;

#ifdef DEBUG
//! a scan waiting on the condition of the hazard waits, listed for q_dbg_wait_hazard_waiters() while it waits
/** Listed under the lock of the waits before its first wait on the condition, which releases the lock, so that a
    thread that reads the list under the lock sees the scan only once it waits; unlisted when the node is destroyed,
    at the end of the wait, with the lock held.  The node is on the waiting thread's stack: listing it allocates
    nothing.
*/
class DbgHazardWaiter {
public:
    DbgHazardWaiter(DbgHazardWaiter*& head, const RObject* obj) : head(head), obj(obj) {
    }

    ~DbgHazardWaiter() {
        if (!listed) {
            return;
        }
        for (DbgHazardWaiter** p = &head; *p; p = &(*p)->next) {
            if (*p == this) {
                *p = next;
                break;
            }
        }
    }

    DbgHazardWaiter(const DbgHazardWaiter&) = delete;
    DbgHazardWaiter& operator=(const DbgHazardWaiter&) = delete;

    //! lists the scan once; returns true the first time
    bool list() {
        if (listed) {
            return false;
        }
        next = head;
        head = this;
        listed = true;
        return true;
    }

    //! returns the number of scans in the list that wait for a release of the object
    static unsigned count(const DbgHazardWaiter* head, const RObject* obj) {
        unsigned rv = 0;
        for (const DbgHazardWaiter* p = head; p; p = p->next) {
            if (p->obj == obj) {
                ++rv;
            }
        }
        return rv;
    }

private:
    DbgHazardWaiter*& head;
    const RObject* obj;
    DbgHazardWaiter* next = nullptr;
    bool listed = false;
};
#endif

//! The lock and condition of the scans that wait for a slot to be cleared; only taken when a scan waits
/** The fork handler makes them usable in a child process created with fork() (see QoreForkHandlers.h): a child would
    otherwise inherit the lock held by a thread that does not exist in it, or the condition with the waiters of such
    threads, which a broadcast waits for forever (glibc).  The child handler also clears the hazard slots of the
    threads that do not exist in the child (hazard_slots_fork_child()).
*/
struct HazardWait {
    std::mutex lock;
    std::condition_variable cond;
#ifdef DEBUG
    //! the scans waiting on the condition
    DbgHazardWaiter* dbg_waiters = nullptr;
    //! the threads in q_dbg_wait_hazard_waiters(), which a scan that starts waiting wakes
    unsigned dbg_watchers = 0;
#endif
    CollectorForkStdMutex fork_handler{lock, "hazard_wait", {&cond}, hazard_slots_fork_child};
};

// Constructed and registered before threads start, without a function-local static initialization guard that a
// forked child could inherit from another thread; never destroyed, as releases run during process exit
HazardWait* const hazard_wait_state = new HazardWait;

//! Returns the waits' lock and condition, both reinitialized by the fork handler in a child
HazardWait& hazard_wait() {
    return *hazard_wait_state;
}

//! Clears the hazard slots of the threads that do not exist in a child process created with fork()
/** A thread of the parent that was releasing a reference with no lock left its publication in its slot; its release
    never ends in the child, so a scan of the child that commits a set with the object waited forever for it, and a
    thread of the child that got its TID found the slot in use.  The reference that the release did not drop stays
    counted in the copy of the object, so a set with it is not collected in the child, as for any other reference that
    a thread that does not exist in the child held.  The forking thread is not between a publication and its clear,
    which run nothing that can call fork(), so its slot is kept as it is.
*/
void hazard_slots_fork_child(int fork_tid) noexcept {
    int limit = hazard_slot_limit.load(std::memory_order_relaxed);
    for (int i = 0; i < limit; ++i) {
        if (i == fork_tid) {
            continue;
        }
        // written only when set, so that the child does not copy the pages of slots that are not in use
        std::atomic<uintptr_t>& obj = hazard_slots[i].obj;
        if (obj.load(std::memory_order_relaxed)) {
            obj.store(0, std::memory_order_relaxed);
        }
    }
#ifdef DEBUG
    // the waiters and watchers were threads that do not exist in the child: the forking thread is neither; their
    // list nodes were on their stacks
    hazard_wait_state->dbg_waiters = nullptr;
    hazard_wait_state->dbg_watchers = 0;
#endif
}

//! Resets the scan slots of the threads that do not exist in a child process created with fork()
/** A thread of the parent that was in a scan left its scan, its wait for a release or the scan it waited for in its
    slot, and the threads waiting for its scan their count.  A thread of the child that got its TID started with that
    state: its scan restored the parent's scan as running when it completed, a wait for a release in progress made the
    scans colliding with its scans start over at once instead of waiting for them to complete (and failed an assertion
    when its scan completed), and every change of its scan woke the waits of all scans for the waiters that do not
    exist.  The slots are only used by threads that registered a hazard slot (every thread with a TID registers one as
    it starts), so only those below hazard_slot_limit are read.  The forking thread is not in a scan while it calls
    fork() (a scan runs no Qore code), and no thread of the child waits for its scan, so only its waiter count is
    reset.  An r-section that a vanished thread's scan held stays held in the copy of its object;
    a scan colliding with it fails (qore_rsection_priv::setConflictIntern(), RSetHelper::failed()) instead of finding
    the vanished scan complete and starting over at each collision.
*/
void scan_slots_fork_child(int fork_tid) noexcept {
    int limit = hazard_slot_limit.load(std::memory_order_relaxed);
    for (int i = 1; i < limit; ++i) {
        ScanSlot& s = scan_slots[i];
        // written only when set, so that the child does not copy the pages of slots that are not in use
        if (s.waiters.load(std::memory_order_relaxed)) {
            s.waiters.store(0, std::memory_order_relaxed);
        }
        if (i == fork_tid) {
            assert(s.wait_tid == -1 && !s.wait_scan);
            // the counts of shared rsection holds, rsection waiters and scan locks that the child drops include none
            // of the forking thread's (qore_rsection_priv::repairForkIntern(), RObject::repairForkIntern()): it is not
            // in a scan while it calls fork()
            assert(!s.scan.load(std::memory_order_relaxed));
            continue;
        }
        if (s.scan.load(std::memory_order_relaxed)) {
            s.scan.store(0, std::memory_order_relaxed);
        }
        if (s.release_waiting.load(std::memory_order_relaxed)) {
            s.release_waiting.store(false, std::memory_order_relaxed);
        }
        if (s.wait_scan || s.wait_tid != -1) {
            s.wait_tid = -1;
            s.wait_scan = 0;
        }
    }
#ifdef DEBUG
    // the watchers were threads that do not exist in the child: the forking thread is not one
    scan_done_wait_state->dbg_watchers = 0;
#endif
}

//! Publishes the object in the slot before the release reads the object's set
inline void hazard_publish(RObjectHazardSlot* slot, const RObject* o) {
    slot->gen.store(slot->gen.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    // release: a scan that reads the object reads the generation of this publication or of a later one
    slot->obj.store(reinterpret_cast<uintptr_t>(o), std::memory_order_release);
    // the publication is ordered before the release's read of the set, and a scan's commit before the scan's read
    // of the slot by the scan's own fence (RSetHelper::waitHazards()): one of the two sees the other
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

//! Clears the slot after the release, and wakes the scans waiting for it
inline void hazard_clear(RObjectHazardSlot* slot) {
    // an exchange: a scan that marks the slot between a read of it and a store that clears it would never be woken
    if (slot->obj.exchange(0, std::memory_order_acq_rel) & HAZARD_WAITER) {
        HazardWait& w = hazard_wait();
        std::lock_guard<std::mutex> l(w.lock);
        w.cond.notify_all();
    }
}
}

void qore_robject_hazard_register(int tid) {
    assert(tid >= 0 && tid < MAX_QORE_THREADS);
    // a TID outside the thread list has no slot, and the thread releases in the locking path
    if (tid < 0 || tid >= MAX_QORE_THREADS) {
        return;
    }
    RObjectHazardSlot* slot = &hazard_slots[tid];
    // the previous thread with the TID cleared the slot after each of its releases
    assert(!slot->obj.load(std::memory_order_relaxed));
    int limit = hazard_slot_limit.load(std::memory_order_relaxed);
    while (limit <= tid && !hazard_slot_limit.compare_exchange_weak(limit, tid + 1, std::memory_order_acq_rel,
            std::memory_order_relaxed)) {
    }
    t_hazard_slot = slot;
}

void qore_robject_hazard_unregister() {
    // a release clears the slot before it returns, so nothing is published here
    assert(!t_hazard_slot || !t_hazard_slot->obj.load(std::memory_order_relaxed));
    t_hazard_slot = nullptr;
}

bool qore_robject_hazard_registered() {
    return t_hazard_slot != nullptr;
}

void RSetHelper::waitHazards() {
    if (newly_set.empty()) {
        return;
    }
    // the sets were published before this fence: a release that publishes after it reads them in the release's own
    // read of the set after its fence, and one that published before it is read in its slot below
    std::atomic_thread_fence(std::memory_order_seq_cst);
    std::sort(newly_set.begin(), newly_set.end());
    int limit = hazard_slot_limit.load(std::memory_order_acquire);
    for (int i = 0; i < limit; ++i) {
        RObjectHazardSlot& slot = hazard_slots[i];
        uintptr_t v = slot.obj.load(std::memory_order_acquire);
        if (!v) {
            continue;
        }
        uintptr_t o = v & ~HAZARD_WAITER;
        if (!std::binary_search(newly_set.begin(), newly_set.end(), reinterpret_cast<RObject*>(o))) {
            continue;
        }
        // the release in progress is the one of this publication or of a later one: the scan waits for it, and not
        // for the next ones, which read the set
        unsigned gen = slot.gen.load(std::memory_order_acquire);
        HazardWait& w = hazard_wait();
        std::unique_lock<std::mutex> l(w.lock);
#ifdef DEBUG
        // unlisted after the loop, with the lock held
        DbgHazardWaiter dbg_waiter(w.dbg_waiters, reinterpret_cast<RObject*>(o));
#endif
        while (true) {
            uintptr_t cur = slot.obj.load(std::memory_order_seq_cst);
            if ((cur & ~HAZARD_WAITER) != o || slot.gen.load(std::memory_order_acquire) != gen) {
                break;
            }
            // the flag is set under the lock, so the releasing thread's notification, also under the lock, comes
            // after this thread waits
            if (!(cur & HAZARD_WAITER) && !slot.obj.compare_exchange_strong(cur, cur | HAZARD_WAITER,
                    std::memory_order_seq_cst)) {
                continue;
            }
#ifdef DEBUG
            if (RObject::dbg_hazard_wait_t hook = RObject::dbg_hazard_wait.load(std::memory_order_acquire)) {
                hook(reinterpret_cast<RObject*>(o));
            }
            // listed under the lock before the wait releases it, so q_dbg_wait_hazard_waiters() sees this scan only
            // once it waits on the condition; the watchers are woken once, so that two waiting scans do not keep
            // waking each other
            if (dbg_waiter.list() && w.dbg_watchers) {
                w.cond.notify_all();
            }
#endif
            // the releasing thread holds no lock between its publication and its clear, and runs nothing there that
            // can block it or end it, so the wait ends when that thread is scheduled
            w.cond.wait(l);
        }
    }
    newly_set.clear();
}

#ifdef DEBUG
bool q_dbg_wait_hazard_waiters(const RObject* obj, unsigned n, int timeout_ms) {
    HazardWait& w = hazard_wait();
    std::unique_lock<std::mutex> l(w.lock);
    DbgWatchHelper wh(w.dbg_watchers);
    // a scan lists itself under the lock and releases it only in the wait on the condition
    return w.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [&w, obj, n]() {
        return DbgHazardWaiter::count(w.dbg_waiters, obj) >= n;
    });
}

bool q_dbg_wait_scan_release_waiting(int tid, int timeout_ms) {
    ScanSlot* slot = get_scan_slot(tid);
    if (!slot) {
        return false;
    }
    ScanDoneWait& w = scan_done_wait();
    std::unique_lock<std::mutex> l(w.lock);
    // counted as a waiter of the slot while this waits, also if the wait throws, so that the thread's
    // ScanReleaseWaitHelper wakes this (scan_slot_changed()); the count and the flag are sequentially consistent, so
    // either this sees the flag or the thread sees the count
    slot->waiters.fetch_add(1, std::memory_order_seq_cst);
    ON_BLOCK_EXIT([slot]() { slot->waiters.fetch_sub(1, std::memory_order_relaxed); });
    return w.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [slot]() {
        return slot->release_waiting.load(std::memory_order_seq_cst);
    });
}

bool q_dbg_collector_thread_state(int tid, QoreDbgCollectorThreadState& state) {
    // TID 0 has no scan slot (see get_scan_slot())
    if (tid <= 0 || tid >= MAX_QORE_THREADS) {
        return false;
    }
    {
        ScanDoneWait& w = scan_done_wait();
        std::lock_guard<std::mutex> l(w.lock);
        const ScanSlot& s = scan_slots[tid];
        state.scan = s.scan.load(std::memory_order_seq_cst);
        state.release_waiting = s.release_waiting.load(std::memory_order_seq_cst);
        state.waiters = s.waiters.load(std::memory_order_seq_cst);
        state.wait_tid = s.wait_tid;
        state.wait_scan = s.wait_scan;
    }
    uintptr_t obj = hazard_slots[tid].obj.load(std::memory_order_seq_cst);
    state.hazard_published = (obj & ~HAZARD_WAITER) != 0;
    state.hazard_waiter = (obj & HAZARD_WAITER) != 0;
    {
        std::lock_guard<std::mutex> lg(scan_wait_lock);
        state.scan_wait_registered = scan_waits && scan_waits->count(tid);
    }
    return true;
}
#endif

int RObject::tryFastDeref(bool real) {
    // an object in a recursive set has a collection decision to make
    if (rset.load(std::memory_order_acquire)) {
        return -1;
    }
    // the release is published in the thread's hazard slot; a thread with none (a native thread not registered with
    // Qore, or one whose Qore data is being deleted) releases in the locking path
    RObjectHazardSlot* slot = t_hazard_slot;
    if (!slot) {
        return -1;
    }
    if (real) {
        // the last real reference goes through the lock; see derefRealIntern()
        if (rrefs.load(std::memory_order_relaxed) <= 1) {
            return -1;
        }
        hazard_publish(slot, this);
        // a set committed before the publication is seen here; one committed after it waits for this release; a
        // collection decided with the object in a set is seen as well, and its releases are counted (collect_pending):
        // acquire, so that a set removed after the decision is read with the raised collect_pending
        if (rset.load(std::memory_order_acquire) || collect_pending.load(std::memory_order_relaxed)) {
            hazard_clear(slot);
            return -1;
        }
        int r = rrefs.load(std::memory_order_relaxed);
        do {
            if (r <= 1) {
                hazard_clear(slot);
                return -1;
            }
        } while (!rrefs.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed));
#ifdef DEBUG
        if (dbg_after_fast_real_release_t hook = dbg_after_fast_real_release.load(std::memory_order_acquire)) {
            hook(this);
        }
#endif
        // Real references remained when this one was taken from rrefs, and while they remain, a deferred scan is
        // left to the dereference that releases the last of them.  But their holders can release them before the
        // reference itself is released below: another thread's dereference finds no other real reference left,
        // takes the last one in the locking path (derefRealIntern(), which waits for rset invalidations) and releases
        // its reference there.  This one is then the last reference, and the caller continues as the object's
        // deleter, as for a weak reference.
        int rv = (references.fetch_sub(1, std::memory_order_acq_rel) - 1) ? 1 : 0;
        hazard_clear(slot);
        return rv;
    }
    // a deferred scan is made by the dereference that finds no real reference left; a scan trying the lock of a
    // container of the object's private data is about to make one due if it finds the lock held, after which the
    // thread holding the lock can release it and dereference the object (see private_scan_tries)
    if ((deferred_scan.load(std::memory_order_acquire) || private_scan_tries.load(std::memory_order_seq_cst))
            && !rrefs.load(std::memory_order_acquire)) {
        return -1;
    }
    hazard_publish(slot, this);
    // a set committed before the publication is seen here; one committed after it waits for this release; a
    // collection decided with the object in a set is seen as well, and its releases are counted (collect_pending):
    // acquire, so that a set removed after the decision is read with the raised collect_pending
    if (rset.load(std::memory_order_acquire) || collect_pending.load(std::memory_order_relaxed)) {
        hazard_clear(slot);
        return -1;
    }
#ifdef DEBUG
    // a scan can commit a set for the object between the decision above and the release below, and then waits for
    // this release (RSetHelper::waitHazards()); tests hold the release here
    if (dbg_before_fast_release_t hook = dbg_before_fast_release.load(std::memory_order_acquire)) {
        hook(this);
    }
#endif
    int rv = (references.fetch_sub(1, std::memory_order_acq_rel) - 1) ? 1 : 0;
    hazard_clear(slot);
    return rv;
}

bool RObject::tryDerefNotLast() {
    // the same decisions as those of tryFastDeref() for a reference that is no real reference; see there
    if (rset.load(std::memory_order_acquire)) {
        return false;
    }
    RObjectHazardSlot* slot = t_hazard_slot;
    if (!slot) {
        return false;
    }
    if ((deferred_scan.load(std::memory_order_acquire) || private_scan_tries.load(std::memory_order_seq_cst))
            && !rrefs.load(std::memory_order_acquire)) {
        return false;
    }
    hazard_publish(slot, this);
    if (rset.load(std::memory_order_acquire) || collect_pending.load(std::memory_order_relaxed)) {
        hazard_clear(slot);
        return false;
    }
    int r = references.load(std::memory_order_relaxed);
    do {
        if (r <= 1) {
            hazard_clear(slot);
            return false;
        }
    } while (!references.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed));
    hazard_clear(slot);
    return true;
}

// The objects this thread is currently dereferencing, innermost first.
//
// RObject::derefDone() waits for in-progress dereferences to finish before deleting, so that a
// delete cannot race with another thread that is mid-dereference.  That wait must exclude the
// dereferences this thread owns: a dereference can re-enter the same object on the same thread --
// RSetHelper::releaseHeld() drops the references a scan held on the edges it walked, and running
// those destructors can lead straight back to the object whose dereference started the scan -- and
// waiting for those would be waiting for itself, which no other thread can ever release.
//
// robject_dereference_helper is the only thing that starts and finishes a dereference, and it is
// an RAII object, so entries are pushed and popped in strict LIFO order on each thread.  The list
// is intrusive: each node is a member of the helper that owns the dereference, so this costs no
// allocation on the path of every object dereference and puts no bound on nesting depth.
//
// It must also be a type with a trivial destructor.  Dereferences still run after this thread's
// thread_local destructors have: glibc destroys thread_locals from exit() before running the
// static destructors registered ahead of them, and tearing down the static namespace dereferences
// the objects held by its constants.  A container here was therefore written to after it had been
// destroyed -- a use-after-free on the way out of every process, which a platform that reuses the
// freed block sooner than glibc turns into corruption of whatever took it over.
static thread_local robject_deref_frame* t_deref_inprogress = nullptr;

//! records that this thread has started a dereference of \a o in frame \a f
static void deref_inprogress_push(robject_deref_frame& f, const RObject* o) {
    f.o = o;
    f.next = t_deref_inprogress;
    t_deref_inprogress = &f;
}

//! returns the number of dereferences of \a o that this thread owns
static unsigned deref_inprogress_own(const RObject* o) {
    unsigned rv = 0;
    for (const robject_deref_frame* i = t_deref_inprogress; i; i = i->next) {
        if (i->o == o) {
            ++rv;
        }
    }
    return rv;
}

bool qore_robject_deref_inprogress_on_this_thread(const RObject* o) {
    return deref_inprogress_own(o) > 0;
}

//! records that this thread has finished the dereference owning frame \a f
static void deref_inprogress_pop(robject_deref_frame& f) {
    assert(t_deref_inprogress == &f);
    t_deref_inprogress = f.next;
    f.next = nullptr;
    f.o = nullptr;
}

int RObject::deref(bool real, bool& do_scan, bool& rescan) {
    // the mutex ensures atomicity
    AutoLocker al(rlck);
    if (real) {
        derefRealIntern();
    } else {
        assert(rrefs >= 0);
    }

    // dereference the object and save the resulting value as the return value
    int rv_refs = --references;
    ++locked_releases;

    do_scan = !rrefs;

    if (do_scan) {
        // a scan trying a container's lock may be about to make a scan due (see private_scan_tries); this one is
        // made now instead, and reads the container if its lock has been released
        rescan = deferred_scan.exchange(false) || private_scan_tries.load(std::memory_order_seq_cst);
    } else {
        rescan = false;
    }

    // mark that we have a dereference action in progress; the caller records its frame in the
    // per-thread stack (see t_deref_inprogress), which needs no lock because it is thread-local
    ++ref_inprogress;

    return rv_refs;
}

#ifdef DEBUG
std::atomic<qore_dbg_deref_wait_hook_t> qore_dbg_deref_wait_hook{nullptr};
#endif

void RObject::derefDone(bool del, bool wait_only) {
    AutoLocker al(rlck);
    --ref_inprogress;
    // a waiting thread waits until only its own dereferences remain in progress, which are more than none when its
    // dereference re-entered the object on its own thread (see t_deref_inprogress), so any completed dereference can
    // be the one it waits for: every waiting thread is woken to check.  Waking them only when the count reached zero
    // left a re-entrant waiter waiting for ever once the last dereference of another thread completed
    if (ref_waiting) {
        // the waiters counted before fork() do not exist in this child, and a broadcast to them can wait for ever
        // (glibc): the condition is initialized again instead
        if (forkStale()) {
            repairForkIntern();
        } else {
            // we have to use broadcast here because the condition variable is shared
            rcond.broadcast();
        }
        // a deleting dereference never completes while another deleting dereference waits for it; a dereference
        // that handed the deletion off and waits before releasing a weak reference (wait_only) can wait for the
        // deleting one, which holds its own reference to the object (qore_object_private::takeLastDeleteReference(),
        // takeCollectDeleteReference())
        assert(ref_inprogress || !del || !dbg_del_waiting);
    }
    if (del || wait_only) {
        // either we will delete the object ourselves, or we handed off deletion but still need
        // other in-progress derefs to complete before our caller performs its weak-ref release
        // (otherwise that release can trigger deleteObject() while another thread is mid-deref)
        //
        // only dereferences owned by OTHER threads are waited for: a dereference that re-entered
        // this object on this thread is still on the stack below us and cannot make progress until
        // we return, so waiting for it would deadlock (see t_deref_inprogress)
        unsigned own = deref_inprogress_own(this);
#ifdef DEBUG
        if (ref_inprogress > own) {
            if (qore_dbg_deref_wait_hook_t hook = qore_dbg_deref_wait_hook.load()) {
                hook(getName());
            }
        }
#endif
        while (ref_inprogress > own) {
            // the waiters counted before fork() do not exist in this child; the dereferences in progress of threads
            // that do not exist are not known, and are waited for (see design/fork-handlers.md)
            checkForkIntern();
            ++ref_waiting;
#ifdef DEBUG
            if (del) {
                ++dbg_del_waiting;
            }
            if (dbg_rcond_wait_t hook = dbg_rcond_wait.load(std::memory_order_acquire)) {
                hook(this);
            }
#endif
            rcond.wait(rlck);
#ifdef DEBUG
            if (del) {
                --dbg_del_waiting;
            }
#endif
            --ref_waiting;
        }
    }
}

int RObject::checkDeferScan() {
    {
        AutoLocker al(rlck);
        // if we have a "real reference" (a reference that cannot be recursive), then we delay the scan
        if (!rrefs) {
            // we are making a scan now, so if the deferred_scan flag is set, unset it
            if (deferred_scan)
                deferred_scan = false;
            printd(QRO_LVL, "RObject::checkDeferScan() this: %p (%s) rrefs: %d scan OK\n", this, getName(),
                rrefs.load());
            return 0;
        }
        printd(QRO_LVL, "RObject::checkDeferScan() this: %p (%s) rrefs: %d deferring scan (already deferred: %d)\n",
            this, getName(), rrefs.load(), (int)deferred_scan.load());
        deferred_scan = true;
        // A scan started at another object reaches this one and assigns it a recursive set even while rrefs > 0,
        // so a set can be attached between one deferred scan and the next.  The graph has just changed again, so
        // a set recorded here no longer describes it and has to go, however many scans were deferred before:
        // returning early because deferred_scan was already set leaves such a set, and the rcount it recorded, in
        // place for the life of the object, and RSet::canDelete() then reads rcount != references as a live
        // reference from outside the set for ever.
        if (!rset.load(std::memory_order_relaxed))
            return -1;
        // otherwise we need to mark the rset stale and ensure that rrefs does not go to zero until this is done:
        // the dereference that releases the last real reference makes the deferred scan, which must find the
        // mark in place; the invalidations counted before fork() are dropped first (repairForkIntern())
        checkForkIntern();
        ++rref_wait;
    }
#ifdef DEBUG
    if (dbg_invalidation_t hook = dbg_invalidation.load(std::memory_order_acquire)) {
        hook(this);
    }
#endif

    // The set is kept, marked stale, rather than invalidated: a stale set is never collected and its counts are
    // not trusted until the deferred scan has confirmed or replaced it (RSet::canDelete()), which is all that
    // discarding it achieved, and the deferred scan can then confirm it in place instead of building an
    // identical one.  See design/dgc.md, "The rrefs deferral".
    markRSetStale();
    AutoLocker al(rlck);
    // more than one thread can be invalidating at once, so the real references may only be released once the
    // last of them has finished
    assert(rref_wait);
    --rref_wait;
    // made current before the count was raised above, by this thread, which does not call fork() in between
    assert(!forkStale());
    if (!rref_wait && rref_waiting)
        rcond.broadcast();

    return -1;
}

void RObject::clearRSetClosed() {
    assert(rml.checkRSectionExclusive());
    RSet* rs = rclosed.load(std::memory_order_relaxed);
    if (rs) {
        // the object holds a reference to the set, which its rsection keeps in place
        assert(rs == rset.load(std::memory_order_relaxed));
        rs->clearClosed();
    }
}

void RObject::markRSetStale() {
    QoreAutoVarRWWriteLocker al(rml);
    RSet* rs = rset.load(std::memory_order_relaxed);
    if (rs) {
        rs->markStale();
        // a scan started elsewhere must enter the set again: its counts describe the graph before the change
        clearRSetClosed();
    }
}

// a thread tries the lock of one container of an object at a time; see RObject::private_scan_tries
static_assert(MAX_QORE_THREADS < 65536, "RObject::private_scan_tries cannot count a try by every thread");

void RObject::privateScanContended() {
#ifdef DEBUG
    // tests hold the scan here: the thread holding the container's lock can release it and dereference the object
    // before the mark below is made
    if (dbg_scan_contended_t hook = dbg_scan_contended.load(std::memory_order_acquire)) {
        hook(this);
    }
#endif
    // the set this scan records for the object, if any, does not count the container's edges: it is not trusted until
    // a scan has read them (RSet::edgesUnchangedSinceScan())
    edgesAdded();
    // the dereference that made this scan took the scan due at the object: the next one that finds no real reference
    // scans again, and reads the container once its lock has been released
    AutoLocker al(rlck);
    deferred_scan = true;
}

bool RObject::deferScanToPinnedMember() {
    if (q_disable_gc || !rset.load(std::memory_order_acquire) || rrefs.load(std::memory_order_relaxed)) {
        return false;
    }
    RObject* pin;
    {
        // the rsection keeps the object's set in place while a member is found; the member is held with a weak
        // reference after it is released
        QoreSafeRSectionReadLocker sl(rml);
        // an rsection held by a thread that does not exist in this child of fork() is never released: nothing is
        // deferred, and the caller's scan fails
        if (!sl.acquireRSection()) {
            return false;
        }
        RSet* rs = rset.load(std::memory_order_relaxed);
        if (!rs) {
            return false;
        }
        pin = rs->findPinnedMember(this);
    }
    if (!pin) {
        return false;
    }
    // checks the real references again under the member's lock: if its last one has just gone, nothing is deferred
    // and the caller scans
    bool deferred = pin->checkDeferScan() != 0;
    pin->tDeref();
    return deferred;
}

bool RObject::hasInValidSet(const RObject& o) {
    // the rsection keeps this object's set in place, and so alive, while it is read (#6792)
    QoreSafeRSectionReadLocker sl(rml);
    // an rsection held by a thread that does not exist in this child of fork() is never released: the set cannot be
    // read, and the caller scans the object, as for one in no valid set
    if (!sl.acquireRSection()) {
        return false;
    }
    RSet* rs = rset.load(std::memory_order_relaxed);
    return rs && rs == o.rset.load(std::memory_order_acquire) && rs->active() && !rs->isStale();
}

RObject* RSet::findPinnedMember(RObject* exclude) {
    if (lockedByVanishedThread()) {
        return nullptr;
    }
    QoreAutoRWReadLocker al(rwl);
    if (!valid) {
        return nullptr;
    }
    int8_t eligible = pin_eligible.load(std::memory_order_relaxed);
    if (eligible < 0) {
        eligible = 1;
        for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
            if ((*i)->valuesCanChangeWithoutScan()) {
                eligible = 0;
                break;
            }
        }
        pin_eligible.store(eligible, std::memory_order_relaxed);
    }
    if (!eligible) {
        return nullptr;
    }
    RObject* p = pinned.load(std::memory_order_relaxed);
    if (p && p != exclude && p->rrefs.load(std::memory_order_relaxed) > 0) {
        p->tRef();
        return p;
    }
    for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
        if (*i != exclude && (*i)->rrefs.load(std::memory_order_relaxed) > 0) {
            pinned.store(*i, std::memory_order_relaxed);
            (*i)->tRef();
            return *i;
        }
    }
    return nullptr;
}

bool RObject::removeInvalidateRSetIfNotValid() {
    QoreAutoVarRWWriteLocker al(rml);
    return removeInvalidateRSetInternIfNotValid();
}

void RObject::removeInvalidateRSet(RSetOrphans& keep) {
    QoreAutoVarRWWriteLocker al(rml);
    removeInvalidateRSetIntern(keep);
}

void RObject::removeInvalidateRSetIntern() {
    assert(rml.checkRSectionExclusive());
    RSet* rs = rset.load(std::memory_order_relaxed);
    if (rs) {
        // invalidating the rset removes the weak references to all contained objects
        rs->invalidateDeref();
        rcount = 0;
        // published last with release ordering, so that a dereference that reads a null set with acquire
        // ordering never sees the rcount that went with the set just released
        rset.store(nullptr, std::memory_order_release);
    }
}

void RObject::removeInvalidateRSetIntern(RSetOrphans& keep) {
    assert(rml.checkRSectionExclusive());
    assert(keep.empty());
    RSet* rs = rset.load(std::memory_order_relaxed);
    if (rs) {
        // invalidating the rset hands the weak references to the other members to the caller, which rechecks them
        // (see RSetOrphans), unless another thread invalidated it first
        rs->invalidateDerefKeep(keep, this);
        rcount = 0;
        // as in removeInvalidateRSetIntern()
        rset.store(nullptr, std::memory_order_release);
    }
}

void RSet::invalidateDerefKeep(RSetOrphans& keep, RObject* except) {
    if (lockedByVanishedThread()) {
        return;
    }
    bool del = false;
    {
        QoreAutoRWWriteLocker al(rwl);
        if (valid) {
            invalidateInternKeep(&keep, except);
            valid = false;
        }
        assert(acnt > 0);
        del = !--acnt;
    }
    if (del) {
        delete this;
    }
}

void RSet::invalidateInternKeep(RSetOrphans* keep, RObject* except) {
    // without memory for a set larger than the inline buffer, the set's weak references are released as when no
    // recheck is made
    if (keep->reserve(size())) {
        keep->old = this;
        invalidateInternImpl<true>(keep, except);
    } else {
        invalidateIntern();
    }
}

bool RSetOrphans::reserve(size_t n) noexcept {
    assert(!count && members == inline_members);
    if (n <= InlineMembers) {
        return true;
    }
    RObject** m = new (std::nothrow) RObject*[n];
    if (!m) {
        return false;
    }
    members = m;
    return true;
}

RSetOrphans::~RSetOrphans() {
    for (size_t i = 0; i < count; ++i) {
        members[i]->tDeref();
    }
    if (members != inline_members) {
        delete[] members;
    }
}

namespace {
//! Releases the weak references to the members that RSetOrphans::recheck() rechecks, whatever a recheck does
class RSetOrphanRefs {
public:
    RSetOrphanRefs(RObject** members, size_t count) : members(members), count(count) {
    }

    ~RSetOrphanRefs() {
        for (size_t i = 0; i < count; ++i) {
            members[i]->tDeref();
        }
    }

    RSetOrphanRefs(const RSetOrphanRefs&) = delete;
    RSetOrphanRefs& operator=(const RSetOrphanRefs&) = delete;

    RObject** const members;
    const size_t count;
};
}

void RSetOrphans::recheckIntern(ExceptionSink* xsink) {
    assert(count);
    // the members are taken first, so that nothing is released twice
    RSetOrphanRefs refs(members, count);
    count = 0;
    const RSet* rs = old;
    old = nullptr;
    for (size_t i = 0; i < refs.count; ++i) {
        refs.members[i]->recheckInvalidatedSet(rs, xsink);
    }
}

void RObject::recheckInvalidatedSet(const RSet* old_rs, ExceptionSink* xsink) {
    // a member that has been rescanned since has a set of its own (or none), and one with real references is
    // rescanned by the release of the last of them; a set freed and allocated again at the same address only costs a
    // recheck that decides nothing
    if (rset.load(std::memory_order_acquire) != old_rs || rrefs.load(std::memory_order_acquire)) {
        return;
    }
    {
        // the count of recursive references is read in the rsection, as a dereference reads it
        QoreSafeRSectionReadLocker sl(rml);
        if (!sl.acquireRSection()) {
            return;
        }
        // a member with references from outside the set is rechecked by the release of the last of them, which
        // finds the set invalid and rescans
        if (rset.load(std::memory_order_relaxed) != old_rs || rrefs.load(std::memory_order_acquire)
                || references.load(std::memory_order_acquire) > rcount) {
            return;
        }
    }
    // a temporary reference is released like any other reference, which finds the set invalid, rescans and collects
    // what is garbage; it is only taken if the object still has references, which dereferences can release with no
    // lock (tryFastDeref()), so the test and the increment are one compare-and-swap, as in
    // RSetHelper::recheckOrphans()
    int r = references.load(std::memory_order_relaxed);
    while (r > 0) {
        if (references.compare_exchange_weak(r, r + 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            releaseCycleReference(xsink);
            return;
        }
    }
}

namespace {
//! A list, hash, closure or reference whose outside references prevent the collection of its recursive set
struct NodeWatch {
    // the set, which removes the watch when it is invalidated
    const RSet* rset;
    // a member of the set, whose dereference rechecks the set, with a weak reference
    RObject* rep;
    // the number of references to the node held by the members of the set
    int internal;
};

// the watches are found by the address of the node, which the set keeps allocated with a weak reference; a counter
// per bucket of addresses avoids taking the lock for a node that cannot be watched
constexpr size_t NodeWatchBuckets = 4096;
std::atomic<unsigned> node_watch_buckets[NodeWatchBuckets];
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> node_watch_lock_storage;
std::mutex& node_watch_lock = node_watch_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const AbstractQoreNode*, NodeWatch>> node_watches_storage;
std::unordered_map<const AbstractQoreNode*, NodeWatch>& node_watches = node_watches_storage.value;
QoreNeverDestroyed<QoreForkStdMutex> node_watch_fork_handler(node_watch_lock, QFLR_LEAF, "node_watches");

size_t node_watch_bucket(const AbstractQoreNode* n) {
    uint64_t v = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(n));
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdULL;
    v ^= v >> 33;
    return static_cast<size_t>(v & (NodeWatchBuckets - 1));
}

// called with node_watch_lock held; returns the member with its weak reference, which the caller releases
RObject* erase_node_watch(std::unordered_map<const AbstractQoreNode*, NodeWatch>::iterator i) {
    RObject* rep = i->second.rep;
    --node_watch_buckets[node_watch_bucket(i->first)];
    --qore_dgc_node_watch_count;
    node_watches.erase(i);
    return rep;
}

// Allocation-free intrusive retry list for objects whose DGC scan, decision, or watch registration failed due to
// persistent OOM (protected by node_watch_lock; qore#9057).
//
// Transient OOM is retried once immediately on the last external release; under persistent OOM (two consecutive
// allocation failures), the object is enqueued here so collection occurs on the next QoreObject::customDeref(),
// ClosureVarValue::deref(), non-final watchable-container release (qore_dgc_node_dereferenced()), or qore_cleanup()
// once memory is available again.
RObject* dgc_retry_head = nullptr;
// Allocation-free intrusive list of pre-allocated held-node batches deferred by RSetHelper::releaseHeld() when
// xsink == nullptr and allocating a local ExceptionSink fails under OOM (protected by node_watch_lock; qore#9728).
DgcDeferredNodeBatch* dgc_deferred_nodes_head = nullptr;
thread_local bool draining_dgc_retry = false;

void qore_dgc_enqueue_deferred_nodes(DgcDeferredNodeBatch* batch) noexcept {
    assert(batch);
    std::lock_guard<std::mutex> al(node_watch_lock);
    batch->next = dgc_deferred_nodes_head;
    dgc_deferred_nodes_head = batch;
    qore_dgc_retry_count.fetch_add(1, std::memory_order_release);
    qore_dgc_node_watch_count.fetch_add(1, std::memory_order_release);
}

void qore_dgc_enqueue_retry_locked(RObject* obj) noexcept {
    assert(obj);
    if (obj->dgc_retry_queued) {
        return;
    }
    obj->dgc_retry_queued = true;
    obj->dgc_retry_next = dgc_retry_head;
    dgc_retry_head = obj;
    obj->tRef();
    qore_dgc_retry_count.fetch_add(1, std::memory_order_release);
    // Also bump qore_dgc_node_watch_count so AbstractQoreNode::deref() on a watchable container enters
    // qore_dgc_node_dereferenced() and drains this retry list even when node_watches.emplace() failed
    qore_dgc_node_watch_count.fetch_add(1, std::memory_order_release);
}

void qore_dgc_enqueue_retry(RObject* obj) noexcept {
    std::lock_guard<std::mutex> al(node_watch_lock);
    qore_dgc_enqueue_retry_locked(obj);
}

//! Watches a node of a recursive set that has references from outside the set
/** Called with the set's read lock held.
*/
void qore_dgc_watch_node(AbstractQoreNode* n, const RSet* rs, RObject* rep, int internal) {
    RObject* old_rep = nullptr;
    {
        std::lock_guard<std::mutex> al(node_watch_lock);
        auto i = node_watches.find(n);
        if (i != node_watches.end()) {
            if (i->second.rset == rs) {
                return;
            }
            // the node's previous set has been replaced without being invalidated
            old_rep = erase_node_watch(i);
        }
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            node_watches.emplace(n, NodeWatch{rs, rep, internal});
            rep->tRef();
            ++node_watch_buckets[node_watch_bucket(n)];
            ++qore_dgc_node_watch_count;
        } catch (const std::bad_alloc&) {
            // cannot install node watch on OOM; enqueue rep on the allocation-free intrusive retry list so the
            // external node release triggers qore_dgc_node_dereferenced() and drains/rechecks rep (qore#9057)
            qore_dgc_enqueue_retry_locked(rep);
        }
    }
    if (old_rep) {
        old_rep->tDeref();
    }
}

//! Removes the watch of a node of a set that is being invalidated
void qore_dgc_unwatch_node(const AbstractQoreNode* n, const RSet* rs) {
    if (!node_watch_buckets[node_watch_bucket(n)].load(std::memory_order_relaxed)) {
        return;
    }
    RObject* rep;
    {
        std::lock_guard<std::mutex> al(node_watch_lock);
        auto i = node_watches.find(n);
        if (i == node_watches.end() || i->second.rset != rs) {
            return;
        }
        rep = erase_node_watch(i);
    }
    rep->tDeref();
}

void qore_dgc_node_weak_ref(AbstractQoreNode* n) {
    switch (n->getType()) {
        case NT_LIST:
            static_cast<QoreListNode*>(n)->weakRef();
            break;
        case NT_HASH:
            static_cast<QoreHashNode*>(n)->weakRef();
            break;
        case NT_RUNTIME_CLOSURE:
            static_cast<QoreClosureBase*>(n)->weakRef();
            break;
        case NT_FUNCREF:
            static_cast<ResolvedCallReferenceNode*>(n)->weakRef();
            break;
        case NT_REFERENCE:
            lvalue_ref::weakRef(static_cast<ReferenceNode*>(n));
            break;
        default:
            assert(false);
    }
}

void qore_dgc_node_weak_deref(AbstractQoreNode* n) {
    switch (n->getType()) {
        case NT_LIST:
            static_cast<QoreListNode*>(n)->weakDeref();
            break;
        case NT_HASH:
            static_cast<QoreHashNode*>(n)->weakDeref();
            break;
        case NT_RUNTIME_CLOSURE:
            static_cast<QoreClosureBase*>(n)->weakDeref();
            break;
        case NT_FUNCREF:
            static_cast<ResolvedCallReferenceNode*>(n)->weakDeref();
            break;
        case NT_REFERENCE:
            lvalue_ref::weakDeref(static_cast<ReferenceNode*>(n));
            break;
        default:
            assert(false);
    }
}
}

std::atomic<unsigned> qore_dgc_node_watch_count{0};
std::atomic<size_t> qore_dgc_retry_count{0};

#ifdef DEBUG
namespace {
thread_local const RObject* dbg_drain_watch_target = nullptr;
thread_local bool dbg_drain_watch_active = false;
thread_local bool dbg_drain_target_deleted = false;
thread_local bool dbg_drain_ran = false;
thread_local bool dbg_drain_saw_deleted = false;
}

void qore_dbg_dgc_enqueue_retry(RObject* obj) noexcept {
    qore_dgc_enqueue_retry(obj);
}

size_t qore_dbg_dgc_retry_count() noexcept {
    return qore_dgc_retry_count.load(std::memory_order_acquire);
}

void qore_dbg_dgc_watch_drain_order(const RObject* target) noexcept {
    dbg_drain_watch_target = target;
    dbg_drain_watch_active = (target != nullptr);
    dbg_drain_target_deleted = false;
    dbg_drain_ran = false;
    dbg_drain_saw_deleted = false;
}

void qore_dbg_dgc_drain_order_result(bool& drain_ran, bool& deleted_before_drain) noexcept {
    drain_ran = dbg_drain_ran;
    deleted_before_drain = dbg_drain_saw_deleted;
    dbg_drain_watch_target = nullptr;
    dbg_drain_watch_active = false;
}

void qore_dbg_dgc_note_tderef_delete(const RObject* obj) noexcept {
    if (dbg_drain_watch_active && obj == dbg_drain_watch_target) {
        dbg_drain_target_deleted = true;
        dbg_drain_watch_target = nullptr;
    }
}
#endif

void qore_dgc_drain_retry_list(ExceptionSink* xsink) {
    if (!qore_dgc_retry_count.load(std::memory_order_acquire) || draining_dgc_retry) {
        return;
    }
#ifdef DEBUG
    if (dbg_drain_watch_active && !dbg_drain_ran) {
        dbg_drain_ran = true;
        dbg_drain_saw_deleted = dbg_drain_target_deleted;
    }
#endif
    draining_dgc_retry = true;
    ON_BLOCK_EXIT([&]() { draining_dgc_retry = false; });

    // Only allocate a fallback ExceptionSink when the caller passed nullptr (e.g. qore_cleanup()),
    // and do so once before popping any retry entry.  If allocation fails, leave every entry
    // queued for a subsequent drain rather than popping an entry and leaking its references
    // (qore#9652).
    std::optional<ExceptionSink> tmp_sink;
    ExceptionSink* sink = xsink;
    if (!sink) {
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            tmp_sink.emplace();
        } catch (const std::bad_alloc&) {
            return;
        }
        sink = &*tmp_sink;
    }

    // Drain any deferred held-node batches queued when releaseHeld() could not allocate a local ExceptionSink
    // under OOM (qore#9728)
    while (true) {
        DgcDeferredNodeBatch* batch = nullptr;
        {
            std::lock_guard<std::mutex> al(node_watch_lock);
            if (!dgc_deferred_nodes_head) {
                break;
            }
            batch = dgc_deferred_nodes_head;
            dgc_deferred_nodes_head = batch->next;
            batch->next = nullptr;
            qore_dgc_retry_count.fetch_sub(1, std::memory_order_release);
            qore_dgc_node_watch_count.fetch_sub(1, std::memory_order_release);
        }
        std::unique_ptr<DgcDeferredNodeBatch> holder(batch);
        for (AbstractQoreNode* n : holder->nodes) {
            n->deref(sink);
        }
    }

    size_t budget = qore_dgc_retry_count.load(std::memory_order_acquire);
    while (budget--) {
        RObject* o = nullptr;
        {
            std::lock_guard<std::mutex> al(node_watch_lock);
            if (!dgc_retry_head) {
                break;
            }
            o = dgc_retry_head;
            dgc_retry_head = o->dgc_retry_next;
            o->dgc_retry_next = nullptr;
            o->dgc_retry_queued = false;
            qore_dgc_retry_count.fetch_sub(1, std::memory_order_release);
            qore_dgc_node_watch_count.fetch_sub(1, std::memory_order_release);
        }
        // Always release the retry-list weak reference (tRef) even if anything below throws (qore#9652)
        ON_BLOCK_EXIT_OBJ(*o, &RObject::tDeref);
        bool valid = false;
        int r = o->references.load(std::memory_order_relaxed);
        while (r > 0) {
            if (o->references.compare_exchange_weak(r, r + 1, std::memory_order_acq_rel,
                    std::memory_order_relaxed)) {
                valid = true;
                break;
            }
        }
        if (valid) {
            o->releaseCycleReference(sink);
        }
    }
}

void qore_dgc_node_dereferenced(AbstractQoreNode* n, ExceptionSink* xsink) {
    // Under persistent OOM, if qore_dgc_watch_node() failed to register a container-mediated cycle's external
    // container, the last external release of that cycle can be a non-final deref (e.g. refcount 2 -> 1) of a
    // watchable container with no QoreObject::customDeref() running.  Draining here while qore_dgc_retry_count > 0
    // ensures such cycles are collected at the next release or qore_cleanup() once memory returns; node_watch_lock is
    // released before releaseCycleReference(), and draining_dgc_retry prevents reentrant drains (qore#9057).
    if (qore_dgc_retry_count.load(std::memory_order_acquire)) {
        qore_dgc_drain_retry_list(xsink);
    }
    // the node is only accessed if it is watched, as the caller no longer holds a reference to it
    if (!node_watch_buckets[node_watch_bucket(n)].load(std::memory_order_relaxed)) {
        return;
    }
    RObject* rep;
    {
        std::lock_guard<std::mutex> al(node_watch_lock);
        auto i = node_watches.find(n);
        if (i == node_watches.end()) {
            return;
        }
        // the set keeps the node allocated while it is watched
        if (n->reference_count() > i->second.internal) {
            return;
        }
        rep = erase_node_watch(i);
    }
    // Always release the watch's weak reference (tRef) even if fallback ExceptionSink allocation fails (qore#9652)
    ON_BLOCK_EXIT_OBJ(*rep, &RObject::tDeref);

    std::optional<ExceptionSink> tmp_sink;
    ExceptionSink* sink = xsink;
    if (!sink) {
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            tmp_sink.emplace();
        } catch (const std::bad_alloc&) {
            // Re-queue rep on the allocation-free intrusive retry list so the next drain rechecks it (qore#9652)
            qore_dgc_enqueue_retry(rep);
            return;
        }
        sink = &*tmp_sink;
    }

    // a temporary reference to the member is released like any other reference, which rechecks its set; it is
    // only taken if the member still has references, and dereferences can release them with no lock
    // (RObject::tryFastDeref()), so the test and the increment are one compare-and-swap
    bool valid = false;
    {
        int r = rep->references.load(std::memory_order_relaxed);
        while (r > 0) {
            if (rep->references.compare_exchange_weak(r, r + 1, std::memory_order_acq_rel,
                    std::memory_order_relaxed)) {
                valid = true;
                break;
            }
        }
    }
    if (valid) {
        rep->releaseCycleReference(sink);
    }
}

RSet::~RSet() {
    //printd(5, "RSet::~RSet() this: %p (acnt: %d)\n", this, acnt);
    assert(!acnt);
    releaseNodes();
}

void RSet::clearClosed() {
    if (lockedByVanishedThread()) {
        return;
    }
    QoreAutoRWReadLocker al(rwl);
    if (!valid) {
        return;
    }
    bool was_closed = false;
    for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
        if ((*i)->rclosed.exchange(nullptr, std::memory_order_relaxed)) {
            was_closed = true;
        }
    }
    // the regions that depend on the set being closed are no longer current
    if (was_closed) {
        RRegion::closedSetLeft();
    }
}

void RSet::addNode(AbstractQoreNode* n, int internal) {
    assert(!acnt);
#ifdef DEBUG
    qore_dbg_dgc_alloc_fail_point();
#endif
    nodes.push_back(SetNode{n, internal});
    qore_dgc_node_weak_ref(n);
}

void RSet::releaseNodes() {
    for (const SetNode& n : nodes) {
        qore_dgc_unwatch_node(n.node, this);
        qore_dgc_node_weak_deref(n.node);
    }
    nodes.clear();
}

#ifdef DEBUG
void RSet::dbg() {
    QoreAutoRWReadLocker al(rwl);

    printd(0, "RSet::dbg() this: %p valid: %d ssize: %d size: %d\n", this, (int)valid, (int)set.size(), (int)size());
    for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
        printd(0, " + %p '%s' rcount: %d refs: %d\n", *i, (*i)->getName(), (int)(*i)->rcount, (int)(*i)->refs());
    }
}
#endif

std::atomic<unsigned> RSet::untracked_edge_epoch{0};
std::atomic<uint64_t> RRegion::invalidations{1};

bool RSet::keepNeedsRescan(bool rescanned) const {
    // A dereference that has already rescanned the set once trusts it: an edge added by another thread since
    // then leaves the set marked for the next dereference, and rescanning here until other threads stop adding
    // edges would not terminate while they do not.
    return !rescanned && !edgesUnchangedSinceScan();
}

bool RSet::removalsUnchangedSinceScan() const {
    for (rset_t::const_iterator i = set.begin(), e = set.end(); i != e; ++i) {
        if (!(*i)->removalsUnchangedSinceScan()) {
            return false;
        }
    }
    return true;
}

bool RSet::edgesUnchangedSinceScan() const {
    if (scan_epoch.load(std::memory_order_relaxed) != untracked_edge_epoch.load(std::memory_order_seq_cst)) {
        return false;
    }
    for (rset_t::const_iterator i = set.begin(), e = set.end(); i != e; ++i) {
        if (!(*i)->edgesUnchangedSinceScan()) {
            return false;
        }
    }
    return true;
}

// if we return 1, the rset has been invalidated already
int RSet::canDelete(int ref_copy, int rcount, bool rescanned, RObject& initiator, RSetDerefHelper& cleanup,
        int* decided, unsigned* releases) {
    printd(QRO_LVL, "RSet::canDelete() this: %p valid: %d\n", this, (int)valid);

    if (q_disable_gc)
        return 0;

    // Another reference operation superseded this dereference's snapshot. A rescan records the current
    // reference count, so comparing it with the old ref_copy would request the same rescan forever.
    int refs;
    if (releases) {
        // the count and the releases of the locking path are read together, as RObject::deref() writes them: the
        // dereference that deletes the set compares the count when it marks the object with this one, plus the
        // releases made since, which are all made in the locking path from now on (RObject::collect_pending)
        AutoLocker al(initiator.rlck);
        refs = initiator.refs();
        *releases = initiator.locked_releases;
    } else {
        refs = initiator.refs();
    }
    if (ref_copy != refs) {
        // A reference taken since the snapshot is still held, and its release finds this set and decides then; with
        // no reference left, the dereference that released the last one deletes the object.
        if (refs > ref_copy || !refs) {
            return 0;
        }
        // References released since the snapshot: a release made while the object had no set took the lock-free
        // path and decided nothing (RObject::tryFastDeref()), so this dereference decides, with the count as it is
        // now.  A release made in the locking path decides as well: the object is deleted by the dereference that
        // marks it in its destructor (qore_object_private::customDeref()), and a closure-bound variable by the one
        // that claims its collection (RObject::claimCollection()).  See design/dgc.md, "A count superseded by a
        // release that decided nothing".
        ref_copy = refs;
    }
    if (decided) {
        *decided = ref_copy;
    }

    // checked first: such a set can also have been left invalid, and a rescan asked for here could not replace it
    if (lockedByVanishedThread()) {
        return 0;
    }

    if (!valid)
        return -1;

    // a scan of a member was deferred after a change: the set is kept until that scan is made (markStale())
    if (isStale()) {
        return 0;
    }

    bool need_rescan = false;
    {
        QoreAutoRWReadLocker al(rwl);
        if (!valid)
            return -1;

        // rcount > refs means a reference that the scan counted as internal has been released: an intra-rset
        // edge was removed (e.g., a hash or data-member cleared) without decrementing the target's rcount, or a
        // container of a member gave up a value after the scan read it, which the scan records as it found it
        // (RSetHelper::countInternalReferences()).  rcount is stale and the rset must be rescanned before any
        // collection decision can be made.
        // Without this rescan, a genuinely collectable cycle can be silently
        // stranded forever once any in-cycle ref drops.
        if (ref_copy < rcount) {
            need_rescan = true;
        } else if (ref_copy != rcount) {
            // ref_copy > rcount: the triggering object has references from outside the set -- unless the set has
            // gained an edge between its members since it was scanned, which the counts do not include and which
            // looks like one from outside.  A reference the scan counted that has gone since does not matter:
            // it only makes the true number of references from outside larger than the one read here.
            if (keepNeedsRescan(rescanned)) {
                need_rescan = true;
            } else {
                return 0;
            }
        } else {
            for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
                // no locking needed: if there are no external references, no external changes can be made
                if (!(*i)->isValid())
                    return 0;
                // a member whose rsection or write lock a thread that does not exist in this child of fork() holds
                // cannot be deleted: its locks are never released, and that thread could have been changing the set
                // (qore#8345); the set is kept, and is not collectable in this process
                if ((*i)->rml.heldByVanishedThread()) {
                    printd(QRO_LVL, "RSet::canDelete() this: %p graph obj %p '%s' is locked by a thread that does not "
                        "exist in this process; keeping the set\n", this, *i, (*i)->getName());
                    return 0;
                }
                int r = (*i)->refs();
                if ((*i)->rcount > r) {
                    // stale rcount — rset needs rescan
                    need_rescan = true;
                    break;
                }
                if ((*i)->rcount != r) {
                    printd(QRO_LVL, "RSet::canDelete() this: %p cannot delete graph obj %p '%s' rcount: %d "
                        "refs: %d\n", this, *i, (*i)->getName(), (*i)->rcount, r);
                    // rcount < refs means a reference from outside the set, as for the triggering object above
                    if (keepNeedsRescan(rescanned)) {
                        need_rescan = true;
                        break;
                    }
                    return 0;
                }
                printd(QRO_LVL, "RSet::canDelete() this: %p can delete graph obj %p '%s' rcount: %d refs: %d\n",
                    this, *i, (*i)->getName(), (*i)->rcount, r);
            }
            // a list, hash, closure or reference in the set can also be held from outside the set
            if (!need_rescan) {
                for (const SetNode& n : nodes) {
                    int r = n.node->reference_count();
                    if (r > n.internal) {
                        // releasing the outside reference does not dereference any member, so a release that
                        // leaves only the set's references rechecks the set
                        qore_dgc_watch_node(n.node, this, *begin(), n.internal);
                        // a reference released before the watch was registered did not recheck the set
                        r = n.node->reference_count();
                        if (r > n.internal) {
                            printd(QRO_LVL, "RSet::canDelete() this: %p cannot delete graph node %p (%s) internal: "
                                "%d refs: %d\n", this, n.node, get_type_name(n.node), n.internal, r);
                            // a reference from a member added since the scan is not in n.internal either
                            if (keepNeedsRescan(rescanned)) {
                                need_rescan = true;
                                break;
                            }
                            return 0;
                        }
                    }
                    if (r < n.internal) {
                        // a reference counted by the scan has been released
                        need_rescan = true;
                        break;
                    }
                }
            }
            // Every reference is one the scan counted as internal, but a container of a member may have handed a
            // value out since the scan: the caller holds the reference the container held, so the count is the
            // same while the reference is now from outside the set.  Collecting the set would delete objects that
            // the caller still uses; the rescan finds the graph as it is.  See RObject::remove_gen.
            if (!need_rescan && !removalsUnchangedSinceScan()) {
                printd(QRO_LVL, "RSet::canDelete() this: %p a member handed out a value since the scan; "
                    "rescanning\n", this);
                need_rescan = true;
            }
        }
    }

    if (need_rescan) {
        // Ask the caller to rescan, and leave the set in place: the scan recomputes the components from the
        // live graph, and when they are the ones already recorded it confirms the set and records the
        // reference count it saw, which is all this verdict was missing.  Throwing the set away first would
        // make that scan build an identical one, and because evaluating an object into an lvalue holds a
        // temporary reference that is released after the scan has recorded its count, the next dereference
        // asks for the same rescan again: one assignment of an object in a cycle cost five walks of the
        // graph and four discarded sets.  A scan that finds the graph really has changed replaces the set
        // as it always did.
        return -1;
    }

    // invalidate the rset
    QoreAutoRWWriteLocker al(rwl);
    if (!valid)
        return -1;

    // The other members and the nodes are recorded with their counts, so that a reference that another thread takes
    // to one of them since the decision (through a weak reference) keeps the set: the dereference checks them before
    // it makes the collection (RSetDerefHelper::referencedSinceDecision(), qore#7556).  With nodes, the members are
    // also retained before the set's weak references are dropped; the initiating object is already protected by its
    // dereference helper.  Cleanup runs outside the r-section and rset locks, after its destructor.
    bool alloc_failed = false;
    if (!cleanup.recordDecision(*this, initiator, &alloc_failed)) {
        if (alloc_failed) {
            // Persistent OOM: leave this valid set in place and enqueue initiator on the allocation-free intrusive
            // retry list so a later dereference, node release, or cleanup collects the cycle (qore#9057)
            qore_dgc_enqueue_retry(&initiator);
            return 0;
        }
        return -1;
    }
    invalidateIntern();

    printd(QRO_LVL, "RSet::canDelete() this: %p can delete all objects in graph\n", this);
    return 1;
}

robject_dereference_helper::robject_dereference_helper(RObject* obj, bool real)
        : robject_dereference_helper(obj, real, false) {
}

robject_dereference_helper::robject_dereference_helper(RObject* obj, bool real, bool released_last) : o(obj) {
#ifdef DEBUG
    ++deref_locked_count;
#endif
    if (released_last) {
        // RObject::tryFastDeref() released the last reference: a weak one, or a real one whose other real references
        // were released in the locking path meanwhile (rrefs can be non-zero again here in either case, when a method
        // call has taken a reference since).  Register the dereference in progress so that derefDone() makes the
        // deletion wait for the dereferences of other threads that still use the object.
        // They registered in the same critical section in which they released their references, and they
        // released them before this one reached zero, so taking rlck here orders this after them.
        AutoLocker al(obj->rlck);
        ++obj->ref_inprogress;
        refs = 0;
        do_scan = !obj->rrefs;
        deferred_scan = false;
    } else {
        refs = obj->deref(real, do_scan, deferred_scan);
    }
    del = !refs;
    // record the dereference this object now has in progress, so that a nested dereference of the
    // same object on this thread does not wait for it (see t_deref_inprogress)
    deref_inprogress_push(frame, obj);
}

robject_dereference_helper::~robject_dereference_helper() {
    // this dereference is finished as far as the wait in derefDone() is concerned: what it waits
    // for is the dereferences still below us on this thread's stack, and those of other threads
    assert(frame.o == o);
    deref_inprogress_pop(frame);

    // if finalDeref() handed off deletion, we do not claim deleter status (avoids the
    // waiter-vs-deleter assertion in derefDone), and we wait for other in-progress derefs to
    // finish only if we make the qo->tDeref() below, otherwise tDeref() can race with a
    // concurrent deref and trigger deleteObject() while another thread is mid-access.  A
    // dereference that decided to collect the object while references remained (willDelete())
    // and found another thread deleting it releases nothing here, so it does not wait: two
    // dereferences can decide to collect the same object (RSet::canDelete()), and the one that
    // deletes it reaches derefDone() only after the destructor; a waiting dereference that is
    // not the deleter would then see the deleter finish last, which derefDone() asserts never happens
    o->derefDone(del && !handed_off, handed_off && !refs);

    // A dereference that finds the object already deleted or being deleted releases the object's base weak
    // reference only if it released the last reference itself: that release is owed by exactly one dereference,
    // the one that takes the count to zero once the object is deleted.  A dereference that decided to collect the
    // object (willDelete()) while references remained, and then found another thread deleting it, owes nothing: the
    // references it counted as recursive are released later, and the last of them releases the base reference;
    // releasing it here as well freed the object while those dereferences still used it.
    if (qo && !refs) {
#ifdef DEBUG
        qo->dbgReleaseZeroCountWeakRef();
#endif
        qo->tDeref();
    }
}

bool RSetHelper::checkNode(AbstractQoreNode* n) {
    if (!needs_scan(n)) {
        return false;
    }

    NodeKind kind;
    switch (n->getType()) {
        case NT_OBJECT:
            return checkNode(*qore_object_private::get(*static_cast<QoreObject*>(n)));
        case NT_LIST:
            kind = NodeKind::List;
            break;
        case NT_HASH:
            kind = NodeKind::Hash;
            break;
        case NT_RUNTIME_CLOSURE:
            kind = NodeKind::Closure;
            break;
        case NT_FUNCREF:
            kind = NodeKind::BoundCallback;
            break;
        case NT_REFERENCE:
            kind = NodeKind::Reference;
            break;
        default:
            return false;
    }

    assert(current >= 0);
    // a value held already cannot have been freed and replaced by another at the same address;
    // push_back first (amortized geometric growth) and roll back on held.insert() throw so a bad_alloc never leaves
    // an unheld entry in held across an OOM rollback and retry (qore#9057)
    if (hold_edges && !held.count(n)) {
        if (!xsink && !held_nodes_batch) {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            held_nodes_batch = std::make_unique<DgcDeferredNodeBatch>();
        }
#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        held_nodes.push_back(n);
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            held.insert(n);
        } catch (...) {
            held_nodes.pop_back();
            throw;
        }
        n->ref();
    }
    edges.push_back(ScanEdge{current, -1, n, kind});
    return false;
}

bool RSetHelper::checkNode(RObject& robj) {
    assert(current >= 0);
    // An object of a current closed region is not entered: nothing in the region can reach this scan's root, so no
    // cycle through the root can pass through it, and what it reaches is already known.  The edge is recorded as
    // entering the region, which lets the component holding it be part of a new region in turn.  An object in the
    // root's own component of the root's region is entered: the root's region can be current when the scan is a
    // rescan rather than a write, and the root's component has to be walked to find its cycles.  See RRegion.
    int comp = -1;
    RRegion* r = robj.getRegionRef(comp);
    if (r) {
        ON_BLOCK_EXIT(RRegion::deref, r);
        bool skip = !(r == root_region && comp == root_region_comp) && regionCurrent(r);
        if (skip) {
            printd(QRO_LVL, "RSetHelper::checkNode() obj %p '%s' is in current closed region %p; not entering it\n",
                &robj, robj.getName(), r);
            // region_memo holds a reference to the region
            region_edges.emplace_back(current, r);
            // the component holding the edge references a node outside it, so it is not closed
            nodes[current].refs_skipped = true;
            return false;
        }
    }
    // Nothing in a closed recursive set references a node outside that set, so the set cannot become part of a
    // larger cycle and the scan does not enter it: the reference is recorded as leaving the scanned graph, which
    // keeps the component holding it from being closed itself.  The set that the scan started in is always
    // entered - that set is the one being recalculated, and a mutation of any of its nodes starts a scan there.
    RSet* closed = robj.rclosed.load(std::memory_order_relaxed);
    if (closed && closed != root_rset) {
        printd(QRO_LVL, "RSetHelper::checkNode() obj %p '%s' is in closed rset %p; not entering it\n", &robj,
            robj.getName(), closed);
        // the component is not closed, but can be part of a closed region as long as this object stays in a
        // closed set; see RRegion::closed_deps
        nodes[current].refs_skipped = true;
#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        closed_edges.emplace_back(current, &robj);
        robj.tRef();
        return false;
    }
    // push_back first (amortized geometric growth) and roll back on held.insert() throw so a bad_alloc never leaves
    // an unheld entry in held across an OOM rollback and retry (qore#9057)
    if (hold_edges && !held.count(&robj)) {
#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        held_objects.push_back(&robj);
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            held.insert(&robj);
        } catch (...) {
            held_objects.pop_back();
            throw;
        }
        robj.tRef();
    }
    edges.push_back(ScanEdge{current, -1, &robj, NodeKind::Object});
    return false;
}

int RSetHelper::getNode(void* ptr, NodeKind kind, bool& lock_error) {
    if (acct) {
        ++acct_nodes;
    }
    auto i = node_map.find(ptr);
    if (i != node_map.end()) {
        return i->second;
    }

    if (kind != NodeKind::Object) {
        int id = static_cast<int>(nodes.size());
        nodes.emplace_back(ptr, kind);
        node_map.emplace(ptr, id);
        return id;
    }

    RObject& obj = *static_cast<RObject*>(ptr);
    // an rsection held by this thread before the scan is not released by the scan
    bool had_lock = obj.rml.hasRSectionLock();
    // a pass that changes nothing only needs the graph to hold still, so it shares the rsection with other
    // scans; a pass that has to change a recursive set takes it to itself
    bool shared = false;
    int rc = exclusive
        ? obj.rml.tryRSectionLockNotifyWaitRead(&notifier, scan_id)
        : obj.rml.tryRSectionLockSharedNotifyWaitRead(&notifier, shared, scan_id);
    if (rc) {
        printd(QRO_LVL, "RSetHelper::getNode() obj %p '%s' cannot enter rsection: rsection tid: %d\n", &obj,
            obj.getName(), obj.rml.rSectionTid());
        // the failed lock registered the notification that the constructor's retry waits for
        retry_notified = true;
        wait_on = obj.getName() ? obj.getName() : "<unknown>";
        lock_error = true;
        return -1;
    }
    bool locked_here = false;
    if (!had_lock) {
        inccnt();
        locked_here = true;
    }
    // if an allocation throws before this object is recorded in nodes, release the rsection acquired above so
    // rollback() sees a balanced lcnt (qore#9057)
    ON_BLOCK_EXIT([&]() {
        if (locked_here) {
            if (shared) {
                obj.rml.rSectionUnlockShared();
            } else {
                obj.rml.rSectionUnlock();
            }
            deccnt();
        }
    });

    // do not scan invalid objects or objects being deleted
    if (!obj.isValid()) {
        if (locked_here) {
            locked_here = false;
            if (shared) {
                obj.rml.rSectionUnlockShared();
            } else {
                obj.rml.rSectionUnlock();
            }
            deccnt();
        }
        node_map.emplace(ptr, -1);
        return -1;
    }

#ifdef DEBUG
    ++scan_object_count;
    qore_dbg_dgc_alloc_fail_point();
#endif
    int id = static_cast<int>(nodes.size());
    nodes.emplace_back(ptr, kind);
    ScanNode& n = nodes.back();
    n.unlock = !had_lock;
    n.unlock_shared = shared;
    locked_here = false;
    // an object that cannot reference other objects is not part of any cycle
    n.leaf = !obj.needsScan(true);
    // an object whose private data container can be changed without a scan cannot be part of a closed set
    n.open = obj.valuesCanChangeWithoutScan();
    node_map.emplace(ptr, id);
    printd(QRO_LVL, "RSetHelper::getNode() + adding obj %p '%s' (leaf: %d)\n", &obj, obj.getName(), n.leaf);
    return id;
}

//! While it exists, no other thread changes the list or hash that the scan reads through a weak reference, and the scan
//! holds the values that its edges lead to; it does nothing for a container that no weak reference designates
/** RSetHelper::checkNode() runs no code and takes no lock that a thread holds while it waits for this one
*/
class RSetHelper::WeakContainerEdges {
public:
    DLLLOCAL WeakContainerEdges(RSetHelper& rsh, const AbstractQoreNode* n)
            : guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst) && qore_weak_designated_container(n)) {
        if (guard.isLocked()) {
            held.emplace(rsh);
        }
    }

private:
    QoreWeakReadGuard guard;
    std::optional<RSetHeldEdgeHelper> held;
};

void RSetHelper::startNode(int id) {
    {
        ScanNode& n = nodes[id];
        n.index = n.lowlink = next_index++;
        n.on_stack = true;
    }
    stack.push_back(id);

    size_t begin = edges.size();
    current = id;
    const ScanNode& n = nodes[id];
    switch (n.kind) {
        case NodeKind::Object:
            // read before the edges are followed: an edge added after this leaves the generation different from
            // the one the set records, whether or not this scan sees the edge
            nodes[id].edge_gen = static_cast<RObject*>(n.ptr)->edge_gen.load(std::memory_order_seq_cst);
            // and so is the removal generation: a value handed out after this is one the scan may have counted
            nodes[id].remove_gen = static_cast<RObject*>(n.ptr)->remove_gen.load(std::memory_order_seq_cst);
            if (!n.leaf) {
                static_cast<RObject*>(n.ptr)->scanMembers(*this);
            }
            break;

        case NodeKind::List: {
            // the list cannot be changed: it is shared, or its only holder is locked or cannot be changed itself; one
            // that weak references designate is not changed while its edges are read, and the scan holds what they lead
            // to, as another thread can remove it from the list afterwards (qore#9670)
            WeakContainerEdges weak(*this, static_cast<AbstractQoreNode*>(n.ptr));
            ListIterator li(static_cast<QoreListNode*>(n.ptr));
            while (li.next()) {
                QoreValue v = li.getValue();
                // an opaque reference ('@=') is not an edge the collector may follow
                if (v.hasNode() && !v.isOpaque()) {
                    checkNode(v.getInternalNode());
                }
            }
            break;
        }

        case NodeKind::Hash: {
            // as for a list
            WeakContainerEdges weak(*this, static_cast<AbstractQoreNode*>(n.ptr));
            HashIterator hi(static_cast<QoreHashNode*>(n.ptr));
            while (hi.next()) {
                QoreValue v = hi.get();
                // an opaque reference ('@=') is not an edge the collector may follow
                if (v.hasNode() && !v.isOpaque()) {
                    checkNode(v.getInternalNode());
                }
            }
            break;
        }

        case NodeKind::Closure: {
            // the closure's object is referenced weakly
            const cvar_map_t& cmap = static_cast<QoreClosureBase*>(n.ptr)->getMap();
            for (cvar_map_t::const_iterator i = cmap.begin(), e = cmap.end(); i != e; ++i) {
                // a variable that cannot contain an object or closure, also not through a container, is not scanned
                if (i->second->needsScan(true)) {
                    checkNode(*i->second);
                }
            }
            break;
        }

        case NodeKind::Reference:
            lvalue_ref::get(static_cast<ReferenceNode*>(n.ptr))->scanReference(*this);
            break;
        case NodeKind::BoundCallback: {
            // a sandbox-bound callback, or the value of a reference to a pseudo-method (issue #995)
            const AbstractQoreNode* held = qore_get_call_reference_scan_node(static_cast<AbstractQoreNode*>(n.ptr));
            if (held) {
                checkNode(const_cast<AbstractQoreNode*>(held));
            }
            break;
        }
    }
    current = -1;

    frames.push_back(ScanFrame{id, begin, edges.size()});
}

bool RSetHelper::scan(RObject& root) {
    bool lock_error = false;
    int root_id = getNode(&root, NodeKind::Object, lock_error);
    if (lock_error) {
        return true;
    }
    if (root_id < 0) {
        return false;
    }
    root_obj = &root;
    // the object's rsection is held, so its recursive set cannot be replaced while the scan runs
    root_rset = root.rset;
    // referenced: a scan committing in shared mode can replace the root's region while this one runs
    root_region = root.getRegionRef(root_region_comp);
    // before any edge is followed; see RSet::edgesUnchangedSinceScan()
    scan_epoch = RSet::untracked_edge_epoch.load(std::memory_order_seq_cst);

#ifdef DEBUG
    if (dbg_root_locked_t hook = dbg_root_locked.load(std::memory_order_acquire)) {
        hook(root);
    }
#endif

    // Tarjan's strongly connected components algorithm with an explicit stack, as the graph can be deeper than the
    // thread's stack allows
    startNode(root_id);
    while (!frames.empty()) {
        ScanFrame& frame = frames.back();
        if (frame.next < frame.end) {
            size_t ei = frame.next++;
#ifdef DEBUG
            ++scan_edge_count;
#endif
            int from = frame.node;
            // the frame and edge references are invalid after a node is started
            int to = getNode(edges[ei].target, edges[ei].kind, lock_error);
            if (lock_error) {
                return true;
            }
            edges[ei].to = to;
            if (to < 0) {
                // the target is not scanned, so the source's component is not closed
                nodes[from].open = true;
                continue;
            }
            if (nodes[to].index < 0) {
                startNode(to);
            } else if (nodes[to].on_stack && nodes[to].index < nodes[from].lowlink) {
                nodes[from].lowlink = nodes[to].index;
            }
            continue;
        }

        int id = frame.node;
        frames.pop_back();
        if (nodes[id].lowlink == nodes[id].index) {
            // the node is the root of a component
            int component = static_cast<int>(component_size.size());
            unsigned size = 0;
            bool has_object = false;
            while (true) {
                int w = stack.back();
                stack.pop_back();
                ScanNode& n = nodes[w];
                n.on_stack = false;
                n.component = component;
                has_object |= n.kind == NodeKind::Object;
                ++size;
                if (w == id) {
                    break;
                }
            }
            component_size.push_back(size);
            // containers that only reference each other are not made a recursive set: a set is made of objects and
            // closure-bound variables, whose dereferences decide its collection
            component_cyclic.push_back(size > 1 && has_object);
        }
        if (!frames.empty()) {
            int parent = frames.back().node;
            if (nodes[id].lowlink < nodes[parent].lowlink) {
                nodes[parent].lowlink = nodes[id].lowlink;
            }
        }
    }
    assert(stack.empty());

#ifdef DEBUG
    if (dbg_root_locked_t hook = dbg_scan_walked.load(std::memory_order_acquire)) {
        hook(root);
    }
#endif

    countInternalReferences();
    findClosedComponents();
    findUnchangedComponents();
    changed = false;
    for (char unchanged : component_unchanged) {
        if (!unchanged) {
            changed = true;
            break;
        }
    }
    if (changed && !exclusive) {
        // the scan has to assign a recursive set, which needs the rsection of every object it enters to
        // itself; the caller starts the scan over in exclusive mode
        need_exclusive = true;
        return false;
    }
    return prepareCommit();
}

void RSetHelper::countInternalReferences() {
    // a reference is internal if its holder is in the same component; an object that references itself forms a cycle,
    // while a container that does is no recursive set by itself (see scan())
    for (const ScanEdge& e : edges) {
        if (e.to < 0 || nodes[e.from].component != nodes[e.to].component) {
            continue;
        }
        if (e.from == e.to && nodes[e.to].kind == NodeKind::Object) {
            component_cyclic[nodes[e.to].component] = true;
        }
    }
    for (const ScanEdge& e : edges) {
        if (e.to >= 0 && nodes[e.from].component == nodes[e.to].component
            && component_cyclic[nodes[e.to].component]) {
            ++nodes[e.to].internal;
        }
    }

    // Every internal reference is held by a node of the component, but a node can have fewer references than the
    // scan counted as internal when a container in the private data of a member gave a value up after the scan had
    // read the container's values: the scan reads them under the container's lock and follows them after releasing
    // it, and another thread can take the value or have the container release it meanwhile, which can also leave the
    // value with no reference at all while it is being deleted.  The container marks its object before the value can
    // be released (RObject::edgesRemoved()), so that member's removal generation is no longer the one this scan read
    // before following its edges (ScanNode::remove_gen); the count is read first, so a released value is always seen
    // with its mark.  The component is still made a recursive set: the commit records the removal generation this
    // scan read, so RSet::canDelete() never collects the set with these counts - it finds a count above the
    // references or a member that gave up a value since the scan (RSet::removalsUnchangedSinceScan()), and rescans.
    // Making no set instead left the objects of the component, which are still a cycle when the container keeps
    // other values that reference it, in no recursive set, so they were not collected until a later write scanned
    // them again.  See design/dgc.md, "Values handed out by a container".
    std::vector<char> removed_checked, removed_since_scan;
    for (const ScanNode& n : nodes) {
        if (n.component < 0 || !component_cyclic[n.component]) {
            continue;
        }
        int refs = n.kind == NodeKind::Object
            ? static_cast<RObject*>(n.ptr)->refs()
            : static_cast<AbstractQoreNode*>(n.ptr)->reference_count();
        if (n.internal <= refs) {
            continue;
        }
        if (removed_checked.empty()) {
            removed_checked.assign(component_size.size(), 0);
            removed_since_scan.assign(component_size.size(), 0);
        }
        if (!removed_checked[n.component]) {
            removed_checked[n.component] = 1;
            for (const ScanNode& m : nodes) {
                if (m.kind == NodeKind::Object && m.component == n.component
                    && static_cast<RObject*>(m.ptr)->remove_gen.load(std::memory_order_seq_cst) != m.remove_gen) {
                    removed_since_scan[n.component] = 1;
                    break;
                }
            }
        }
        if (removed_since_scan[n.component]) {
            printd(5, "RSetHelper::countInternalReferences() node %p kind %d has %d internal references and %d "
                "references; a member gave up a value since the scan read it\n", n.ptr, static_cast<int>(n.kind),
                n.internal, refs);
            continue;
        }
        // Every other reference counted as internal is held by a node that cannot release it while the scan holds
        // the rsections of the component's objects, as the commit asserts for the sets it makes; a count that no
        // removal explains is a defect of the scan, and the component is not made a set, which could be collected
        // while its nodes are in use
        printd(5, "RSetHelper::countInternalReferences() node %p kind %d has %d internal references and %d references "
            "with no value given up since the scan; not making a recursive set\n", n.ptr, static_cast<int>(n.kind),
            n.internal, refs);
        assert(false);
        component_cyclic[n.component] = false;
    }
}

void RSetHelper::findClosedComponents() {
    // A component is closed when every reference held by its nodes points at a node of the same component.  Such
    // a component is a complete region of the graph: no scan that reaches it from outside can find a cycle
    // through it, so the objects of the recursive set it becomes are not scanned again until one of its nodes
    // changes and takes the set out of the closed state; see design/dgc.md.
    component_closed.assign(component_size.size(), 1);
    for (const ScanEdge& e : edges) {
        if (e.to < 0 || nodes[e.from].component != nodes[e.to].component) {
            component_closed[nodes[e.from].component] = 0;
        }
    }
    // a node that references an object the scan did not enter, or whose values can change without a scan,
    // keeps its component open
    for (const ScanNode& n : nodes) {
        if (n.open || n.refs_skipped) {
            component_closed[n.component] = 0;
        }
    }
}

void RSetHelper::findUnchangedComponents() {
    // A scan that finds exactly the recursive sets that are already in place has nothing to record.  Replacing
    // a set with an identical one releases and retakes a weak reference to every member, drops and re-registers
    // the watches of its nodes, and makes every scan a writer of every object it entered; keeping the set makes
    // a scan of an unchanged graph free of writes apart from the scan generation.
    size_t ncomp = component_size.size();
    component_unchanged.assign(ncomp, 1);
    std::vector<RSet*> comp_rset(ncomp, nullptr);
    std::vector<size_t> comp_objects(ncomp, 0), comp_nodes(ncomp, 0);

    for (const ScanNode& n : nodes) {
        int c = n.component;
        if (n.kind != NodeKind::Object) {
            ++comp_nodes[c];
            continue;
        }
        ++comp_objects[c];
        if (!component_unchanged[c]) {
            continue;
        }
        RObject* obj = static_cast<RObject*>(n.ptr);
        if (!component_cyclic[c]) {
            // the scan assigns no set to the objects of a component without a cycle
            if (obj->rset.load(std::memory_order_relaxed)) {
                component_unchanged[c] = 0;
            }
            continue;
        }
        RSet* rs = obj->rset.load(std::memory_order_relaxed);
        if (!rs || !rs->active() || obj->rcount != n.internal
            || obj->rclosed.load(std::memory_order_relaxed) != (component_closed[c] ? rs : nullptr)) {
            component_unchanged[c] = 0;
            continue;
        }
        if (!comp_rset[c]) {
            comp_rset[c] = rs;
        } else if (comp_rset[c] != rs) {
            component_unchanged[c] = 0;
        }
    }

    // the set must have exactly the objects and nodes that the scan found, with the same internal counts
    for (size_t c = 0; c < ncomp; ++c) {
        if (!component_unchanged[c] || !component_cyclic[c]) {
            continue;
        }
        RSet* rs = comp_rset[c];
        if (!rs || rs->size() != comp_objects[c] || rs->nodeCount() != comp_nodes[c]
            || !matchesComponent(*rs, static_cast<int>(c))) {
            component_unchanged[c] = 0;
        }
    }
}

bool RSetHelper::matchesComponent(RSet& rs, int component) {
    // The set cannot be invalidated here: every path that invalidates it needs the rsection or the write lock
    // of one of its objects, and the scan holds the rsection of all of them.  The counts are compared by the
    // caller, so finding each of the set's members and nodes in the component proves that the two are equal.
    for (rset_t::iterator i = rs.begin(), e = rs.end(); i != e; ++i) {
        auto ni = node_map.find(*i);
        if (ni == node_map.end() || ni->second < 0) {
            return false;
        }
        const ScanNode& n = nodes[ni->second];
        if (n.kind != NodeKind::Object || n.component != component) {
            return false;
        }
    }
    for (auto i = rs.nodeBegin(), e = rs.nodeEnd(); i != e; ++i) {
        auto ni = node_map.find(i->node);
        if (ni == node_map.end() || ni->second < 0) {
            return false;
        }
        const ScanNode& n = nodes[ni->second];
        if (n.kind == NodeKind::Object || n.component != component || n.internal != i->internal) {
            return false;
        }
    }
    return true;
}

bool RSetHelper::prepareCommit() {
    int tid = q_gettid();
    for (const ScanNode& n : nodes) {
        // an object that is no longer in a cycle loses its set too: commit() assigns it none, and the members of
        // that set that the scan did not reach have to be handled like those of a replaced set
        if (n.kind != NodeKind::Object) {
            continue;
        }
        if (component_unchanged[n.component]) {
            // the set is kept, so its members are not locked for an invalidation that will not happen
            continue;
        }
        RObject* obj = static_cast<RObject*>(n.ptr);
        // the members of the object's current set that were not scanned are locked until the set is replaced
        RSet* ors = obj->rset.load(std::memory_order_relaxed);
        if (ors && removeInvalidate(ors, tid)) {
            return true;
        }
    }
    return false;
}

bool RSetHelper::removeInvalidate(RSet* ors, int tid) {
    if (tr_invalidate.find(ors) != tr_invalidate.end()) {
        return false;
    }

    // get a list of objects to be invalidated; release any locks not yet transferred to tr_out if an allocation throws
    // (qore#9057)
    rvec_t rovec;
    size_t transferred = 0;
    ON_BLOCK_EXIT([&]() {
        for (size_t i = transferred; i < rovec.size(); ++i) {
            rovec[i]->rml.rSectionUnlock();
            deccnt();
        }
    });

    if (ors->lockedByVanishedThread()) {
        return false;
    }

    {
        QoreAutoRWReadLocker al(ors->rwl);

        if (!ors->active())
            return false;

#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        rovec.reserve(ors->size());

        // first grab all rsection locks
        for (rset_t::iterator ri = ors->begin(), re = ors->end(); ri != re; ++ri) {
            // if we already have the rsection lock, then ignore; already processed (either scanned or in tr_out)
            if ((*ri)->rml.hasRSectionLock(tid))
                continue;

            if ((*ri)->rml.tryRSectionLockNotifyWaitRead(&notifier, scan_id)) {
                printd(QRO_LVL, "RSetHelper::removeInvalidate() obj %p '%s' cannot enter rsection: tid: %d\n", *ri,
                    (*ri)->getName(), (*ri)->rml.rSectionTid());

                // the failed lock registered the notification that the constructor's retry waits for
                retry_notified = true;
                wait_on = (*ri)->getName() ? (*ri)->getName() : "<unknown>";

                // ON_BLOCK_EXIT releases all rsection locks in rovec
                return true;
            }
            inccnt();

            // check object status; do not scan invalid objects or objects being deleted
            if (!(*ri)->isValid()) {
                (*ri)->rml.rSectionUnlock();
                deccnt();
                continue;
            }

            rovec.push_back(*ri);
        }
    }

    // invalidate old rset when transaction is committed
    tr_invalidate.insert(ors);

    for (unsigned i = 0; i < rovec.size(); ++i) {
        assert(rovec[i]->rml.hasRSectionLock());
        assert(rovec[i]->rset.load(std::memory_order_relaxed) == ors);
#ifdef DEBUG
        qore_dbg_dgc_alloc_fail_point();
#endif
        tr_out.insert(rovec[i]);
        transferred = i + 1;
    }

    return false;
}

class RScanHelper {
public:
    RObject& obj;
    int rcycle;

    DLLLOCAL RScanHelper(RObject& o) : obj(o), rcycle(o.rcycle.load()) {
        acquire();
    }

    DLLLOCAL ~RScanHelper() {
        release();
    }

    //! Takes the object's scan lock, waiting for a scan of the object in another thread to give it up
    DLLLOCAL void acquire() {
        AutoLocker al(obj.rlck);
        while (obj.rscan) {
            // only when the scan lock is held: a scan of a thread that does not exist in this child of fork() never
            // gives it up; its rsections are dropped (shared) or make this scan fail (exclusive), so the lock is taken
            // over (qore#8349)
            if (qore_tid_vanished(obj.rscan)) {
                printd(QRO_LVL, "RScanHelper::acquire() obj %p '%s' scan lock held by TID %d, which does not exist "
                    "in this process; taking it over\n", &obj, obj.getName(), obj.rscan);
                break;
            }
            // the waiters counted before fork() do not exist in this child; see RObject::repairForkIntern()
            obj.checkForkIntern();
            ++obj.rwaiting;
#ifdef DEBUG
            if (RObject::dbg_rcond_wait_t hook = RObject::dbg_rcond_wait.load(std::memory_order_acquire)) {
                hook(&obj);
            }
#endif
            obj.rcond.wait(obj.rlck);
            --obj.rwaiting;
        }
        obj.rscan = q_gettid();
    }

    //! Gives up the object's scan lock
    DLLLOCAL void release() {
        AutoLocker al(obj.rlck);
        assert(obj.rscan == q_gettid());
        // we have to use broadcast here because the condition variable is shared; the waiters counted before fork()
        // do not exist in this child, and a broadcast to them can wait for ever (glibc), so the condition is
        // initialized again instead
        if (obj.rwaiting) {
            if (obj.forkStale()) {
                obj.repairForkIntern();
            } else {
                obj.rcond.broadcast();
            }
        }
        obj.rscan = 0;
    }

    //! Returns true if this object still has to be scanned, false if another thread has scanned it since
    /** The generation is sampled before the scan lock is acquired, so this reports scans committed by
        other threads both while waiting for the scan lock and while waiting for a conflicting
        transaction to finish.
    */
    DLLLOCAL bool needScan() const {
        return rcycle == obj.rcycle;
    }
};

//! Gives up a scan's scan lock while it exists, and takes it again when it is destroyed
/** Used while a scan waits for a lock to be released by something other than a scan: that holder can be waiting
    for the scan lock itself - a thread that held a write lock or an rsection when its own scan of the same object
    started - so a scan that kept the scan lock while waiting would wait for that thread while the thread waited for
    it.  See design/dgc.md, "A scan that waits holds no lock".
*/
class RScanReleaseHelper {
public:
    DLLLOCAL RScanReleaseHelper(RScanHelper& rsh) : rsh(rsh) {
        rsh.release();
    }

    DLLLOCAL ~RScanReleaseHelper() {
        rsh.acquire();
    }

private:
    RScanHelper& rsh;
};

RSetHelper::RSetHelper(RObject& obj, ExceptionSink* xsink, const QoreRemovedValueTracker* write_removed)
        : xsink(xsink), write_removed(write_removed) {
    if (q_disable_gc) {
        return;
    }

    // accounts this scan when QORE_SCAN_STATS is set; see design/dgc.md "Diagnosing scan contention"
    ScanAcctHelper sah(acct, acct_nodes, acct_unsealed, obj);

    // if the scan should be deferred
    if (obj.checkDeferScan()) {
        scan_deferred = true;
        sah.setOutcome(ScanOutcome::Deferred);
        return;
    }

    printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p %s) ENTER\n", this, &obj, obj.getName());

    // a scan that changes nothing shares the rsection of the objects it enters with other scans; guessing
    // that from the last scan made here avoids walking the graph twice when it does have to change a set
    exclusive = obj.scan_wrote.load(std::memory_order_relaxed);

    // A scan that confirms the set this one would walk advances this object's scan generation from now on, so that
    // this one does not walk the set again once it has waited; counted before the generation is sampled, as a commit
    // made after the sample is one that this scan can use.  See RObject::scan_awaiting.
    ScanAwaitHelper await(obj);

    RScanHelper rsh(obj);

    // The scan lock serializes scans of this object, so threads that arrive while a scan is in flight
    // wait here; by the time they acquire it, that scan has committed and recalculated this object's
    // recursive set, and rescanning would only repeat the work.  Skipping it is not just an
    // optimization: a scan locks the r-section of every object it reaches, so a redundant scan makes
    // every other scan in flight that reaches any of those objects abort and restart.  When many
    // threads dereference the same object - every accepted connection releasing a local that holds a
    // shared server object, for example - the restarts stop converging and no scan finishes at all.
    // This is the same generation check made below after waiting for a conflicting transaction.
    if (!rsh.needScan()) {
        printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p: %s) ALREADY SCANNED IN ANOTHER THREAD\n", this,
            &obj, obj.getName());
        sah.setOutcome(ScanOutcome::Already);
        scan_skipped = true;
        return;
    }

    // the rsections this scan takes exclusively record it, so that a scan colliding with it waits for it to complete;
    // a thread with no scan slot cannot be waited for, nor wait for a scan, so its scan has no number, and its
    // collisions, and those of the scans colliding with it, are waited for until the lock is released
    if (get_scan_slot(q_gettid())) {
        scan_id = scan_id_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    ScanRunHelper run(scan_id);

    for (int oom_attempt = 0; ; ++oom_attempt) {
        try {
            while (true) {
                if (scan(obj)) {
                    // The retry below only makes progress because it waits until the scan this pass collided with
                    // completes, or until the owner of the lock this pass could not take releases it.  A pass abandoned
                    // without registering either has nothing to wait for, so this loop would spin at 100% CPU forever,
                    // walking the graph from scratch every time, producing no output and never completing - a shape that
                    // is indistinguishable from a slow compile from outside the process.
                    assert(retry_notified);
#ifdef DEBUG
                    ++rset_restart_count;
#endif
                    ++abandoned;
                    uint64_t pass_nodes = nodes.size();
                    rollback();
                    sah.restarted();
                    if (notifier.owner_vanished) {
                        // the lock is held by a thread that does not exist in this child of fork(), which never releases it
                        // nor completes its scan: waiting would never end, and retrying would collide again at once
                        // (qore#8345).  Nothing was committed, so the graph is not collectable; see failed().
                        printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p: %s) '%s' is held by TID %d, which does not "
                            "exist in this process; the scan fails\n", this, &obj, obj.getName(), wait_on.c_str(),
                            notifier.owner_tid);
                        notifier.owner_vanished = false;
                        scan_failed = true;
                        sah.setOutcome(ScanOutcome::Failed);
                        return;
                    }
                    // wait for foreign transaction to finish if necessary; the wait is registered while it lasts, so that a
                    // thread parked here can be traced to the object and the thread it waits for
                    {
                        uint64_t wait_start = sah.enabled() ? scan_acct_now_ns() : 0;
                        bool scan_wait = notifier.owner_scan != 0;
                        ScanWaitHelper swh(obj, wait_on, notifier.owner_tid, scan_wait, abandoned, pass_nodes);
                        if (scan_wait) {
                            // The pass collided with another scan: wait until that scan has completed, not until it
                            // releases the rsection, which it also does when it rolls back to wait in turn.  A scan
                            // that waited for the release restarted beside the scan it collided with, and scans of one
                            // graph from different roots that kept doing that never completed.  The wait is not made
                            // when it would close a cycle; the scans of the cycle wait and hold nothing, so this one
                            // starts over at once.
                            wait_scan_complete(notifier.owner_tid, notifier.owner_scan, scan_id);
                        } else {
                            // The lock is held by something other than a scan, which can be waiting for a thread that
                            // waits for this scan, so the scans waiting for this one stop waiting meanwhile, and this
                            // scan gives up its scan lock, which that holder can be waiting for too; the scan lock is
                            // taken again before the generation is checked below, so a scan of this object made
                            // meanwhile is used
                            ScanReleaseWaitHelper rwh;
                            RScanReleaseHelper rrh(rsh);
                            notifier.wait();
                        }
                        if (sah.enabled()) {
                            sah.addWait(scan_acct_now_ns() - wait_start);
                        }
                    }

                    if (!rsh.needScan()) {
                        printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p: %s) TRANSACTION COMPLETE IN ANOTHER THREAD\n",
                            this, &obj, obj.getName());
                        sah.setOutcome(ScanOutcome::Already);
                        scan_skipped = true;
                        return;
                    }
                    printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p: %s) RESTARTING TRANSACTION: %d\n", this, &obj,
                        obj.getName(), obj.rcycle.load());
                    continue;
                }

                if (need_exclusive) {
                    // the pass in shared mode found a recursive set that it has to change; nothing was changed, so
                    // the scan simply starts over with the rsections it needs for that
                    printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p: %s) RESTARTING WITH EXCLUSIVE RSECTIONS\n",
                        this, &obj, obj.getName());
                    rollback(false);
                    exclusive = true;
                    sah.restartedExclusive();
                    continue;
                }

                break;
            }

            commit();
            break;
        } catch (const std::bad_alloc&) {
            // release every rsection and scan resource cleanly without letting std::bad_alloc escape a noexcept
            // destructor path (qore#9057)
            rollback(false);
            if (oom_attempt == 0) {
                // Retry once immediately on transient OOM so the last external release collects an unreachable cycle
                continue;
            }
            // Persistent OOM: mark a deferred scan due on obj and enqueue obj on the allocation-free intrusive retry
            // list so a later dereference, node release, or cleanup collects the cycle when memory returns
            {
                AutoLocker al(obj.rlck);
                obj.deferred_scan = true;
            }
            qore_dgc_enqueue_retry(&obj);
            scan_failed = true;
            sah.setOutcome(ScanOutcome::Failed);
            return;
        }
    }

    // record what this scan had to do, so the next scan started here picks the mode that fits
    obj.scan_wrote.store(changed, std::memory_order_relaxed);

    // the scans waiting for this one can use its result now; they are released before the wait below, which is for
    // releases made by other threads, one of which could be waiting for this scan
    run.done();

    // the lock-free releases of objects that this commit put in a set, which read no set, land before any verdict is
    // made with their counts
    waitHazards();

    printd(QRO_LVL, "RSetHelper::RSetHelper() this: %p (%p) EXIT\n", this, &obj);
}

RSetHelper::~RSetHelper() {
    assert(!lcnt);
    releaseRegionState();
    releaseHeld();
    recheckOrphans();
}

void RSetHelper::releaseRegionState() {
    for (auto& i : region_memo) {
        RRegion::deref(i.first);
    }
    region_memo.clear();
    region_edges.clear();
    for (auto& e : closed_edges) {
        e.second->tDeref();
    }
    closed_edges.clear();
    if (root_region) {
        RRegion::deref(root_region);
        root_region = nullptr;
    }
    root_region_comp = -1;
}

bool RSetHelper::regionCurrent(RRegion* r) {
    auto mi = region_memo.find(r);
    if (mi != region_memo.end()) {
        return mi->second;
    }
    // read before anything that decides whether a region is current, so that an event made after this cannot be
    // missed by a region recorded as current below; see RRegion::invalidations
    uint64_t gen = RRegion::invalidations.load(std::memory_order_seq_cst);
    unsigned epoch = RSet::untracked_edge_epoch.load(std::memory_order_seq_cst);
    // records a decision; the memo takes its own reference (insert before ref so OOM does not leak x)
    auto decide = [&](RRegion* x, bool current) {
        region_memo.emplace(x, current ? 1 : 0);
        x->ref();
        if (current) {
            x->current_at.store(gen, std::memory_order_release);
        }
        return current;
    };
    // decides the regions that need no traversal; -1 if the region's dependencies have to be checked
    auto shallow = [&](RRegion* x) -> int {
        auto i = region_memo.find(x);
        if (i != region_memo.end()) {
            return i->second;
        }
        if (x->invalid.load(std::memory_order_seq_cst) || x->epoch != epoch) {
            return decide(x, false) ? 1 : 0;
        }
        // found current since the last event that could have changed it: its dependencies are current too
        if (x->current_at.load(std::memory_order_acquire) == gen) {
            return decide(x, true) ? 1 : 0;
        }
        // a closed set the region reaches that is no longer closed can now reach anything
        for (RObject* o : x->closed_deps) {
            if (!o->rclosed.load(std::memory_order_acquire)) {
                return decide(x, false) ? 1 : 0;
            }
        }
        if (x->deps.empty()) {
            return decide(x, true) ? 1 : 0;
        }
        return -1;
    };
    int rc = shallow(r);
    if (rc >= 0) {
        return rc;
    }
    // an explicit stack, as a chain of regions depending on each other can be long; the dependencies form a DAG
    struct Frame {
        RRegion* x;
        size_t next;
    };
    std::vector<Frame> frames;
#ifdef DEBUG
    ++region_walk_count;
#endif
    frames.push_back(Frame{r, 0});
    int child = -1;
    while (!frames.empty()) {
        Frame& f = frames.back();
        if (child == 0) {
            // a dependency is not current, so neither is this region
            decide(f.x, false);
            frames.pop_back();
            continue;
        }
        child = -1;
        if (f.next == f.x->deps.size()) {
            decide(f.x, true);
            frames.pop_back();
            child = 1;
            continue;
        }
        RRegion* d = f.x->deps[f.next++];
        int drc = shallow(d);
        if (drc < 0) {
#ifdef DEBUG
            ++region_walk_count;
#endif
            frames.push_back(Frame{d, 0});
        } else {
            child = drc;
        }
    }
    return region_memo[r];
}

void RSetHelper::assignRegions() {
    size_t ncomp = component_size.size();
    if (!ncomp) {
        return;
    }
    // the root is the first node entered
    assert(nodes[0].ptr == root_obj);
    int root_comp = nodes[0].component;
    // Tarjan's algorithm completes a component after every component it references, so each component's
    // successors have lower numbers and are decided before it
    std::vector<char> sealed(ncomp, 1);
    sealed[root_comp] = 0;
    for (const ScanNode& n : nodes) {
        if (n.open || (n.kind == NodeKind::Object && !static_cast<RObject*>(n.ptr)->canBeInRegion())) {
            sealed[n.component] = 0;
        }
    }
    std::vector<std::pair<int, int>> links;
    for (const ScanEdge& e : edges) {
        int fc = nodes[e.from].component;
        if (e.to < 0) {
            // the target was not entered: an object being deleted or a node the scan could not lock
            sealed[fc] = 0;
            continue;
        }
        int tc = nodes[e.to].component;
        if (tc != fc) {
            assert(tc < fc);
            links.emplace_back(fc, tc);
        }
    }
    std::sort(links.begin(), links.end());
    size_t li = 0;
    bool any = false;
    for (size_t c = 0; c < ncomp; ++c) {
        while (li < links.size() && links[li].first == static_cast<int>(c)) {
            if (!sealed[links[li].second]) {
                sealed[c] = 0;
            }
            ++li;
        }
        if (sealed[c]) {
            any = true;
        }
    }
    if (acct) {
        // the part of this graph that a later scan enters whatever regions are current
        for (const ScanNode& n : nodes) {
            if (!sealed[n.component]) {
                ++acct_unsealed;
            }
        }
    }

    RRegion* region = nullptr;
    ON_BLOCK_EXIT([&]() {
        if (region) {
            RRegion::deref(region);
        }
    });
    if (any) {
        for (const ScanNode& n : nodes) {
            if (n.kind == NodeKind::Object && sealed[n.component]) {
#ifdef DEBUG
                qore_dbg_dgc_alloc_fail_point();
#endif
                region = new RRegion(scan_epoch);
                break;
            }
        }
    }
    if (region) {
        // the regions and closed sets that edges from the sealed components enter, each once
        std::unordered_set<RRegion*> deps;
        for (auto& e : region_edges) {
            if (sealed[nodes[e.first].component] && deps.insert(e.second).second) {
                region->deps.push_back(e.second);
                e.second->ref();
            }
        }
        std::unordered_set<RObject*> closed_deps;
        for (auto& e : closed_edges) {
            if (sealed[nodes[e.first].component] && closed_deps.insert(e.second).second) {
                region->closed_deps.push_back(e.second);
                e.second->tRef();
            }
        }
    }
    for (const ScanNode& n : nodes) {
        if (n.kind != NodeKind::Object) {
            continue;
        }
        RObject* obj = static_cast<RObject*>(n.ptr);
        if (region && sealed[n.component]) {
            region->ref();
            obj->setRegion(region, n.component);
        } else if (obj->region_word.load(std::memory_order_relaxed)) {
            obj->setRegion(nullptr, -1);
        }
    }
    if (region) {
        // An edge added to a sealed object after the scan read its generation may not have been seen: the region is
        // then not current.  Checked after the region is assigned: edgesAdded() advances the generation before it
        // reads the object's region, so one of the two sees the other.
        for (const ScanNode& n : nodes) {
            if (n.kind == NodeKind::Object && sealed[n.component]
                && static_cast<RObject*>(n.ptr)->edge_gen.load(std::memory_order_seq_cst) != n.edge_gen) {
                region->invalid.store(true, std::memory_order_seq_cst);
                break;
            }
        }
    }
}

void RSetHelper::recheckOrphans() {
    if (recheck_objects.empty()) {
        return;
    }
    std::vector<RObject*> ovec;
    ovec.swap(recheck_objects);
    std::optional<ExceptionSink> tmp_sink;
    ExceptionSink* sink = xsink;
    if (!sink) {
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            tmp_sink.emplace();
        } catch (const std::bad_alloc&) {
            // Re-queue every orphan onto the allocation-free retry list and release our tRefs (qore#9652)
            for (RObject* o : ovec) {
                qore_dgc_enqueue_retry(o);
                o->tDeref();
            }
            return;
        }
        sink = &*tmp_sink;
    }
    for (RObject* o : ovec) {
        ON_BLOCK_EXIT_OBJ(*o, &RObject::tDeref);
        // a temporary reference to the object is released like any other reference, which rechecks its set, and
        // collects it if it is garbage; it is only taken if the object still has references, and dereferences can
        // release them with no lock (RObject::tryFastDeref()), so the test and the increment are one
        // compare-and-swap
        bool valid = false;
        int r = o->references.load(std::memory_order_relaxed);
        while (r > 0) {
            if (o->references.compare_exchange_weak(r, r + 1, std::memory_order_acq_rel,
                    std::memory_order_relaxed)) {
                valid = true;
                break;
            }
        }
        if (valid) {
            o->releaseCycleReference(sink);
        }
    }
}

void RSetHelper::releaseHeld() {
    assert(held.size() == held_nodes.size() + held_objects.size());
    if (held_nodes.empty() && held_objects.empty()) {
        return;
    }
    // the references are released after the scan's locks, as releasing them can run destructors
    held.clear();
    std::vector<AbstractQoreNode*> nvec;
    nvec.swap(held_nodes);
    std::vector<RObject*> ovec;
    ovec.swap(held_objects);
    // A scan can be entered with xsink == nullptr (e.g. QoreClosureBase::finishConstruction() calling
    // ClosureVarValue::deref(nullptr) on captured variables; qore#9728).  Allocate a local ExceptionSink so held
    // nodes never run Qore destructors without a sink.  If allocating the local sink fails under OOM, defer
    // releasing nvec onto the allocation-free retry list using the pre-allocated held_nodes_batch so ~RSetHelper()
    // never lets std::bad_alloc escape, nothing leaks, and no destructor runs without a sink (qore#9652, qore#9728).
    std::optional<ExceptionSink> tmp_sink;
    ExceptionSink* sink = xsink;
    if (!sink && !nvec.empty()) {
        try {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            tmp_sink.emplace();
        } catch (const std::bad_alloc&) {
            assert(held_nodes_batch);
            held_nodes_batch->nodes.swap(nvec);
            qore_dgc_enqueue_deferred_nodes(held_nodes_batch.release());
            for (RObject* o : ovec) {
                o->tDeref();
            }
            return;
        }
        sink = &*tmp_sink;
    }
    for (AbstractQoreNode* n : nvec) {
        n->deref(sink);
    }
    for (RObject* o : ovec) {
        o->tDeref();
    }
}

#ifdef DEBUG
void qore_dbg_dgc_test_recheck_orphans_oom(RObject* orphan, int64 fail_n, bool& bad_alloc_escaped,
        int64& retry_after_oom, int64& retry_after_drain, ExceptionSink* xsink) {
    bad_alloc_escaped = false;
    {
        RSetHelper rsh(RSetHelper::DbgEmptyTag{}, nullptr);
        if (orphan) {
            orphan->tRef();
            rsh.recheck_objects.push_back(orphan);
        }
        qore_dbg_fail_dgc_allocation(fail_n);
        try {
            rsh.recheckOrphans();
        } catch (const std::bad_alloc&) {
            bad_alloc_escaped = true;
        }
        qore_dbg_fail_dgc_allocation(0);
    }
    retry_after_oom = static_cast<int64>(qore_dbg_dgc_retry_count());
    qore_dgc_drain_retry_list(xsink);
    retry_after_drain = static_cast<int64>(qore_dbg_dgc_retry_count());
}

void qore_dbg_dgc_test_release_held(RObject* obj, AbstractQoreNode* node, int64 fail_n,
        bool use_null_xsink, bool& bad_alloc_escaped, int64& retry_after_oom, int64& retry_after_drain,
        ExceptionSink* xsink) {
    bad_alloc_escaped = false;
    {
        RSetHelper rsh(RSetHelper::DbgEmptyTag{}, use_null_xsink ? nullptr : xsink);
        if (obj) {
            obj->tRef();
            rsh.held.insert(obj);
            rsh.held_objects.push_back(obj);
        }
        if (node) {
            if (use_null_xsink && !rsh.held_nodes_batch) {
                rsh.held_nodes_batch = std::make_unique<DgcDeferredNodeBatch>();
            }
            node->ref();
            rsh.held.insert(node);
            rsh.held_nodes.push_back(node);
        }
        qore_dbg_fail_dgc_allocation(fail_n);
        try {
            rsh.releaseHeld();
        } catch (const std::bad_alloc&) {
            bad_alloc_escaped = true;
        }
        qore_dbg_fail_dgc_allocation(0);
    }
    retry_after_oom = static_cast<int64>(qore_dbg_dgc_retry_count());
    qore_dgc_drain_retry_list(xsink);
    retry_after_drain = static_cast<int64>(qore_dbg_dgc_retry_count());
}
#endif

void RSetHelper::commit() {
    // with the rsection of every object entered still held
    assignRegions();

    if (!changed) {
        // The scan found every recursive set it would have assigned already in place, so there is nothing to
        // invalidate, nothing to create and nothing to replace: confirm each object and release it.  Only the
        // object the scan started at, and each object at which a scan waits for another thread, advances its
        // generation; see RObject::confirmRSet() and RObject::scan_awaiting.
        assert(tr_invalidate.empty());
        assert(tr_out.empty());
        for (const ScanNode& n : nodes) {
            if (n.kind != NodeKind::Object) {
                continue;
            }
            RObject* obj = static_cast<RObject*>(n.ptr);
            assert(qore_var_rwlock_priv::get(obj->rml)->write_tid >= -1);
            obj->confirmRSet((obj == root_obj || obj->scan_awaiting.load(std::memory_order_relaxed)) && !contended,
                n.edge_gen, n.remove_gen);
            RSet* rs = obj->rset.load(std::memory_order_relaxed);
            if (rs) {
                rs->setScanEpoch(scan_epoch);
                // the scan found the set it would build: it describes the graph again
                rs->clearStale();
            }
            if (n.unlock) {
                unlockNode(n);
            }
        }
        assert(!lcnt);
        return;
    }

    // Perform all commit allocations BEFORE invalidating any old rset, unlocking any tr_out rsection, or calling
    // setRSet(), so an OOM here leaves shared state intact and lets rollback() unlock every rsection cleanly
    // (qore#9057).
#ifdef DEBUG
    qore_dbg_dgc_alloc_fail_point();
#endif
    recheck_objects.reserve(recheck_objects.size() + tr_out.size());
    newly_set.reserve(newly_set.size() + nodes.size());

    // create a recursive set for each component with a cycle whose set is not already in place
    std::vector<RSet*> rsets(component_size.size(), nullptr);
    bool rsets_committed = false;
    ON_BLOCK_EXIT([&]() {
        if (!rsets_committed) {
            for (RSet* rs : rsets) {
                delete rs;
            }
        }
    });
    for (const ScanNode& n : nodes) {
        if (n.kind != NodeKind::Object || !component_cyclic[n.component]
            || component_unchanged[n.component]) {
            continue;
        }
        RSet*& rs = rsets[n.component];
        if (!rs) {
#ifdef DEBUG
            qore_dbg_dgc_alloc_fail_point();
#endif
            rs = new RSet;
            rs->setScanEpoch(scan_epoch);
#ifdef DEBUG
            ++rset_create_count;
#endif
        }
        rs->insert(static_cast<RObject*>(n.ptr));
    }
    for (const ScanNode& n : nodes) {
        if (n.kind == NodeKind::Object || !component_cyclic[n.component]
            || component_unchanged[n.component]) {
            continue;
        }
        // a component is only marked as cyclic if it has an object or closure-bound variable (see scan())
        assert(rsets[n.component]);
        rsets[n.component]->addNode(static_cast<AbstractQoreNode*>(n.ptr), n.internal);
    }

    // All allocations have succeeded; from here on, commit performs no allocations and cannot throw.
    rsets_committed = true;

    // invalidate rsets
    for (rs_set_t::iterator i = tr_invalidate.begin(), e = tr_invalidate.end(); i != e; ++i) {
        (*i)->invalidate();
    }

    // unlock rsection
    for (rset_t::iterator i = tr_out.begin(), e = tr_out.end(); i != e; ++i) {
        assert(node_map.find(*i) == node_map.end() || node_map.find(*i)->second < 0);
        RObject* o = *i;
        // A member of a replaced set that this scan did not reach can be garbage now: a cycle that was only
        // attached to the rest of the set through a reference that has been removed - an object taken out of a
        // container of the object this scan started at, whose scan was deferred while the set was stale.  Its
        // dereferences found the stale set, which is kept until the deferred scan is made (see
        // RObject::checkDeferScan()), and no dereference may follow it: with no real reference, and no more
        // references than the set counted as internal, it is rechecked once the locks are released, like a watched
        // member (see qore_dgc_node_dereferenced()).  A member that is still held from outside the set has more
        // references than that, and is rechecked by its next dereference.  So is an object that the write whose scan
        // this is removed: the write still holds it, and its release of it is the dereference that follows - which
        // deletes it, or finds the set invalidated here and rescans - so a recheck before that release only walks it
        // again.
        if (!o->rrefs.load(std::memory_order_acquire)
                && o->references.load(std::memory_order_acquire) <= o->rcount
                && !(write_removed && write_removed->contains(o))) {
            recheck_objects.push_back(o);
            o->tRef();
        }
        o->rml.rSectionUnlock();
        deccnt();
    }

    // finalize graph - exit rsection
    for (const ScanNode& n : nodes) {
        if (n.kind != NodeKind::Object) {
            continue;
        }
        RObject* obj = static_cast<RObject*>(n.ptr);
        assert(qore_var_rwlock_priv::get(obj->rml)->write_tid >= -1);
        if (component_unchanged[n.component]) {
            // the object already has exactly this recursive set; the generation still advances, because this
            // scan changed another component and holds the rsection exclusively
            printd(QRO_LVL, "RSetHelper::commit() obj %p '%s' rset: %p unchanged\n", obj, obj->getName(),
                obj->rset.load(std::memory_order_relaxed));
            obj->confirmRSet(!contended, n.edge_gen, n.remove_gen);
            RSet* rs = obj->rset.load(std::memory_order_relaxed);
            if (rs) {
                rs->setScanEpoch(scan_epoch);
                rs->clearStale();
            }
            continue;
        }
        RSet* rs = rsets[n.component];
        printd(QRO_LVL, "RSetHelper::commit() obj %p '%s' rset: %p rcount: %d\n", obj, obj->getName(), rs,
            n.internal);
        // a lock-free release of an object that had no set can be in progress; see waitHazards()
        if (rs && !obj->rset.load(std::memory_order_relaxed)) {
            newly_set.push_back(obj);
        }
        obj->setRSet(rs, rs ? n.internal : 0, rs && component_closed[n.component], n.edge_gen, n.remove_gen,
            !contended);
    }

#ifdef DEBUG
    for (RSet* rs : rsets) {
        if (!rs) {
            continue;
        }
        assert(rs->size() == rs->getCount());
        for (rset_t::iterator ri = rs->begin(), re = rs->end(); ri != re; ++ri) {
            RObject* obj = *ri;
            assert(obj->rset.load(std::memory_order_relaxed) == rs);
            // Every reference counted as internal is held by a member whose rsection this scan holds, so it cannot
            // be released - except one held by a container of a member, which can give the value up under its own
            // lock after the scan read it: releasing it, or handing it to a caller that can release it before this.
            // Such a container marks its object (RObject::edgesRemoved()) before the value can be released, so the
            // mark is visible once the release is: the count is read first.
            int refs = obj->refs();
            bool unchanged = obj->rcount > refs && rs->removalsUnchangedSinceScan();
            if (unchanged) {
                printd(0, "RSetHelper::commit() obj %p '%s' rcount %d > references %d with no value handed out\n",
                    obj, obj->getName(), obj->rcount, refs);
            }
            assert(!unchanged);
        }
    }
#endif

    for (const ScanNode& n : nodes) {
        if (n.kind == NodeKind::Object && n.unlock) {
            unlockNode(n);
        }
    }

    assert(!lcnt);
}

void RSetHelper::unlockNode(const ScanNode& n) {
    assert(n.kind == NodeKind::Object);
    assert(n.unlock);
    RObject* obj = static_cast<RObject*>(n.ptr);
    if (n.unlock_shared) {
        obj->rml.rSectionUnlockShared();
    } else {
        obj->rml.rSectionUnlock();
    }
    deccnt();
}

void RSetHelper::rollback(bool yield) {
    for (const ScanNode& n : nodes) {
        if (n.kind == NodeKind::Object && n.unlock) {
            unlockNode(n);
        }
    }

    // exit rsection of objects in tr_out
    for (rset_t::iterator i = tr_out.begin(), e = tr_out.end(); i != e; ++i) {
        (*i)->rml.rSectionUnlock();
        deccnt();
    }

    assert(!lcnt);

    // the scan starts over from scratch
    nodes.clear();
    node_map.clear();
    edges.clear();
    frames.clear();
    stack.clear();
    component_size.clear();
    component_cyclic.clear();
    component_closed.clear();
    component_unchanged.clear();
    root_obj = nullptr;
    root_rset = nullptr;
    need_exclusive = false;
    changed = false;
    // the marks made for a container skipped by this pass stay; the next pass reads the container again
    contended = false;
    retry_notified = false;
    next_index = 0;
    current = -1;
    tr_out.clear();
    tr_invalidate.clear();
    releaseRegionState();
    // the held values are released by the destructor, after the scan lock of the object that the scan started at;
    // every entry in held must correspond to an actually held node or object reference (qore#9057)
    assert(held.size() == held_nodes.size() + held_objects.size());

#ifdef _POSIX_PRIORITY_SCHEDULING
    // a rollback made to start over with exclusive rsections is not waiting for another thread
    if (yield) {
        sched_yield();
    }
#endif
}

void qore_dgc_value_stored(RObject& holder, const QoreValue& v) {
    // the holder's edge is added first; the objects reached are marked after it, as the scan reads each object's
    // generation before following its edges
    holder.edgesAdded();
    if (!needs_scan(v)) {
        return;
    }
    // no other thread changes a list or hash of the value through a weak reference during the walk, which borrows the
    // values that they hold, runs no code and takes no lock (qore#9670)
    QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
    // the objects, closure-bound variables and references the value reaches without passing through an object;
    // an explicit stack, as a value can be nested deeper than the thread's stack allows
    std::vector<const AbstractQoreNode*> todo;
    todo.push_back(v.getInternalNode());
    while (!todo.empty()) {
        const AbstractQoreNode* n = todo.back();
        todo.pop_back();
        switch (n->getType()) {
            case NT_OBJECT:
                // the value is only read; the mark is the object's own bookkeeping
                qore_object_private::get(*const_cast<QoreObject*>(static_cast<const QoreObject*>(n)))->edgesAdded();
                break;

            case NT_LIST: {
                ConstListIterator li(static_cast<const QoreListNode*>(n));
                while (li.next()) {
                    const QoreValue& lv = li.getValue();
                    if (needs_scan(lv)) {
                        todo.push_back(lv.getInternalNode());
                    }
                }
                break;
            }

            case NT_HASH: {
                ConstHashIterator hi(static_cast<const QoreHashNode*>(n));
                while (hi.next()) {
                    const QoreValue hv = hi.get();
                    if (needs_scan(hv)) {
                        todo.push_back(hv.getInternalNode());
                    }
                }
                break;
            }

            case NT_RUNTIME_CLOSURE: {
                const cvar_map_t& cmap = static_cast<const QoreClosureBase*>(n)->getMap();
                for (cvar_map_t::const_iterator i = cmap.begin(), e = cmap.end(); i != e; ++i) {
                    i->second->edgesAdded();
                }
                break;
            }

            case NT_FUNCREF: {
                // a sandbox-bound callback, or the value of a reference to a pseudo-method (issue #995)
                const AbstractQoreNode* held = qore_get_call_reference_scan_node(n);
                if (held && needs_scan(held)) {
                    todo.push_back(held);
                }
                break;
            }

            default:
                // a reference: the variable or object it refers to is only found by evaluating it, so every set
                // stops trusting its counts until it is scanned again
                RSet::untracked_edge_epoch.fetch_add(1, std::memory_order_seq_cst);
                // no region recorded before is current any more
                RRegion::invalidations.fetch_add(1, std::memory_order_seq_cst);
                break;
        }
    }
}

