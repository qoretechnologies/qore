/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreDataBreakpoint.cpp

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

// the data breakpoints of the debugger (qore#5565); see design/debugger-data-breakpoints.md

#include "qore/Qore.h"
#include "qore/intern/QoreDataBreakpoint.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/QC_DebugProgram.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreForkHandlers.h"

#include <climits>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#ifdef DEBUG
#include <chrono>
#include <condition_variable>
#endif

/*  The decisions of the open questions of the design, each in one place:
    - granularity: a change is reported at the next debugger event of the thread after the statement that made it,
      never in the store, which holds the lvalue locks (the events call QoreDataWatchRegistry::check())
    - change only: a write of the same value does not stop (data_watch_reports())
    - writers with no debugger event of the Program (a thread of another Program, a C++ thread) are not stopped and
      not reported: the next comparison of the watch in a thread of the Program reports the change
      (qore_data_watch_note_write() notes the writing thread only)
    - the last change of a local variable before its scope ends is not seen: the watch ends with the frame
      (QoreDataWatchRegistry::frameExit())
    - comparisons are exact, of whole containers, with no limit on their size (dw_snap_equal())
    - only write access is supported (dw_check_access())
*/

namespace {
//! decides whether a comparison reports a hit: on a change in value only, as gdb's "watch" (open question 2)
/** @param changed true if the value differs from the snapshot
    @param written true if the thread wrote the watched variable since its last debugger event (known for global
    variables only; local variables have no store hooks)
*/
bool data_watch_reports(bool changed, bool written) {
    (void)written;
    return changed;
}

//! checks the access type of a data breakpoint: only "write" is supported, as reads leave no trace to compare
int dw_check_access(const char* access, ExceptionSink* xsink) {
    if (!strcmp(access, "write")) {
        return 0;
    }
    if (!strcmp(access, "read") || !strcmp(access, "readWrite")) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "access type '%s' is not supported: only 'write' data "
            "breakpoints are supported", access);
    } else {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "unknown access type '%s'; expecting 'write'", access);
    }
    return -1;
}

//! the watched global variables that a thread wrote since its last debugger event
/** Filled by qore_data_watch_note_write() while the variable's lock is held: it never allocates and never fails; a
    thread that wrote more variables than it can hold compares all the watches of global variables at its next event
*/
struct DataWatchWrites {
    static constexpr unsigned MAX = 8;
    //! the variables, compared by address only, never dereferenced
    const Var* vars[MAX] = {};
    unsigned n = 0;
    bool overflow = false;

    bool empty() const {
        return !n && !overflow;
    }

    bool contains(const Var* v) const {
        if (overflow) {
            return true;
        }
        for (unsigned i = 0; i < n; ++i) {
            if (vars[i] == v) {
                return true;
            }
        }
        return false;
    }
};

thread_local DataWatchWrites data_watch_writes;

//! the number of watches of each watched variable, of all Programs; a variable can be imported by several Programs
std::mutex dw_watched_vars_lock;
std::unordered_map<const Var*, unsigned> dw_watched_vars;
//! a leaf lock: its holders take no other registered lock (only the lock of the variable whose flag they change, which
//! no holder of that lock waits for this one under)
QoreForkStdMutex dw_watched_vars_fork_handler(dw_watched_vars_lock, QFLR_LEAF, "data_watch_vars");

//! returns true if a data breakpoint of any Program watches the variable; the variable is not dereferenced
bool dw_var_watched(const Var* v) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    return dw_watched_vars.find(v) != dw_watched_vars.end();
}

//! the weak reference to an object in a snapshot, told apart from a weak reference that the value itself holds
class DataWatchSnapshotRef : public WeakReferenceNode {
public:
    DataWatchSnapshotRef(QoreObject* obj) : WeakReferenceNode(obj) {
    }
};

//! returns the object of a snapshot's own weak reference, or nullptr if the value is not one
const QoreObject* dw_snap_object(const QoreValue& snap) {
    if (snap.getType() != NT_WEAKREF) {
        return nullptr;
    }
    const DataWatchSnapshotRef* r = dynamic_cast<const DataWatchSnapshotRef*>(snap.getInternalNode());
    return r ? r->get() : nullptr;
}

//! returns true if a float or number is NaN, which compares unequal to itself
bool dw_is_nan(const QoreValue& v) {
    switch (v.getType()) {
        case NT_FLOAT:
            return std::isnan(v.getAsFloat());
        case NT_NUMBER:
            return v.get<const QoreNumberNode>()->nan();
        default:
            return false;
    }
}

//! counts a watch of the variable and sets its watched flag; the caller holds a reference to the variable
void dw_watched_var_ref(const Var* v) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    if (++dw_watched_vars[v] == 1) {
        v->setWatched(true);
    }
}

//! uncounts a watch of the variable and clears its watched flag with the last one
void dw_watched_var_unref(const Var* v) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    auto i = dw_watched_vars.find(v);
    assert(i != dw_watched_vars.end());
    if (!--i->second) {
        dw_watched_vars.erase(i);
        v->setWatched(false);
    }
}

typedef ThreadLocalVariableData::Block dw_lv_block_t;

//! returns the slot at the given position if it is on the thread's stack of local variables, else nullptr
/** Blocks are freed as the stack shrinks, so the position is only compared with the blocks on the stack, never
    dereferenced before it is found there
*/
const LocalVarValue* dw_get_live_slot(const ThreadLocalVariableData& lvstack, const void* block, int index) {
    for (const dw_lv_block_t* b = lvstack.curr; b; b = b->prev) {
        if (b == block) {
            return index < b->pos ? &b->var[index] : nullptr;
        }
    }
    return nullptr;
}

//! returns the element of the value at the path, borrowed from \a root, or no value
/** Only hashes and lists are entered: a path that reaches another value, also an object, whose members are not read
    (no user code runs), gives no value
*/
QoreValue dw_descend(const QoreValue& root, const QoreListNode* path) {
    QoreValue v = root;
    if (!path) {
        return v;
    }
    for (size_t i = 0, e = path->size(); i < e; ++i) {
        QoreValue step = path->retrieveEntry(i);
        if (step.getType() == NT_INT) {
            if (v.getType() != NT_LIST) {
                return QoreValue();
            }
            const QoreListNode* l = v.get<const QoreListNode>();
            int64 idx = step.getAsBigInt();
            if (idx < 0 || static_cast<size_t>(idx) >= l->size()) {
                return QoreValue();
            }
            v = l->retrieveEntry(idx);
            continue;
        }
        QoreStringDataHelper key(step);
        assert(key);
        if (v.getType() != NT_HASH) {
            return QoreValue();
        }
        v = v.get<const QoreHashNode>()->getKeyValue(key.c_str());
    }
    return v;
}

//! returns true if the type of a value is copied and compared element by element or by identity
bool dw_snap_needs_copy(qore_type_t t) {
    return t == NT_HASH || t == NT_LIST || t == NT_OBJECT;
}

//! returns the snapshot of a value: hashes and lists copied recursively, objects as weak references
/** A copy, not a reference: a reference would make the next write of the container copy it, which changes the
    identity that weak references to it see; an object is kept by identity, without extending its life
*/
QoreValue dw_snap_copy(const QoreValue& v, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_OBJECT:
            return new DataWatchSnapshotRef(const_cast<QoreObject*>(v.get<const QoreObject>()));

        case NT_HASH: {
            if (q_check_stack(xsink)) {
                return QoreValue();
            }
            ReferenceHolder<QoreHashNode> h(v.get<const QoreHashNode>()->copy(), xsink);
            qore_hash_private* ph = qore_hash_private::get(**h);
            // the keys whose values are replaced: the hash is not changed while it is iterated
            std::vector<std::pair<std::string, QoreValue>> repl;
            {
                ConstHashIterator i(*h);
                while (i.next()) {
                    QoreValue e = i.get();
                    if (dw_snap_needs_copy(e.getType())) {
                        ValueHolder c(dw_snap_copy(e, xsink), xsink);
                        if (*xsink) {
                            for (auto& r : repl) {
                                r.second.discard(xsink);
                            }
                            return QoreValue();
                        }
                        repl.emplace_back(i.getKey(), c.release());
                    }
                }
            }
            for (auto& r : repl) {
                // internal: a weak reference replaces an object also in a typed hash
                ValueHolder old(ph->swapKeyValue(r.first.c_str(), r.second, nullptr), xsink);
                r.second = QoreValue();
            }
            return h.release();
        }

        case NT_LIST: {
            if (q_check_stack(xsink)) {
                return QoreValue();
            }
            ReferenceHolder<QoreListNode> l(v.get<const QoreListNode>()->copy(), xsink);
            for (size_t i = 0, e = l->size(); i < e; ++i) {
                QoreValue& ev = l->getEntryReference(i);
                if (dw_snap_needs_copy(ev.getType())) {
                    QoreValue c = dw_snap_copy(ev, xsink);
                    if (*xsink) {
                        c.discard(xsink);
                        return QoreValue();
                    }
                    // internal: a weak reference replaces an object also in a typed list
                    ev.discard(xsink);
                    ev = c;
                }
            }
            return l.release();
        }

        default:
            return v.refSelf();
    }
}

//! returns true if a value is hard-equal to a snapshot made by dw_snap_copy(): same type and value, containers element
//! by element (of the same type), objects by identity; no user code runs
bool dw_snap_equal(const QoreValue& cur, const QoreValue& snap, ExceptionSink* xsink) {
    qore_type_t ct = cur.getType();
    switch (ct) {
        case NT_OBJECT:
            return dw_snap_object(snap) == cur.get<const QoreObject>();

        case NT_WEAKREF:
            // a weak reference that the value holds, not the snapshot's own weak reference to an object
            return snap.getType() == NT_WEAKREF && !dw_snap_object(snap)
                && snap.get<const WeakReferenceNode>()->get() == cur.get<const WeakReferenceNode>()->get();

        case NT_HASH: {
            if (snap.getType() != NT_HASH) {
                return false;
            }
            const QoreHashNode* a = cur.get<const QoreHashNode>();
            const QoreHashNode* b = snap.get<const QoreHashNode>();
            if (a->size() != b->size() || a->getTypeInfo() != b->getTypeInfo() || q_check_stack(xsink)) {
                return false;
            }
            ConstHashIterator i(a);
            while (i.next()) {
                bool exists;
                QoreValue bv = b->getKeyValueExistence(i.getKey(), exists);
                if (!exists || !dw_snap_equal(i.get(), bv, xsink) || *xsink) {
                    return false;
                }
            }
            return true;
        }

        case NT_LIST: {
            if (snap.getType() != NT_LIST) {
                return false;
            }
            const QoreListNode* a = cur.get<const QoreListNode>();
            const QoreListNode* b = snap.get<const QoreListNode>();
            if (a->size() != b->size() || a->getTypeInfo() != b->getTypeInfo() || q_check_stack(xsink)) {
                return false;
            }
            for (size_t i = 0, e = a->size(); i < e; ++i) {
                if (!dw_snap_equal(a->retrieveEntry(i), b->retrieveEntry(i), xsink) || *xsink) {
                    return false;
                }
            }
            return true;
        }

        default:
            // a NaN is unequal to itself, but a NaN that stays one is no change
            if (dw_is_nan(cur)) {
                return ct == snap.getType() && dw_is_nan(snap);
            }
            return cur.isEqualHard(snap, xsink);
    }
}

#ifdef DEBUG
//! the gate of qore_dbg_arm_data_watch_compare_gate() (tests)
struct DataWatchCompareGate {
    std::mutex m;
    std::condition_variable cv;
    bool armed = false;
    bool reached = false;
    bool release = false;
};

DataWatchCompareGate dw_compare_gate;

//! stops the comparison at the armed gate; called with no lock held, after the value has been read
void data_watch_compare_gate() {
    std::unique_lock<std::mutex> ul(dw_compare_gate.m);
    if (!dw_compare_gate.armed) {
        return;
    }
    dw_compare_gate.armed = false;
    dw_compare_gate.reached = true;
    dw_compare_gate.cv.notify_all();
    dw_compare_gate.cv.wait(ul, [] { return dw_compare_gate.release; });
}
#endif
}

#ifdef DEBUG
void qore_dbg_arm_data_watch_compare_gate() {
    std::lock_guard<std::mutex> lg(dw_compare_gate.m);
    dw_compare_gate.armed = true;
    dw_compare_gate.reached = false;
    dw_compare_gate.release = false;
}

bool qore_dbg_wait_data_watch_compare_gate(int64 timeout_ms) {
    std::unique_lock<std::mutex> ul(dw_compare_gate.m);
    return dw_compare_gate.cv.wait_for(ul, std::chrono::milliseconds(timeout_ms), [] { return dw_compare_gate.reached; });
}

void qore_dbg_release_data_watch_compare_gate() {
    std::lock_guard<std::mutex> lg(dw_compare_gate.m);
    dw_compare_gate.armed = false;
    dw_compare_gate.release = true;
    dw_compare_gate.cv.notify_all();
}
#endif

void qore_data_watch_note_write(const Var* var) {
    DataWatchWrites& w = data_watch_writes;
    if (w.contains(var)) {
        return;
    }
    if (w.n < DataWatchWrites::MAX) {
        w.vars[w.n++] = var;
    } else {
        w.overflow = true;
    }
}

//! a watch
struct QoreDataWatchRegistry::Watch {
    unsigned id = 0;
    //! the target (a Qore::DataBreakpointTarget hash), referenced
    QoreHashNode* target = nullptr;
    //! the path into the value, referenced, or nullptr
    QoreListNode* path = nullptr;
    bool enabled = true;
    //! true when a watch of a local variable has gone out of scope
    bool expired = false;

    //! a global variable: the variable that holds the value, referenced
    Var* gvar = nullptr;
    //! true once the watch of the global variable is counted in dw_watched_vars
    bool counted = false;

    //! a local variable: the data of its thread in the Program; nullptr once the watch has expired
    ThreadLocalProgramData* tlpd = nullptr;
    //! the thread of a local variable
    int tid = 0;
    //! the position of the variable on the thread's stack of local variables (compared, never dereferenced unless
    //! found on the stack)
    const void* block = nullptr;
    int index = -1;
    //! the declaration of the local variable
    const void* decl = nullptr;
    //! the depth of the frame of the local variable (the frame count of the thread's stack in the frame)
    int depth = 0;

    //! the snapshot of the watched value (see dw_snap_copy()), owned
    QoreValue snapshot;
    //! false for a watch of a local variable enabled from another thread: the thread takes the snapshot at its next
    //! event
    bool snapshot_valid = false;
    //! changes with the snapshot: a comparison made against an older snapshot is not applied
    uint64_t gen = 0;

    bool isLocal() const {
        return !gvar;
    }
};

//! a watch compared by a thread at an event, copied with references from the registry
struct QoreDataWatchRegistry::Candidate {
    unsigned id = 0;
    uint64_t gen = 0;
    bool written = false;
    bool take_snapshot = false;
    Var* gvar = nullptr;
    const void* block = nullptr;
    int index = -1;
    const void* decl = nullptr;
    int depth = 0;
    QoreListNode* path = nullptr;
    QoreValue snapshot;

    // results
    bool expired = false;
    bool update = false;
    bool hit = false;
    QoreValue new_snapshot;
    QoreValue new_value;
    // set when the hit is reported
    QoreHashNode* target = nullptr;
    QoreValue old_snapshot;

    void release(ExceptionSink* xsink) {
        if (gvar) {
            gvar->deref(xsink);
            gvar = nullptr;
        }
        if (path) {
            path->deref(xsink);
            path = nullptr;
        }
        if (target) {
            target->deref(xsink);
            target = nullptr;
        }
        snapshot.discard(xsink);
        snapshot = QoreValue();
        new_snapshot.discard(xsink);
        new_snapshot = QoreValue();
        new_value.discard(xsink);
        new_value = QoreValue();
        old_snapshot.discard(xsink);
        old_snapshot = QoreValue();
    }
};

QoreDataWatchRegistry::QoreDataWatchRegistry() {
}

QoreDataWatchRegistry::~QoreDataWatchRegistry() {
    clear();
}

void QoreDataWatchRegistry::activate(Watch& w) {
    count.fetch_add(1, std::memory_order_relaxed);
}

void QoreDataWatchRegistry::deactivate(Watch& w) {
    count.fetch_sub(1, std::memory_order_relaxed);
}

void QoreDataWatchRegistry::unlink(Watch& w) {
    if (w.enabled && !w.expired) {
        deactivate(w);
    }
    if (w.isLocal() && !w.expired) {
        assert(w.tlpd);
        w.tlpd->dbg_data_watches.fetch_sub(1, std::memory_order_relaxed);
    }
}

bool QoreDataWatchRegistry::expire(Watch& w) {
    assert(w.isLocal());
    if (w.expired) {
        return false;
    }
    unlink(w);
    w.expired = true;
    w.tlpd = nullptr;
    return true;
}

void QoreDataWatchRegistry::release(std::unique_ptr<Watch> w) {
    if (!w) {
        return;
    }
    ExceptionSink xsink;
    if (w->gvar) {
        if (w->counted) {
            dw_watched_var_unref(w->gvar);
        }
        w->gvar->deref(&xsink);
    }
    if (w->target) {
        w->target->deref(&xsink);
    }
    if (w->path) {
        w->path->deref(&xsink);
    }
    w->snapshot.discard(&xsink);
    // a snapshot holds no object strongly; only the last reference of a global variable whose Program has released
    // it can run destructors
    xsink.handleExceptions();
}

unsigned QoreDataWatchRegistry::add(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink) {
    // the target
    QoreValue v = target->getKeyValue("var");
    QoreStringDataHelper var(v);
    if (!var || !*var.c_str()) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "the target has no variable name ('var')");
        return 0;
    }
    v = target->getKeyValue("access");
    if (!v.isNothing()) {
        QoreStringDataHelper access(v);
        if (!access) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the access type ('access') is not a string");
            return 0;
        }
        if (dw_check_access(access.c_str(), xsink)) {
            return 0;
        }
    }
    bool local = false;
    int frame = 0;
    v = target->getKeyValue("frame");
    if (!v.isNothing()) {
        if (v.getType() != NT_INT || v.getAsBigInt() < 0 || v.getAsBigInt() > INT_MAX) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the frame ('frame') must be an integer >= 0");
            return 0;
        }
        local = true;
        frame = static_cast<int>(v.getAsBigInt());
    }

    std::unique_ptr<Watch> w(new Watch);
    // releases the watch if it is not added
    struct WatchGuard {
        std::unique_ptr<Watch>& w;
        ~WatchGuard() {
            release(std::move(w));
        }
    } wguard{w};

    // the path: hash keys and list indices
    v = target->getKeyValue("path");
    if (!v.isNothing()) {
        if (v.getType() != NT_LIST) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the path ('path') is not a list");
            return 0;
        }
        const QoreListNode* path = v.get<const QoreListNode>();
        ReferenceHolder<QoreListNode> np(new QoreListNode(autoTypeInfo), xsink);
        for (size_t i = 0, e = path->size(); i < e; ++i) {
            QoreValue step = path->retrieveEntry(i);
            if (step.getType() == NT_INT) {
                if (step.getAsBigInt() < 0) {
                    xsink->raiseException("DATA-BREAKPOINT-ERROR", "path element %d: a list index must be >= 0, "
                        "got " QLLD, static_cast<int>(i), step.getAsBigInt());
                    return 0;
                }
                np->push(step.getAsBigInt(), xsink);
                continue;
            }
            QoreStringDataHelper key(step);
            if (!key) {
                xsink->raiseException("DATA-BREAKPOINT-ERROR", "path element %d: expecting a hash key (string) or "
                    "a list index (int), got type '%s'", static_cast<int>(i), step.getFullTypeName());
                return 0;
            }
            np->push(new QoreStringNode(key.c_str()), xsink);
        }
        if (!np->empty()) {
            w->path = np.release();
        }
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    ValueHolder root_holder(xsink);
    if (!local) {
        const qore_ns_private* vns = nullptr;
        Var* gv;
        {
            ProgramRuntimeParseAccessHelper pah(xsink, pgm);
            if (*xsink) {
                return 0;
            }
            gv = qore_root_ns_private::runtimeFindGlobalVar(*pp->RootNS, var.c_str(), vns);
        }
        if (!gv) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "there is no global variable '%s' in the program",
                var.c_str());
            return 0;
        }
        // the process-information variables are external information (qore#7693)
        {
            ValueHolder withheld(xsink);
            if (pp->withholdVarValue(gv, *withheld)) {
                xsink->raiseException("DATA-BREAKPOINT-ERROR", "the value of global variable '%s' is withheld from "
                    "the debugger", var.c_str());
                return 0;
            }
        }
        const Var* storage = gv->getStorage();
        if (storage->isThreadLocal()) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "global variable '%s' is a thread_local variable, which "
                "data breakpoints do not support", var.c_str());
            return 0;
        }
        storage->ref();
        w->gvar = const_cast<Var*>(storage);
        // the flag is set before the snapshot: a write after the snapshot notes its thread
        dw_watched_var_ref(storage);
        w->counted = true;
        root_holder = storage->eval();
    } else {
        int f = frame;
        bool aot_code = false;
        ThreadLocalProgramData* tlpd = ProgramThreadCountContextHelper::getContextFrame(f, xsink, &aot_code);
        if (*xsink) {
            return 0;
        }
        if (!tlpd) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "frame %d does not exist or cannot be accessed in the "
                "current thread", frame);
            return 0;
        }
        if (tlpd->pgm != pgm) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "frame %d of the current thread is not a frame of the "
                "program", frame);
            return 0;
        }
        dw_lv_block_t* b;
        int p;
        if (tlpd->lvstack.getFrame(f, b, p)) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "frame %d does not exist in the current thread", frame);
            return 0;
        }
        const LocalVarValue* slot = nullptr;
        while (b && !slot) {
            while (p) {
                --p;
                const LocalVarValue& lvv = b->var[p];
                if (lvv.frame_boundary) {
                    b = nullptr;
                    break;
                }
                if (lvv.hidden || lvv.block_cleared || !lvv.id || strcmp(lvv.id, var.c_str())) {
                    continue;
                }
                slot = &lvv;
                break;
            }
            if (slot || !b) {
                break;
            }
            b = b->prev;
            if (b) {
                p = b->pos;
            }
        }
        if (!slot || !slot->local_var) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "there is no local variable '%s' in frame %d (closure-bound "
                "variables are not supported)", var.c_str(), frame);
            return 0;
        }
        const LocalVar* lv = static_cast<const LocalVar*>(slot->local_var);
        // AOT-compiled native code that keeps the variable in its own storage leaves no value to compare
        if (aot_code && (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_WRITES)) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "local variable '%s' of frame %d is kept in native "
                "storage by AOT-compiled code, so its value cannot be watched", var.c_str(), frame);
            return 0;
        }
        w->tlpd = tlpd;
        w->tid = q_gettid();
        w->block = b;
        w->index = static_cast<int>(slot - &b->var[0]);
        w->decl = slot->local_var;
        // the frame of index f has the frame boundary of depth (frame count - f)
        w->depth = tlpd->lvstack.getFrameCount() - f;
        root_holder = slot->eval(xsink);
        if (*xsink) {
            return 0;
        }
    }

    // the snapshot
    w->snapshot = dw_snap_copy(dw_descend(*root_holder, w->path), xsink);
    if (*xsink) {
        return 0;
    }
    w->snapshot_valid = true;

    // the normalized target
    ReferenceHolder<QoreHashNode> nt(new QoreHashNode(hashdeclDataBreakpointTarget, xsink), xsink);
    if (*xsink) {
        return 0;
    }
    nt->setKeyValue("var", new QoreStringNode(var.c_str()), xsink);
    if (w->path) {
        nt->setKeyValue("path", w->path->refSelf(), xsink);
    }
    if (local) {
        nt->setKeyValue("frame", static_cast<int64>(frame), xsink);
    }
    nt->setKeyValue("access", new QoreStringNode("write"), xsink);
    if (*xsink) {
        return 0;
    }
    w->target = nt.release();

    w->id = qore_breakpoint_ops::allocateBreakpointId();
    unsigned id = w->id;
    {
        std::lock_guard<std::mutex> lg(m);
        Watch& ref = *w;
        watches.emplace(id, std::move(w));
        activate(ref);
        // the thread of a local variable ends the watch when its frame ends, also when it is disabled
        if (ref.isLocal()) {
            ref.tlpd->dbg_data_watches.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return id;
}

int QoreDataWatchRegistry::remove(unsigned id, ExceptionSink* xsink) {
    std::unique_ptr<Watch> w;
    {
        std::lock_guard<std::mutex> lg(m);
        auto i = watches.find(id);
        if (i == watches.end()) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "there is no data breakpoint with ID %u in the program",
                id);
            return -1;
        }
        w = std::move(i->second);
        watches.erase(i);
        unlink(*w);
    }
    release(std::move(w));
    return 0;
}

int QoreDataWatchRegistry::setEnabled(unsigned id, bool enabled, ExceptionSink* xsink) {
    Var* gvar = nullptr;
    QoreListNode* path = nullptr;
    {
        std::lock_guard<std::mutex> lg(m);
        auto i = watches.find(id);
        if (i == watches.end()) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "there is no data breakpoint with ID %u in the program",
                id);
            return -1;
        }
        Watch& w = *i->second;
        if (w.expired) {
            if (!enabled) {
                w.enabled = false;
                return 0;
            }
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "data breakpoint %u cannot be enabled: its local "
                "variable is out of scope", id);
            return -1;
        }
        if (w.enabled == enabled) {
            return 0;
        }
        if (!enabled) {
            w.enabled = false;
            deactivate(w);
            return 0;
        }
        if (w.isLocal()) {
            // the thread of the variable takes the snapshot at its next event: its local variables are not read by
            // other threads
            w.snapshot_valid = false;
            ++w.gen;
            w.enabled = true;
            activate(w);
            return 0;
        }
        // the snapshot of a global variable is taken now, without the lock
        w.gvar->ref();
        gvar = w.gvar;
        if (w.path) {
            path = w.path->listRefSelf();
        }
    }
    ValueHolder snap(xsink);
    {
        ValueHolder root(gvar->eval(), xsink);
        snap = dw_snap_copy(dw_descend(*root, path), xsink);
    }
    gvar->deref(xsink);
    if (path) {
        path->deref(xsink);
    }
    if (*xsink) {
        return -1;
    }
    {
        std::lock_guard<std::mutex> lg(m);
        auto i = watches.find(id);
        if (i == watches.end()) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "data breakpoint %u was removed while it was enabled", id);
            return -1;
        }
        Watch& w = *i->second;
        if (!w.enabled) {
            QoreValue old = w.snapshot;
            w.snapshot = snap.release();
            snap = old;
            w.snapshot_valid = true;
            ++w.gen;
            w.enabled = true;
            activate(w);
        }
    }
    return 0;
}

QoreListNode* QoreDataWatchRegistry::getList(ExceptionSink* xsink) const {
    // copied under the lock, and the hashes made without it
    struct Info {
        unsigned id;
        QoreHashNode* target;
        bool enabled;
        bool active;
        bool local;
        int tid;
    };
    std::vector<Info> infos;
    struct InfoGuard {
        std::vector<Info>& infos;
        ExceptionSink* xsink;
        ~InfoGuard() {
            for (auto& i : infos) {
                if (i.target) {
                    i.target->deref(xsink);
                }
            }
        }
    } iguard{infos, xsink};
    {
        std::lock_guard<std::mutex> lg(m);
        infos.reserve(watches.size());
        for (auto& i : watches) {
            const Watch& w = *i.second;
            infos.push_back({w.id, w.target->hashRefSelf(), w.enabled, !w.expired, w.isLocal(), w.tid});
        }
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclDataBreakpointInfo->getTypeInfo()), xsink);
    for (auto& i : infos) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataBreakpointInfo, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("id", static_cast<int64>(i.id), xsink);
        h->setKeyValue("target", i.target, xsink);
        i.target = nullptr;
        h->setKeyValue("enabled", i.enabled, xsink);
        h->setKeyValue("active", i.active, xsink);
        if (i.local) {
            h->setKeyValue("tid", static_cast<int64>(i.tid), xsink);
        }
        rv->push(h.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

void QoreDataWatchRegistry::fixupAfterFork() {
    // a thread of the parent can have held the leaf lock, which is held briefly by the changes of the watches
    new (&m) std::mutex();
}

void QoreDataWatchRegistry::clear() {
    std::map<unsigned, std::unique_ptr<Watch>> old;
    {
        std::lock_guard<std::mutex> lg(m);
        for (auto& i : watches) {
            unlink(*i.second);
        }
        old.swap(watches);
        assert(!count.load(std::memory_order_relaxed));
    }
    for (auto& i : old) {
        release(std::move(i.second));
    }
}

void QoreDataWatchRegistry::frameExit(ThreadLocalProgramData* tlpd, int depth, std::vector<unsigned>* expired) {
    std::lock_guard<std::mutex> lg(m);
    for (auto& i : watches) {
        Watch& w = *i.second;
        if (w.isLocal() && w.tlpd == tlpd && w.depth >= depth && expire(w) && expired) {
            expired->push_back(w.id);
        }
    }
}

void QoreDataWatchRegistry::dropThread(ThreadLocalProgramData* tlpd) {
    std::lock_guard<std::mutex> lg(m);
    for (auto& i : watches) {
        Watch& w = *i.second;
        if (w.isLocal() && w.tlpd == tlpd) {
            expire(w);
        }
    }
}

QoreListNode* QoreDataWatchRegistry::check(ThreadLocalProgramData* tlpd, ExceptionSink* xsink, bool report,
        std::vector<unsigned>* expired) {
    // the watched global variables that the thread wrote since its last event
    DataWatchWrites& tw = data_watch_writes;
    bool owns = tlpd->dbg_data_watches.load(std::memory_order_relaxed);
    if (tw.empty() && !owns) {
        return nullptr;
    }
    DataWatchWrites writes = tw;
    tw.n = 0;
    tw.overflow = false;
    // the writes of the variables that this Program's watches compare; the others are kept for the events of the
    // Programs that watch them (an imported variable, or a watch being added)
    bool matched[DataWatchWrites::MAX] = {};

    std::vector<Candidate> cands;
    // releases the references of the candidates
    struct CandidateGuard {
        std::vector<Candidate>& cands;
        ExceptionSink* xsink;
        ~CandidateGuard() {
            for (auto& c : cands) {
                c.release(xsink);
            }
        }
    } cguard{cands, xsink};

    {
        std::lock_guard<std::mutex> lg(m);
        for (auto& i : watches) {
            Watch& w = *i.second;
            if (!w.enabled || w.expired) {
                continue;
            }
            bool written = false;
            if (w.isLocal()) {
                if (w.tlpd != tlpd) {
                    continue;
                }
            } else {
                bool found = writes.overflow;
                for (unsigned wi = 0; wi < writes.n; ++wi) {
                    if (writes.vars[wi] == w.gvar) {
                        matched[wi] = true;
                        found = true;
                    }
                }
                if (!found) {
                    continue;
                }
                written = true;
            }
            cands.emplace_back();
            Candidate& c = cands.back();
            c.id = w.id;
            c.gen = w.gen;
            c.written = written;
            c.take_snapshot = !report || !w.snapshot_valid;
            if (w.gvar) {
                w.gvar->ref();
                c.gvar = w.gvar;
            }
            c.block = w.block;
            c.index = w.index;
            c.decl = w.decl;
            c.depth = w.depth;
            if (w.path) {
                c.path = w.path->listRefSelf();
            }
            c.snapshot = w.snapshot.refSelf();
        }
    }
    // a write of a variable that no watch watches any more is dropped; an overflow is not kept, as every watch of a
    // global variable of this Program was compared
    if (!writes.overflow) {
        for (unsigned wi = 0; wi < writes.n; ++wi) {
            if (!matched[wi] && dw_var_watched(writes.vars[wi])) {
                qore_data_watch_note_write(writes.vars[wi]);
            }
        }
    }
    if (cands.empty()) {
        return nullptr;
    }

    // the comparisons, with no lock held; a comparison made against a snapshot that another thread replaced
    // meanwhile is made again against the new one, a bounded number of times
    std::vector<Candidate*> pending;
    pending.reserve(cands.size());
    for (auto& c : cands) {
        pending.push_back(&c);
    }
    bool hits = false;
    for (unsigned round = 0; !pending.empty() && round < 100; ++round) {
        bool any = false;
        for (Candidate* cp : pending) {
            Candidate& c = *cp;
            ValueHolder root(xsink);
            if (c.gvar) {
                root = c.gvar->eval();
            } else {
                if (tlpd->lvstack.getFrameCount() < c.depth) {
                    c.expired = true;
                    any = true;
                    continue;
                }
                const LocalVarValue* slot = dw_get_live_slot(tlpd->lvstack, c.block, c.index);
                if (!slot || slot->frame_boundary || slot->local_var != c.decl) {
                    c.expired = true;
                    any = true;
                    continue;
                }
                // a block-scoped variable whose block has exited, which is instantiated again when the block is
                // entered again: no value to compare until then
                if (slot->block_cleared) {
                    continue;
                }
                root = slot->eval(xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
            QoreValue cur = dw_descend(*root, c.path);
#ifdef DEBUG
            data_watch_compare_gate();
#endif
            if (c.take_snapshot) {
                c.new_snapshot = dw_snap_copy(cur, xsink);
                if (*xsink) {
                    return nullptr;
                }
                c.update = true;
                any = true;
                continue;
            }
            bool changed = !dw_snap_equal(cur, c.snapshot, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (!data_watch_reports(changed, c.written)) {
                continue;
            }
            c.new_snapshot = dw_snap_copy(cur, xsink);
            if (*xsink) {
                return nullptr;
            }
            c.new_value = cur.refSelf();
            c.update = true;
            c.hit = true;
            any = true;
        }
        if (!any) {
            break;
        }

        // the results, applied to the watches whose snapshots were not replaced meanwhile
        std::vector<Candidate*> retry;
        // the values released after the lock
        std::vector<QoreValue> released;
        {
            std::lock_guard<std::mutex> lg(m);
            for (Candidate* cp : pending) {
                Candidate& c = *cp;
                if (!c.expired && !c.update) {
                    continue;
                }
                auto i = watches.find(c.id);
                if (i == watches.end()) {
                    c.hit = false;
                    continue;
                }
                Watch& w = *i->second;
                if (!w.enabled || w.expired) {
                    c.hit = false;
                    continue;
                }
                if (c.expired) {
                    if (expire(w) && expired) {
                        expired->push_back(w.id);
                    }
                    continue;
                }
                // another thread compared the watch, or it was enabled again, since the snapshot was read: the
                // comparison is made again against the new snapshot
                if (w.gen != c.gen) {
                    released.push_back(c.snapshot);
                    released.push_back(c.new_snapshot);
                    released.push_back(c.new_value);
                    c.snapshot = w.snapshot.refSelf();
                    c.new_snapshot = QoreValue();
                    c.new_value = QoreValue();
                    c.gen = w.gen;
                    c.take_snapshot = !report || !w.snapshot_valid;
                    c.update = false;
                    c.hit = false;
                    retry.push_back(cp);
                    continue;
                }
                c.old_snapshot = w.snapshot;
                w.snapshot = c.new_snapshot;
                c.new_snapshot = QoreValue();
                w.snapshot_valid = true;
                ++w.gen;
                c.update = false;
                if (c.hit) {
                    c.target = w.target->hashRefSelf();
                    hits = true;
                }
            }
        }
        for (QoreValue& v : released) {
            v.discard(xsink);
        }
        pending.swap(retry);
    }
    if (!hits) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclDataBreakpointHit->getTypeInfo()), xsink);
    for (auto& c : cands) {
        if (!c.hit || !c.target) {
            continue;
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataBreakpointHit, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("id", static_cast<int64>(c.id), xsink);
        h->setKeyValue("target", c.target, xsink);
        c.target = nullptr;
        // the snapshot: an object in it is a weak reference, which gives the object while it exists
        h->setKeyValue("old_value", c.old_snapshot, xsink);
        c.old_snapshot = QoreValue();
        h->setKeyValue("new_value", c.new_value, xsink);
        c.new_value = QoreValue();
        rv->push(h.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}
