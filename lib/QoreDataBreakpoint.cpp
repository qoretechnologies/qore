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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreDataBreakpoint.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/QC_DebugProgram.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreObjectIntern.h"

#include <climits>
#include <cmath>
#include <cstring>
#include <deque>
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
    - writers with no debugger event of the Program (the code of another Program, a thread that no debugger debugs, a
      C++ thread) are not stopped: they are recorded process-wide (dw_note_foreign()), and the next event of any thread
      of the Program compares the watch and reports the change without stopping (QoreDataWatchRegistry::check(),
      ThreadLocalProgramData::dbgDataBreakpoints())
    - the last change of a local variable before its scope ends is not seen: the watch ends with the frame
      (QoreDataWatchRegistry::frameExit()); its last snapshot is kept (DataBreakpointInfo::last_value)
    - comparisons are exact, of whole containers, of at most QORE_DATA_BREAKPOINT_MAX_ELEMENTS elements and keys or the
      smaller limit of the watch (dw_snap_copy(), DataWatchCount)
    - only write access is supported (dw_check_access())
    - a thread_local variable is watched in every thread: each thread compares its own value with its own snapshot at
      each of its events, and stops when its value changed (QoreDataWatchRegistry::Watch::tl_snaps); no write of it
      is foreign, as only the thread changes its value
*/

//! the kinds of the anchors of watches; outside the anonymous namespace, as the registry's members use it
enum DataWatchKind : unsigned char {
    //! a global variable (a Var)
    DW_GLOBAL,
    //! a local variable of a frame of a thread (a slot of the thread's stack of local variables)
    DW_LOCAL,
    //! a closure-bound variable (a ClosureVarValue)
    DW_CLOSURE,
    //! a member of an object
    DW_MEMBER,
    //! a thread_local variable (a Var): the value of each thread, which each thread compares with a snapshot of its
    //! own at its events
    DW_THREAD_LOCAL,
};

namespace {
//! decides whether a comparison reports a hit: on a change in value only, as gdb's "watch" (open question 2)
/** @param changed true if the value differs from the snapshot
    @param written true if the thread wrote the watched variable since its last debugger event (known for global
    variables and members of objects only; local variables have no store hooks)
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

//! returns the name of the kind of a watch, as DataBreakpointInfo::kind gives it
const char* dw_kind_name(DataWatchKind k) {
    switch (k) {
        case DW_GLOBAL: return "global";
        case DW_LOCAL: return "local";
        case DW_CLOSURE: return "closure";
        case DW_MEMBER: return "member";
        case DW_THREAD_LOCAL: return "thread_local";
    }
    return "unknown";
}

//! the watched global variables and objects that a thread wrote since its last debugger event
/** Filled by qore_data_watch_note_write() while the lock of the variable is held, and by
    qore_data_watch_note_object_write_pre() before the member is stored: it never allocates and never fails.  A write
    at the events of a Program that the set cannot hold sets the thread's mark of overflow in the Program
    (ThreadLocalProgramData::dbg_writes_overflow), which makes it compare all the Program's watches of global variables
    and members at its next event of the Program; the entries of the other Programs are kept until their own events
*/
struct DataWatchWrites {
    static constexpr unsigned MAX = 8;
    //! the variables and objects, compared by address only, never dereferenced
    const void* anchors[MAX] = {};
    //! the Program whose code was running when each anchor was written, compared by address only
    const QoreProgram* pgms[MAX] = {};
    unsigned n = 0;

    //! the result of add()
    enum AddResult {
        //! the anchor was noted since the thread's last event of the Program
        DW_NOTED,
        //! the anchor is noted now
        DW_ADDED,
        //! the set is full: the write is not held
        DW_FULL,
    };

    bool empty() const {
        return !n;
    }

    AddResult add(const void* anchor, const QoreProgram* pgm) {
        for (unsigned i = 0; i < n; ++i) {
            if (anchors[i] == anchor && pgms[i] == pgm) {
                return DW_NOTED;
            }
        }
        if (n < MAX) {
            anchors[n] = anchor;
            pgms[n] = pgm;
            ++n;
            return DW_ADDED;
        }
        return DW_FULL;
    }
};

thread_local DataWatchWrites data_watch_writes;

//! the record of a write of a watched anchor, for the Programs whose debugger events the writer does not have
//! (decision 3)
/** Every write of a watched anchor is recorded: that of a writer with no debugger event, or at the events of a Program
    with no watch, with no Program; that of a thread at the debugger events of a Program with watches once per anchor
    between two of its events, with that Program, whose registry leaves the record to the writing thread's next event
    (see QoreDataWatchRegistry::check())
*/
struct DataWatchForeignSlot {
    //! the sequence number of the record, stored last
    std::atomic<uint64_t> seq{0};
    //! the variable or object written, compared by address only, never dereferenced
    std::atomic<const void*> anchor{nullptr};
    //! the Program at whose debugger events the writer compares the watches of the anchor, compared by address only,
    //! or nullptr
    std::atomic<const QoreProgram*> pgm{nullptr};
    //! the thread that wrote it
    std::atomic<int> tid{0};
};

//! the number of the last records of foreign writers that are kept; a registry that missed more compares all its
//! watches of global variables and members
constexpr unsigned DW_FOREIGN_RING = 64;
static_assert(std::is_trivially_destructible_v<DataWatchForeignSlot>, "the ring is never destroyed: code run at exit "
    "can still write it (qore#8458)");
DataWatchForeignSlot dw_foreign_ring[DW_FOREIGN_RING];
//! the sequence number of the last record of a foreign writer; the registries compare it with the last one they
//! processed at each event (one relaxed load)
std::atomic<uint64_t> dw_foreign_seq{0};
//! the number of registries with a watch of a global variable or a member (QoreDataWatchRegistry::anchor_state):
//! when no registry but the writer's own has one, a write of a watched anchor made at the events of a Program with
//! watches is recorded for no other Program (see dw_others_watch()); incremented before and decremented after the
//! registry's own state changes
std::atomic<unsigned> dw_watching_registries{0};

//! returns true if a registry other than \a own may have a watch of a global variable or a member
/** The registry's state is loaded before and after the count (all sequentially consistent): when both loads give the
    same state with the flag set, no change of the registry's watching came between them, and as the count is raised
    before the flag is set and lowered after it is cleared, the count includes the registry; otherwise the registry is
    not left out of the count, which can only make a record that no other Program needs
*/
bool dw_others_watch(const QoreDataWatchRegistry& own) {
    uint64_t s1 = own.anchorState();
    unsigned c = dw_watching_registries.load(std::memory_order_seq_cst);
    uint64_t s2 = own.anchorState();
    return c > ((s1 == s2 && (s1 & 1)) ? 1u : 0u);
}

//! records a write for the Programs whose debugger events the writer does not have
/** Never allocates and never fails: called while the lock of the variable is held, or after a member is stored.
    The fields are stored with release ordering after the sequence number is taken: a reader that loads a field of a
    later record in the same slot then also sees the later sequence number (see QoreDataWatchRegistry::check())

    @param pgm the Program at whose events the writer compares the watches of the anchor, which leaves the record to
    the writer, or nullptr
*/
void dw_note_foreign(const void* anchor, const QoreProgram* pgm) {
    uint64_t s = dw_foreign_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
    DataWatchForeignSlot& slot = dw_foreign_ring[s % DW_FOREIGN_RING];
    slot.anchor.store(anchor, std::memory_order_release);
    slot.pgm.store(pgm, std::memory_order_release);
    slot.tid.store(q_gettid(), std::memory_order_release);
    slot.seq.store(s, std::memory_order_release);
}

//! the record of a write of a watched anchor for the other Programs (see DataWatchPendingNote)
struct DataWatchNote {
    const void* anchor = nullptr;
    const QoreProgram* pgm = nullptr;
};

//! notes the write of a watched anchor (a Var or a QoreObject) for the current thread; returns the record for the
//! other Programs, if one is to be made
/** The record is decided here, while the thread runs the code of its Program, whose registry is read: always for a
    writer that cannot be stopped and for a write that the thread's set cannot hold, and for a thread at the events of
    a Program with watches only if another Program has watches of global variables or members.  A Program that adds
    its first such watch after this test, before the value is stored, gets the record of the write when the thread
    records its writes again at its next event of the Program (see QoreDataWatchRegistry::check())
*/
DataWatchNote dw_note_pre(const void* anchor) {
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    // a thread with no debugger event of its Program, or at the events of a Program with no watch, which compare
    // nothing, cannot be stopped: a foreign writer for every Program (decision 3)
    if (!tlpd || !tlpd->dbgIsAttached() || !qore_program_private::get(*tlpd->pgm)->data_watches.active()) {
        return {anchor, nullptr};
    }
    // the thread compares the watches of its Program at its next event; the write is a foreign write for the other
    // Programs that watch the anchor
    switch (data_watch_writes.add(anchor, tlpd->pgm)) {
        case DataWatchWrites::DW_NOTED:
            break;
        case DataWatchWrites::DW_ADDED:
            if (dw_others_watch(qore_program_private::get(*tlpd->pgm)->data_watches)) {
                return {anchor, tlpd->pgm};
            }
            break;
        case DataWatchWrites::DW_FULL:
            // the thread compares all the Program's watches of global variables and members at its next event of the
            // Program; the write is not held, so not recorded again then
            tlpd->dbg_writes_overflow = true;
            return {anchor, tlpd->pgm};
    }
    return {};
}

//! makes the record of dw_note_pre() for the other Programs, if it returned one
/** Reads nothing of the record's Program, whose address is only stored: a deferred record is made after the lvalue
    has left the Program of a reference that it was reached through, which can then be deleted
*/
void dw_publish(const DataWatchNote& n) {
    if (n.anchor) {
        dw_note_foreign(n.anchor, n.pgm);
    }
}

//! notes the write of a watched anchor (a Var or a QoreObject) by the current thread
void dw_note(const void* anchor) {
    dw_publish(dw_note_pre(anchor));
}

//! the number of watches of each watched variable and object, of all Programs; a variable can be imported by several
//! Programs, and an object can be reached from several
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dw_watched_vars_lock_storage;
std::mutex& dw_watched_vars_lock = dw_watched_vars_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const Var*, unsigned>> dw_watched_vars_storage;
std::unordered_map<const Var*, unsigned>& dw_watched_vars = dw_watched_vars_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const QoreObject*, unsigned>> dw_watched_objs_storage;
std::unordered_map<const QoreObject*, unsigned>& dw_watched_objs = dw_watched_objs_storage.value;
//! a leaf lock: its holders take no other registered lock (only the lock of the variable whose flag they change, which
//! no holder of that lock waits for this one under)
// never destroyed, like the lock that it handles (qore#8458)
QoreNeverDestroyed<QoreForkStdMutex> dw_watched_vars_fork_handler(dw_watched_vars_lock, QFLR_LEAF, "data_watch_vars");

//! returns true if a data breakpoint of any Program watches the variable or object; it is not dereferenced
bool dw_anchor_watched(const void* a) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    return dw_watched_vars.find(static_cast<const Var*>(a)) != dw_watched_vars.end()
        || dw_watched_objs.find(static_cast<const QoreObject*>(a)) != dw_watched_objs.end();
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
void dw_watched_var_ref(const Var* v, QoreDataWatchRegistry* reg) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    reg->refAnchorWatch();
    if (++dw_watched_vars[v] == 1) {
        v->setWatched(true);
    }
}

//! uncounts a watch of the variable and clears its watched flag with the last one
void dw_watched_var_unref(const Var* v, QoreDataWatchRegistry* reg) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    reg->unrefAnchorWatch();
    auto i = dw_watched_vars.find(v);
    assert(i != dw_watched_vars.end());
    if (!--i->second) {
        dw_watched_vars.erase(i);
        v->setWatched(false);
    }
}

//! counts a watch of a member of the object and sets its watched bit; the caller holds a weak reference to it
void dw_watched_obj_ref(QoreObject* o, QoreDataWatchRegistry* reg) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    reg->refAnchorWatch();
    if (++dw_watched_objs[o] == 1) {
        qore_object_private::get(*o)->setWatched(true);
    }
}

//! uncounts a watch of a member of the object and clears its watched bit with the last one
void dw_watched_obj_unref(QoreObject* o, QoreDataWatchRegistry* reg) {
    std::lock_guard<std::mutex> lg(dw_watched_vars_lock);
    reg->unrefAnchorWatch();
    auto i = dw_watched_objs.find(o);
    assert(i != dw_watched_objs.end());
    if (!--i->second) {
        dw_watched_objs.erase(i);
        qore_object_private::get(*o)->setWatched(false);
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
    here (no user code runs), gives no value; a path through an object is anchored at the object's member when the
    watch is added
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

//! counts the elements and keys of a value as its snapshot is made, up to a limit (decision 5)
struct DataWatchCount {
    //! the elements of lists and the keys of hashes, recursively
    size_t n = 0;
    //! the most that the value can have
    size_t limit;
    //! true when the value has more than \a limit: the copy is abandoned
    bool over = false;

    DataWatchCount(size_t limit) : limit(limit) {
    }

    //! counts the elements of a container; returns false if the value has more than the limit
    bool add(size_t elements) {
        n += elements;
        if (n > limit) {
            over = true;
        }
        return !over;
    }
};

//! returns the snapshot of a value: hashes and lists copied recursively, objects as weak references
/** A copy, not a reference: a reference would make the next write of the container copy it, which changes the
    identity that weak references to it see; an object is kept by identity, without extending its life

    @param cnt counts the elements and keys; when the value has more than its limit, the copy is abandoned and no
    value is returned, with no exception
*/
QoreValue dw_snap_copy(const QoreValue& v, ExceptionSink* xsink, DataWatchCount& cnt) {
    switch (v.getType()) {
        case NT_OBJECT:
            return new DataWatchSnapshotRef(const_cast<QoreObject*>(v.get<const QoreObject>()));

        case NT_HASH: {
            if (!cnt.add(v.get<const QoreHashNode>()->size()) || q_check_stack(xsink)) {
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
                        ValueHolder c(dw_snap_copy(e, xsink, cnt), xsink);
                        if (*xsink || cnt.over) {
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
            if (!cnt.add(v.get<const QoreListNode>()->size()) || q_check_stack(xsink)) {
                return QoreValue();
            }
            ReferenceHolder<QoreListNode> l(v.get<const QoreListNode>()->copy(), xsink);
            for (size_t i = 0, e = l->size(); i < e; ++i) {
                QoreValue& ev = l->getEntryReference(i);
                if (dw_snap_needs_copy(ev.getType())) {
                    QoreValue c = dw_snap_copy(ev, xsink, cnt);
                    if (*xsink || cnt.over) {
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

//! raises the exception of a value with more elements than a watch allows
void dw_raise_too_many(const char* var, size_t limit, const char* what, ExceptionSink* xsink) {
    xsink->raiseException("DATA-BREAKPOINT-ERROR", "the value watched for '%s' has more than %u elements and keys "
        "in all, which data breakpoints cannot %s; watch a smaller part of it", var, static_cast<unsigned>(limit),
        what);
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

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<DataWatchCompareGate> dw_compare_gate_storage;
DataWatchCompareGate& dw_compare_gate = dw_compare_gate_storage.value;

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

//! the gate of qore_dbg_arm_data_watch_note_gate() (tests)
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<DataWatchCompareGate> dw_note_gate_storage;
DataWatchCompareGate& dw_note_gate = dw_note_gate_storage.value;

//! stops the write of a member of a watched object at the armed gate, once it is noted (after the value is stored)
void data_watch_note_gate() {
    std::unique_lock<std::mutex> ul(dw_note_gate.m);
    if (!dw_note_gate.armed) {
        return;
    }
    dw_note_gate.armed = false;
    dw_note_gate.reached = true;
    dw_note_gate.cv.notify_all();
    dw_note_gate.cv.wait(ul, [] { return dw_note_gate.release; });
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

void qore_dbg_arm_data_watch_note_gate() {
    std::lock_guard<std::mutex> lg(dw_note_gate.m);
    dw_note_gate.armed = true;
    dw_note_gate.reached = false;
    dw_note_gate.release = false;
}

bool qore_dbg_wait_data_watch_note_gate(int64 timeout_ms) {
    std::unique_lock<std::mutex> ul(dw_note_gate.m);
    return dw_note_gate.cv.wait_for(ul, std::chrono::milliseconds(timeout_ms), [] { return dw_note_gate.reached; });
}

void qore_dbg_release_data_watch_note_gate() {
    std::lock_guard<std::mutex> lg(dw_note_gate.m);
    dw_note_gate.armed = false;
    dw_note_gate.release = true;
    dw_note_gate.cv.notify_all();
}

namespace {
//! the gate of qore_dbg_arm_data_watch_add_gate() (tests)
struct DataWatchAddGate {
    std::mutex m;
    std::condition_variable cv;
    bool armed = false;
    //! the last stage reached
    int reached = 0;
    //! the last stage released
    int released = 0;
};

// never destroyed, as a thread can still be at the gate when the library's statics are destroyed (qore#8450)
QoreNeverDestroyed<DataWatchAddGate> dw_add_gate_storage;
DataWatchAddGate& dw_add_gate = dw_add_gate_storage.value;
}

void qore_dbg_arm_data_watch_add_gate() {
    std::lock_guard<std::mutex> lg(dw_add_gate.m);
    dw_add_gate.armed = true;
    dw_add_gate.reached = 0;
    dw_add_gate.released = 0;
}

bool qore_dbg_wait_data_watch_add_gate(int stage, int64 timeout_ms) {
    std::unique_lock<std::mutex> ul(dw_add_gate.m);
    return dw_add_gate.cv.wait_for(ul, std::chrono::milliseconds(timeout_ms),
        [stage] { return dw_add_gate.reached >= stage; });
}

void qore_dbg_release_data_watch_add_gate(int stage) {
    std::lock_guard<std::mutex> lg(dw_add_gate.m);
    if (stage > dw_add_gate.released) {
        dw_add_gate.released = stage;
    }
    if (stage >= 2) {
        dw_add_gate.armed = false;
    }
    dw_add_gate.cv.notify_all();
}

void qore_dbg_data_watch_add_gate(int stage) {
    std::unique_lock<std::mutex> ul(dw_add_gate.m);
    // a stage passes once released; the gate is disarmed after its last stage
    if (!dw_add_gate.armed || dw_add_gate.released >= stage) {
        return;
    }
    dw_add_gate.reached = stage;
    dw_add_gate.cv.notify_all();
    dw_add_gate.cv.wait(ul, [stage] { return dw_add_gate.released >= stage; });
}

int64 qore_dbg_data_watch_foreign_records() {
    return static_cast<int64>(dw_foreign_seq.load(std::memory_order_acquire));
}
#endif

void qore_data_watch_note_write(const Var* var) {
    dw_note(var);
}

void qore_data_watch_note_object_write(const QoreObject* obj) {
    dw_note(obj);
#ifdef DEBUG
    data_watch_note_gate();
#endif
}

DataWatchPendingNote qore_data_watch_note_object_write_pre(const QoreObject* obj) {
    DataWatchNote n = dw_note_pre(obj);
    if (!n.anchor) {
        return {};
    }
    return {obj, n.pgm};
}

void qore_data_watch_publish_object_write(const DataWatchPendingNote& note) {
    dw_publish({note.obj, note.pgm});
#ifdef DEBUG
    data_watch_note_gate();
#endif
}

void QoreDataWatchRegistry::refAnchorWatch() {
    if (++anchor_watch_count == 1) {
        // the count first, then the state with the flag set and a new generation (see dw_others_watch())
        dw_watching_registries.fetch_add(1, std::memory_order_seq_cst);
        uint64_t s = anchor_state.load(std::memory_order_relaxed);
        anchor_state.store((((s >> 1) + 1) << 1) | 1, std::memory_order_seq_cst);
    }
}

void QoreDataWatchRegistry::unrefAnchorWatch() {
    assert(anchor_watch_count);
    if (!--anchor_watch_count) {
        // the state with the flag cleared and a new generation first, then the count
        uint64_t s = anchor_state.load(std::memory_order_relaxed);
        anchor_state.store(((s >> 1) + 1) << 1, std::memory_order_seq_cst);
        dw_watching_registries.fetch_sub(1, std::memory_order_seq_cst);
    }
}

//! a watch
struct QoreDataWatchRegistry::Watch {
    unsigned id = 0;
    //! the number of the attachment of the debugger that added the watch (qore_program_private::dbg_attachment)
    uint64_t owner = 0;
    //! the kind of the anchor
    DataWatchKind kind = DW_GLOBAL;
    //! the target (a Qore::DataBreakpointTarget hash), referenced
    QoreHashNode* target = nullptr;
    //! the path into the value of the anchor, referenced, or nullptr
    QoreListNode* path = nullptr;
    bool enabled = true;
    //! true when the watch has ended (see expire())
    bool expired = false;
    //! the reason why the watch ended: "scope", "object", "closure" or "size" (static strings)
    const char* end_reason = nullptr;

    //! a global or thread_local variable: the variable that holds the value, referenced
    Var* gvar = nullptr;
    //! true once the watch of the global variable is counted in dw_watched_vars (never for a thread_local variable,
    //! whose writes are not noted)
    bool counted = false;

    //! the snapshot of a thread's value of a thread_local variable
    struct ThreadSnapshot {
        //! the thread
        int tid = 0;
        //! the snapshot, owned, if \a valid
        QoreValue snapshot;
        //! false until the thread takes its snapshot, and after the watch is enabled again
        bool valid = false;
        //! changes with the snapshot: a comparison made against an older snapshot is not applied
        uint64_t gen = 0;
        //! the elements and keys of the snapshot
        size_t elements = 0;
    };
    //! a thread_local variable: the snapshots of the values of the threads that compare it, by the thread's data in
    //! the Program; an entry is added by its thread only, and dropped when the data is deleted (dropThread()), so that
    //! no entry has the address of freed data; \a snapshot, \a elements and \a tid are those of the last snapshot taken
    //! in any thread (DataBreakpointInfo::last_value)
    std::map<ThreadLocalProgramData*, ThreadSnapshot> tl_snaps;

    //! a local variable: the data of its thread in the Program; nullptr once the watch has ended
    ThreadLocalProgramData* tlpd = nullptr;
    //! the thread of a local or closure-bound variable, or of the last snapshot of a thread_local variable
    int tid = 0;
    //! the position of the variable on the thread's stack of local variables (compared, never dereferenced unless
    //! found on the stack)
    const void* block = nullptr;
    int index = -1;
    //! the declaration of the local variable
    const void* decl = nullptr;
    //! the depth of the frame of the local variable (the frame count of the thread's stack in the frame)
    int depth = 0;

    //! a closure-bound variable, referenced
    ClosureVarValue* cvv = nullptr;

    //! a member of an object: the object, with a weak reference (QoreObject::tRef())
    QoreObject* obj = nullptr;
    //! the name of the member
    std::string member;
    //! true once the watch of the object is counted in dw_watched_objs
    bool obj_counted = false;

    //! the registry of the watch, for its count of the watches of global variables and members (refAnchorWatch())
    QoreDataWatchRegistry* reg = nullptr;

    //! the most elements and keys that the value can have
    size_t max_elements = QORE_DATA_BREAKPOINT_MAX_ELEMENTS;
    //! the elements and keys of the snapshot
    size_t elements = 0;

    //! the snapshot of the watched value (see dw_snap_copy()), owned
    QoreValue snapshot;
    //! false for a watch of a local variable enabled from another thread: the thread takes the snapshot at its next
    //! event
    bool snapshot_valid = false;
    //! changes with the snapshot: a comparison made against an older snapshot is not applied
    uint64_t gen = 0;

    bool isLocal() const {
        return kind == DW_LOCAL;
    }

    bool isThreadLocal() const {
        return kind == DW_THREAD_LOCAL;
    }

    //! returns true for the watches that the events check for a deleted object or a released variable
    bool isShared() const {
        return kind == DW_CLOSURE || kind == DW_MEMBER;
    }

    //! returns the variable or object that the writers note, or nullptr
    const void* anchor() const {
        return kind == DW_GLOBAL ? static_cast<const void*>(gvar)
            : (kind == DW_MEMBER ? static_cast<const void*>(obj) : nullptr);
    }
};

//! a watch compared by a thread at an event, copied with references from the registry
struct QoreDataWatchRegistry::Candidate {
    unsigned id = 0;
    DataWatchKind kind = DW_GLOBAL;
    uint64_t gen = 0;
    bool written = false;
    //! true if a writer with no debugger event of the Program changed the anchor: a change does not stop
    bool foreign = false;
    //! the thread of the foreign writer, if known
    int writer_tid = 0;
    bool take_snapshot = false;
    Var* gvar = nullptr;
    const void* block = nullptr;
    int index = -1;
    const void* decl = nullptr;
    int depth = 0;
    ClosureVarValue* cvv = nullptr;
    //! with a weak reference
    QoreObject* obj = nullptr;
    std::string member;
    size_t max_elements = QORE_DATA_BREAKPOINT_MAX_ELEMENTS;
    QoreListNode* path = nullptr;
    QoreValue snapshot;

    // results
    bool expired = false;
    const char* end_reason = nullptr;
    bool update = false;
    bool hit = false;
    //! the new value has more elements than the watch allows: the watch ends after the hit
    bool too_big = false;
    size_t elements = 0;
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
        if (cvv) {
            cvv->deref(xsink);
            cvv = nullptr;
        }
        if (obj) {
            obj->tDeref();
            obj = nullptr;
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

QoreDataWatchRegistry::QoreDataWatchRegistry() : foreign_seen(dw_foreign_seq.load(std::memory_order_acquire)) {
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
    if (w.expired) {
        return;
    }
    if (w.isLocal()) {
        assert(w.tlpd);
        w.tlpd->dbg_data_watches.fetch_sub(1, std::memory_order_relaxed);
    } else if (w.isShared()) {
        shared_count.fetch_sub(1, std::memory_order_relaxed);
    }
}

bool QoreDataWatchRegistry::expire(Watch& w, const char* reason) {
    if (w.expired) {
        return false;
    }
    unlink(w);
    w.expired = true;
    w.end_reason = reason;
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
            dw_watched_var_unref(w->gvar, w->reg);
        }
        w->gvar->deref(&xsink);
    }
    if (w->obj) {
        if (w->obj_counted) {
            dw_watched_obj_unref(w->obj, w->reg);
        }
        w->obj->tDeref();
    }
    if (w->cvv) {
        w->cvv->deref(&xsink);
    }
    if (w->target) {
        w->target->deref(&xsink);
    }
    if (w->path) {
        w->path->deref(&xsink);
    }
    w->snapshot.discard(&xsink);
    for (auto& i : w->tl_snaps) {
        i.second.snapshot.discard(&xsink);
    }
    // a snapshot holds no object strongly; only the last reference of a global or closure-bound variable whose code
    // has released it can run destructors
    xsink.handleExceptions();
}

unsigned QoreDataWatchRegistry::add(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink,
        uint64_t owner, QoreHashNode** check) {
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
    size_t max_elements = QORE_DATA_BREAKPOINT_MAX_ELEMENTS;
    bool max_given = false;
    v = target->getKeyValue("max_elements");
    if (!v.isNothing()) {
        if (v.getType() != NT_INT || v.getAsBigInt() < 1 || v.getAsBigInt() > QORE_DATA_BREAKPOINT_MAX_ELEMENTS) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the most elements ('max_elements') must be an integer "
                "from 1 to %d", QORE_DATA_BREAKPOINT_MAX_ELEMENTS);
            return 0;
        }
        max_elements = static_cast<size_t>(v.getAsBigInt());
        max_given = true;
    }

    std::unique_ptr<Watch> w(new Watch);
    w->reg = this;
    w->owner = owner;
    // releases the watch if it is not added
    struct WatchGuard {
        std::unique_ptr<Watch>& w;
        ~WatchGuard() {
            release(std::move(w));
        }
    } wguard{w};
    w->max_elements = max_elements;

    // the path: hash keys and list indices
    ReferenceHolder<QoreListNode> full_path(xsink);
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
            full_path = np.release();
        }
    }

    // the variable
    qore_program_private* pp = qore_program_private::get(*pgm);
    ValueHolder root_holder(xsink);
    const Var* storage = nullptr;
    // a thread_local variable: the data of the current thread in the Program, if the thread runs its code
    ThreadLocalProgramData* tl_tlpd = nullptr;
    ClosureVarValue* cvv = nullptr;
    ThreadLocalProgramData* tlpd = nullptr;
    dw_lv_block_t* lv_block = nullptr;
    const LocalVarValue* slot = nullptr;
    int f = frame;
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
        storage = gv->getStorage();
        if (storage->isThreadLocal()) {
            // each thread has a value of its own: the value of the current thread is read if it runs the code of the
            // Program (a thread stopped in the debugger), which gives it a snapshot now; a thread that does not, as
            // the thread of a debug server, has no value of the Program's to watch, and none is read (the threads of
            // the Program take their snapshots at their next events)
            ThreadProgramData* tpd = get_thread_program_data_if_any();
            tl_tlpd = tpd ? qore_program_private::findThreadVarDataIfEntered(pgm, tpd, q_gettid()) : nullptr;
            if (tl_tlpd) {
                root_holder = storage->evalThreadValueIfAny();
            }
        } else {
            root_holder = storage->eval();
        }
    } else {
        bool aot_code = false;
        tlpd = ProgramThreadCountContextHelper::getContextFrame(f, xsink, &aot_code);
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
        int p;
        if (tlpd->lvstack.getFrame(f, lv_block, p)) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "frame %d does not exist in the current thread", frame);
            return 0;
        }
        dw_lv_block_t* b = lv_block;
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
        lv_block = b;
        if (slot && slot->local_var) {
            const LocalVar* lv = static_cast<const LocalVar*>(slot->local_var);
            // AOT-compiled native code that keeps the variable in its own storage leaves no value to compare
            if (aot_code && (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_WRITES)) {
                xsink->raiseException("DATA-BREAKPOINT-ERROR", "local variable '%s' of frame %d is kept in native "
                    "storage by AOT-compiled code, so its value cannot be watched", var.c_str(), frame);
                return 0;
            }
            root_holder = slot->eval(xsink);
            if (*xsink) {
                return 0;
            }
        } else {
            slot = nullptr;
            // a closure-bound variable of the frame
            ThreadClosureVariableStack::Block* cb;
            int cp;
            if (!tlpd->cvstack.getFrame(f, cb, cp)) {
                while (cb && !cvv) {
                    while (cp) {
                        --cp;
                        ClosureVarValue* c = cb->var[cp].cvv;
                        if (!c) {
                            cb = nullptr;
                            break;
                        }
                        if (c->id && !strcmp(c->id, var.c_str())) {
                            cvv = c;
                            break;
                        }
                    }
                    if (cvv || !cb) {
                        break;
                    }
                    cb = cb->prev;
                    if (cb) {
                        cp = cb->pos;
                    }
                }
            }
            if (!cvv) {
                xsink->raiseException("DATA-BREAKPOINT-ERROR", "there is no local variable '%s' in frame %d",
                    var.c_str(), frame);
                return 0;
            }
            root_holder = cvv->eval(xsink);
            if (*xsink) {
                return 0;
            }
        }
    }

    // the innermost object on the path: the watch is anchored at its member, as an object has identity, and the hashes
    // and lists before it are values with none (see design/debugger-data-breakpoints.md)
    QoreObject* aobj = nullptr;
    std::string amember;
    size_t anchor_steps = 0;
    {
        // the values read on the path, which keep the objects on it alive while it is followed; a deque, as it never
        // moves its elements, which a ValueHolder cannot be (it has no move constructor)
        std::deque<ValueHolder> held;
        QoreValue cur = *root_holder;
        for (size_t i = 0, e = full_path ? full_path->size() : 0; i < e; ++i) {
            QoreValue step = full_path->retrieveEntry(i);
            if (cur.getType() == NT_OBJECT) {
                if (step.getType() == NT_INT) {
                    xsink->raiseException("DATA-BREAKPOINT-ERROR", "path element %d: the value is an object of class "
                        "'%s', whose members are given by their names, not by a list index", static_cast<int>(i),
                        cur.get<const QoreObject>()->getClassName());
                    return 0;
                }
                QoreObject* o = const_cast<QoreObject*>(cur.get<const QoreObject>());
                QoreStringDataHelper key(step);
                if (qore_object_private::get(*o)->checkMemberForDataWatch(key.c_str(), xsink)) {
                    return 0;
                }
                bool deleted;
                held.emplace_back(qore_object_private::get(*o)->getMemberValueForDataWatch(key.c_str(), deleted),
                    xsink);
                if (deleted) {
                    xsink->raiseException("DATA-BREAKPOINT-ERROR", "the object of class '%s' on the path of the "
                        "target has been deleted", o->getClassName());
                    return 0;
                }
                if (aobj) {
                    aobj->tDeref();
                    w->obj = nullptr;
                }
                aobj = o;
                // the weak reference is held by the watch from now on, so that its guard releases it
                aobj->tRef();
                w->obj = aobj;
                amember = key.c_str();
                anchor_steps = i + 1;
                cur = *held.back();
                continue;
            }
            if (step.getType() == NT_INT) {
                if (cur.getType() != NT_LIST || static_cast<size_t>(step.getAsBigInt())
                        >= cur.get<const QoreListNode>()->size()) {
                    break;
                }
                // referenced, as another thread can remove it from the list through a weak reference (qore#9670)
                held.emplace_back(cur.get<const QoreListNode>()->getReferencedEntry(step.getAsBigInt()), xsink);
                cur = *held.back();
                continue;
            }
            if (cur.getType() != NT_HASH) {
                break;
            }
            QoreStringDataHelper key(step);
            held.emplace_back(qore_hash_private::get(*cur.get<const QoreHashNode>())->getReferencedKeyValueIntern(
                key.c_str()), xsink);
            cur = *held.back();
        }
    }

    // the anchor
    if (aobj) {
        w->kind = DW_MEMBER;
        w->member = amember;
        if (full_path && anchor_steps < full_path->size()) {
            ReferenceHolder<QoreListNode> rest(new QoreListNode(autoTypeInfo), xsink);
            for (size_t i = anchor_steps, e = full_path->size(); i < e; ++i) {
                rest->push(full_path->retrieveEntry(i).refSelf(), xsink);
            }
            w->path = rest.release();
        }
        // the bit is set before the snapshot: a write that tests the write gate after it notes its thread (one that
        // tested the gate before and stores after the snapshot is not noted; see the design note); a check adds no
        // watch, so it does not change the object
        if (!check) {
            dw_watched_obj_ref(aobj, this);
            w->obj_counted = true;
        }
        bool deleted;
        root_holder = qore_object_private::get(*aobj)->getMemberValueForDataWatch(amember.c_str(), deleted);
        if (deleted) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the object of class '%s' on the path of the target has "
                "been deleted", aobj->getClassName());
            return 0;
        }
    } else {
        if (full_path) {
            w->path = full_path->listRefSelf();
        }
        if (storage && storage->isThreadLocal()) {
            // no flag is set: each thread compares its value at its events (see check()); the value of the current
            // thread was read above, if it runs the code of the Program
            w->kind = DW_THREAD_LOCAL;
            storage->ref();
            w->gvar = const_cast<Var*>(storage);
        } else if (storage) {
            w->kind = DW_GLOBAL;
            storage->ref();
            w->gvar = const_cast<Var*>(storage);
            // the flag is set before the snapshot: a write after the snapshot notes its thread; a check adds no
            // watch, so it does not change the variable
            if (!check) {
                dw_watched_var_ref(storage, this);
                w->counted = true;
            }
            root_holder = storage->eval();
        } else if (cvv) {
            w->kind = DW_CLOSURE;
            w->cvv = cvv->refSelf();
            w->tid = q_gettid();
        } else {
            assert(slot);
            w->kind = DW_LOCAL;
            w->tlpd = tlpd;
            w->tid = q_gettid();
            w->block = lv_block;
            w->index = static_cast<int>(slot - &lv_block->var[0]);
            w->decl = slot->local_var;
            // the frame of index f has the frame boundary of depth (frame count - f)
            w->depth = tlpd->lvstack.getFrameCount() - f;
        }
    }

    // the snapshot; none of a thread_local variable when the current thread does not run the code of the Program
    if (!w->isThreadLocal() || tl_tlpd) {
        DataWatchCount cnt(max_elements);
        // no other thread changes a part of the value through a weak reference while it is copied (qore#9670)
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        w->snapshot = dw_snap_copy(dw_descend(*root_holder, w->path), xsink, cnt);
        if (*xsink) {
            return 0;
        }
        if (cnt.over) {
            dw_raise_too_many(var.c_str(), max_elements, "watch", xsink);
            return 0;
        }
        w->elements = cnt.n;
        w->snapshot_valid = true;
        if (w->isThreadLocal()) {
            // the snapshot of the current thread's value
            w->tid = q_gettid();
            Watch::ThreadSnapshot& ts = w->tl_snaps[tl_tlpd];
            ts.tid = w->tid;
            ts.snapshot = w->snapshot.refSelf();
            ts.valid = true;
            ts.elements = w->elements;
        }
    }

    // the normalized target
    ReferenceHolder<QoreHashNode> nt(new QoreHashNode(hashdeclDataBreakpointTarget, xsink), xsink);
    if (*xsink) {
        return 0;
    }
    nt->setKeyValue("var", new QoreStringNode(var.c_str()), xsink);
    if (full_path) {
        nt->setKeyValue("path", full_path->refSelf(), xsink);
    }
    if (local) {
        nt->setKeyValue("frame", static_cast<int64>(frame), xsink);
    }
    nt->setKeyValue("access", new QoreStringNode("write"), xsink);
    if (max_given) {
        nt->setKeyValue("max_elements", static_cast<int64>(max_elements), xsink);
    }
    if (*xsink) {
        return 0;
    }
    w->target = nt.release();

    // a check: the information of the watch, which the guard releases
    if (check) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataBreakpointInfo, xsink), xsink);
        if (*xsink) {
            return 0;
        }
        h->setKeyValue("id", 0, xsink);
        h->setKeyValue("target", w->target->hashRefSelf(), xsink);
        h->setKeyValue("enabled", false, xsink);
        h->setKeyValue("active", true, xsink);
        h->setKeyValue("kind", new QoreStringNode(dw_kind_name(w->kind)), xsink);
        if (w->kind == DW_LOCAL || w->kind == DW_CLOSURE || (w->isThreadLocal() && w->snapshot_valid)) {
            h->setKeyValue("tid", static_cast<int64>(w->tid), xsink);
        }
        if (w->isThreadLocal()) {
            h->setKeyValue("threads", static_cast<int64>(w->tl_snaps.size()), xsink);
        }
        h->setKeyValue("elements", static_cast<int64>(w->elements), xsink);
        h->setKeyValue("last_value", w->snapshot.refSelf(), xsink);
        if (*xsink) {
            return 0;
        }
        *check = h.release();
        return 0;
    }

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
        } else if (ref.isShared()) {
            shared_count.fetch_add(1, std::memory_order_relaxed);
        } else if (ref.isThreadLocal()) {
            tl_count.fetch_add(1, std::memory_order_relaxed);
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
        if (w->isThreadLocal()) {
            tl_count.fetch_sub(1, std::memory_order_relaxed);
        }
    }
    release(std::move(w));
    return 0;
}

int QoreDataWatchRegistry::setEnabled(unsigned id, bool enabled, ExceptionSink* xsink) {
    Var* gvar = nullptr;
    ClosureVarValue* cvv = nullptr;
    QoreObject* obj = nullptr;
    std::string member;
    QoreListNode* path = nullptr;
    size_t max_elements;
    std::string var;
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
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "data breakpoint %u cannot be enabled: it has ended "
                "(reason: %s)", id, w.end_reason ? w.end_reason : "unknown");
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
        if (w.isThreadLocal()) {
            // each thread takes the snapshot of its value at its next event, as no other thread reads it; the last
            // snapshot stays the watch's last value until then
            for (auto& ti : w.tl_snaps) {
                ti.second.valid = false;
                ++ti.second.gen;
            }
            w.enabled = true;
            activate(w);
            return 0;
        }
        // the snapshot of a global or closure-bound variable or a member is taken now, without the lock
        if (w.gvar) {
            w.gvar->ref();
            gvar = w.gvar;
        } else if (w.cvv) {
            cvv = w.cvv->refSelf();
        } else {
            assert(w.obj);
            w.obj->tRef();
            obj = w.obj;
            member = w.member;
        }
        if (w.path) {
            path = w.path->listRefSelf();
        }
        max_elements = w.max_elements;
        QoreValue tv = w.target->getKeyValue("var");
        QoreStringDataHelper vn(tv);
        var = vn.c_str();
    }
    ValueHolder snap(xsink);
    bool deleted = false;
    DataWatchCount cnt(max_elements);
    {
        ValueHolder root(xsink);
        if (gvar) {
            root = gvar->eval();
        } else if (cvv) {
            root = cvv->eval(xsink);
        } else {
            root = qore_object_private::get(*obj)->getMemberValueForDataWatch(member.c_str(), deleted);
        }
        if (!*xsink && !deleted) {
            // as when the watch is added
            QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
            snap = dw_snap_copy(dw_descend(*root, path), xsink, cnt);
        }
    }
    if (gvar) {
        gvar->deref(xsink);
    }
    if (cvv) {
        cvv->deref(xsink);
    }
    if (obj) {
        obj->tDeref();
    }
    if (path) {
        path->deref(xsink);
    }
    if (*xsink) {
        return -1;
    }
    if (deleted) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "data breakpoint %u cannot be enabled: the object of its "
            "member has been deleted", id);
        return -1;
    }
    if (cnt.over) {
        dw_raise_too_many(var.c_str(), max_elements, "watch", xsink);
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
        if (!w.enabled && !w.expired) {
            QoreValue old = w.snapshot;
            w.snapshot = snap.release();
            snap = old;
            w.snapshot_valid = true;
            w.elements = cnt.n;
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
        QoreValue last;
        bool enabled;
        bool active;
        DataWatchKind kind;
        int tid;
        size_t elements;
        const char* end_reason;
        size_t threads;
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
                i.last.discard(xsink);
            }
        }
    } iguard{infos, xsink};
    {
        std::lock_guard<std::mutex> lg(m);
        infos.reserve(watches.size());
        for (auto& i : watches) {
            const Watch& w = *i.second;
            infos.push_back({w.id, w.target->hashRefSelf(), w.snapshot_valid ? w.snapshot.refSelf() : QoreValue(),
                w.enabled, !w.expired, w.kind, w.tid, w.elements, w.end_reason, w.tl_snaps.size()});
        }
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclDataBreakpointInfo->getTypeInfo()), xsink);
    for (auto& i : infos) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataBreakpointInfo, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("id", static_cast<int64>(i.id), xsink);
        // each value is taken before it is stored: the hash releases a value whose member cannot be created
        // (std::bad_alloc), which the guard must not release again (qore#8772)
        h->setKeyValue("target", std::exchange(i.target, nullptr), xsink);
        h->setKeyValue("enabled", i.enabled, xsink);
        h->setKeyValue("active", i.active, xsink);
        h->setKeyValue("kind", new QoreStringNode(dw_kind_name(i.kind)), xsink);
        if (i.kind == DW_LOCAL || i.kind == DW_CLOSURE || (i.kind == DW_THREAD_LOCAL && i.tid)) {
            h->setKeyValue("tid", static_cast<int64>(i.tid), xsink);
        }
        if (i.kind == DW_THREAD_LOCAL) {
            h->setKeyValue("threads", static_cast<int64>(i.threads), xsink);
        }
        h->setKeyValue("elements", static_cast<int64>(i.elements), xsink);
        if (i.end_reason) {
            h->setKeyValue("end_reason", new QoreStringNode(i.end_reason), xsink);
        }
        h->setKeyValue("last_value", std::exchange(i.last, QoreValue()), xsink);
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

void QoreDataWatchRegistry::clear(uint64_t owner) {
    std::map<unsigned, std::unique_ptr<Watch>> old;
    {
        std::lock_guard<std::mutex> lg(m);
        for (auto i = watches.begin(); i != watches.end();) {
            Watch& w = *i->second;
            if (owner && w.owner != owner) {
                ++i;
                continue;
            }
            unlink(w);
            if (w.isThreadLocal()) {
                tl_count.fetch_sub(1, std::memory_order_relaxed);
            }
            // moved without an allocation
            old.insert(watches.extract(i++));
        }
        assert(!watches.empty() || !count.load(std::memory_order_relaxed));
        assert(!watches.empty() || !shared_count.load(std::memory_order_relaxed));
        assert(!watches.empty() || !tl_count.load(std::memory_order_relaxed));
    }
    for (auto& i : old) {
        release(std::move(i.second));
    }
}

void QoreDataWatchRegistry::frameExit(ThreadLocalProgramData* tlpd, int depth, std::vector<unsigned>* expired) {
    std::lock_guard<std::mutex> lg(m);
    for (auto& i : watches) {
        Watch& w = *i.second;
        if (w.isLocal() && w.tlpd == tlpd && w.depth >= depth && expire(w, "scope") && expired) {
            expired->push_back(w.id);
        }
    }
}

void QoreDataWatchRegistry::localEntryRemoved(ThreadLocalProgramData* tlpd, const void* block, int index) {
    std::lock_guard<std::mutex> lg(m);
    for (auto& i : watches) {
        Watch& w = *i.second;
        if (!w.isLocal() || w.tlpd != tlpd) {
            continue;
        }
        if (w.block == block) {
            if (w.index == index) {
                w.block = nullptr;
            } else if (w.index > index) {
                --w.index;
            }
            continue;
        }
        // the entries in the blocks above move as well, the first one of a block to the end of the block below it
        for (const dw_lv_block_t* b = tlpd->lvstack.curr; b && b != block; b = b->prev) {
            if (b == w.block) {
                if (w.index) {
                    --w.index;
                } else {
                    w.block = b->prev;
                    w.index = QORE_THREAD_STACK_BLOCK - 1;
                }
                break;
            }
        }
    }
}

void qore_data_watch_local_entry_removed(const ThreadLocalVariableData& lvstack, const void* block, int index) {
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    assert(tlpd && &tlpd->lvstack == &lvstack);
    // the watches of the local variables of the thread, enabled or not
    if (tlpd->dbg_data_watches.load(std::memory_order_relaxed)) {
        qore_program_private::get(*tlpd->pgm)->data_watches.localEntryRemoved(tlpd, block, index);
    }
}

void QoreDataWatchRegistry::dropThread(ThreadLocalProgramData* tlpd) {
    // the snapshots of the thread's values of thread_local variables, released without the lock
    std::vector<QoreValue> released;
    ExceptionSink xsink;
    {
        std::lock_guard<std::mutex> lg(m);
        // a watch has at most one snapshot of the thread; with no memory for the list, the snapshots are released
        // under the lock, which runs no code: a snapshot holds no object strongly
        unsigned tl = tl_count.load(std::memory_order_relaxed);
        if (tl) {
            try {
                released.reserve(tl);
            } catch (std::bad_alloc&) {
            }
        }
        for (auto& i : watches) {
            Watch& w = *i.second;
            if (w.isLocal() && w.tlpd == tlpd) {
                expire(w, "scope");
            } else if (w.isThreadLocal()) {
                auto ti = w.tl_snaps.find(tlpd);
                if (ti == w.tl_snaps.end()) {
                    continue;
                }
                if (released.size() < released.capacity()) {
                    released.push_back(ti->second.snapshot);
                } else {
                    ti->second.snapshot.discard(&xsink);
                }
                w.tl_snaps.erase(ti);
            }
        }
    }
    for (QoreValue& v : released) {
        v.discard(&xsink);
    }
    // a snapshot holds no object strongly: no destructor runs
    xsink.handleExceptions();
}

QoreListNode* QoreDataWatchRegistry::check(ThreadLocalProgramData* tlpd, ExceptionSink* xsink, bool report,
        std::vector<unsigned>* expired, QoreListNode** foreign) {
    if (foreign) {
        *foreign = nullptr;
    }
    // the watched global variables and objects that the thread wrote since its last event
    DataWatchWrites& tw = data_watch_writes;
    bool owns = tlpd->dbg_data_watches.load(std::memory_order_relaxed);
    bool shared = shared_count.load(std::memory_order_relaxed);
    // the watches of thread_local variables, whose values every thread compares; not while the thread releases its
    // values of thread_local variables (at its end, or between the tasks of a pool), whose destructors can run events:
    // the release changes no value that code wrote, and the end of the thread drops its snapshots with its data
    bool tl = tl_count.load(std::memory_order_relaxed) && !thread_local_vars_finalizing();
    // the records of writers with no debugger event of the Program, only when the changes can be reported
    bool foreign_pending = report && foreign
        && dw_foreign_seq.load(std::memory_order_acquire) != foreign_seen.load(std::memory_order_relaxed);
    if (tw.empty() && !tlpd->dbg_writes_overflow && !owns && !shared && !tl && !foreign_pending) {
        return nullptr;
    }
    DataWatchWrites writes = tw;
    tw.n = 0;
    const QoreProgram* pgm = tlpd->pgm;
    // the thread wrote more anchors at the events of this Program than the set holds: all its watches of global
    // variables and members are compared
    bool overflowed = tlpd->dbg_writes_overflow;
    tlpd->dbg_writes_overflow = false;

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

    // the anchors and threads of the foreign writers since the last event of the Program that processed them
    std::vector<std::pair<const void*, int>> frecs;
    bool foverflow = false;
    {
        std::lock_guard<std::mutex> lg(m);
        if (foreign_pending) {
            uint64_t seen = foreign_seen.load(std::memory_order_relaxed);
            uint64_t cur = dw_foreign_seq.load(std::memory_order_acquire);
            if (cur - seen > DW_FOREIGN_RING) {
                // more records than the ring keeps: every watch of a global variable or member is compared
                foverflow = true;
                seen = cur;
            } else {
                while (seen < cur) {
                    uint64_t s = seen + 1;
                    DataWatchForeignSlot& slot = dw_foreign_ring[s % DW_FOREIGN_RING];
                    // a record whose writer has not stored it yet is processed at a later event
                    if (slot.seq.load(std::memory_order_acquire) != s) {
                        break;
                    }
                    const void* a = slot.anchor.load(std::memory_order_acquire);
                    const QoreProgram* wpgm = slot.pgm.load(std::memory_order_acquire);
                    int wtid = slot.tid.load(std::memory_order_acquire);
                    // a writer that took the slot again since the sequence number was read may have stored a field
                    // read here: then the sequence number has moved on by the size of the ring (the fields are
                    // stored with release ordering after it is taken), and the record is lost, as in an overflow
                    uint64_t now = dw_foreign_seq.load(std::memory_order_acquire);
                    if (now - s >= DW_FOREIGN_RING) {
                        foverflow = true;
                        seen = now;
                        frecs.clear();
                        break;
                    }
                    // the write of a thread at the events of this Program is compared by the writing thread at its
                    // next event (see dw_note())
                    if (wpgm != pgm) {
                        frecs.emplace_back(a, wtid);
                    }
                    seen = s;
                }
            }
            foreign_seen.store(seen, std::memory_order_relaxed);
        }
        for (auto& i : watches) {
            Watch& w = *i.second;
            if (w.expired) {
                continue;
            }
            // the object of a member deleted, or a closure-bound variable that only the watches and the comparisons
            // hold: no code can change the value any more (also for a watch that is disabled)
            if (w.kind == DW_MEMBER && !w.obj->isValid()) {
                if (expire(w, "object") && expired) {
                    expired->push_back(w.id);
                }
                continue;
            }
            if (w.kind == DW_CLOSURE) {
                // each watch of the variable (also one that ended) and each candidate of this comparison holds a
                // reference; the candidates of a comparison in another thread can only delay the end
                int holders = 0;
                for (auto& j : watches) {
                    if (j.second->cvv == w.cvv) {
                        ++holders;
                    }
                }
                for (auto& c : cands) {
                    if (c.cvv == w.cvv) {
                        ++holders;
                    }
                }
                if (w.cvv->references.load(std::memory_order_acquire) <= holders) {
                    if (expire(w, "closure") && expired) {
                        expired->push_back(w.id);
                    }
                    continue;
                }
            }
            if (!w.enabled) {
                continue;
            }
            bool written = false;
            bool fgn = false;
            int wtid = 0;
            switch (w.kind) {
                case DW_LOCAL:
                    if (w.tlpd != tlpd) {
                        continue;
                    }
                    break;
                case DW_CLOSURE:
                    // only a thread that runs the code of the variable (its frame or a closure that holds it) can
                    // write it, except through a reference
                    if (!tlpd->cvstack.hasCvv(w.cvv)) {
                        continue;
                    }
                    break;
                case DW_THREAD_LOCAL:
                    // the thread compares its own value, which only it changes, at each of its events
                    if (!tl) {
                        continue;
                    }
                    break;
                case DW_GLOBAL:
                case DW_MEMBER: {
                    const void* a = w.anchor();
                    // the writes that the thread made at the events of this Program; the code of another Program is
                    // a foreign writer for this one, and its write comes as a record (see dw_note())
                    bool found = overflowed;
                    for (unsigned wi = 0; wi < writes.n; ++wi) {
                        if (writes.anchors[wi] == a && writes.pgms[wi] == pgm) {
                            found = true;
                        }
                    }
                    if (!found) {
                        if (foverflow) {
                            fgn = true;
                        } else {
                            for (auto& r : frecs) {
                                if (r.first == a) {
                                    fgn = true;
                                    wtid = r.second;
                                }
                            }
                        }
                        if (!fgn) {
                            continue;
                        }
                    }
                    written = true;
                    break;
                }
            }
            // the snapshot of the thread's value of a thread_local variable, which the thread adds; its first one is
            // taken now, without a comparison
            Watch::ThreadSnapshot* ts = nullptr;
            if (w.isThreadLocal()) {
                ts = &w.tl_snaps[tlpd];
                ts->tid = q_gettid();
            }
            cands.emplace_back();
            Candidate& c = cands.back();
            c.id = w.id;
            c.kind = w.kind;
            c.gen = ts ? ts->gen : w.gen;
            c.written = written;
            c.foreign = fgn;
            c.writer_tid = wtid;
            c.take_snapshot = !report || !(ts ? ts->valid : w.snapshot_valid);
            if (w.gvar) {
                w.gvar->ref();
                c.gvar = w.gvar;
            }
            if (w.cvv) {
                c.cvv = w.cvv->refSelf();
            }
            if (w.obj) {
                w.obj->tRef();
                c.obj = w.obj;
                c.member = w.member;
            }
            c.block = w.block;
            c.index = w.index;
            c.decl = w.decl;
            c.depth = w.depth;
            c.max_elements = w.max_elements;
            if (w.path) {
                c.path = w.path->listRefSelf();
            }
            c.snapshot = ts ? ts->snapshot.refSelf() : w.snapshot.refSelf();
        }
    }
    // the writes that the thread made at the events of this Program are recorded again for the other Programs that
    // watch the anchors, if another Program has watches of global variables or members: they got a record when an
    // anchor was first noted since the last event, and none of the later writes, whose value they compare now (a
    // write that the set did not hold got a record of its own).  A write that the thread made at the events of
    // another Program is kept for the next event of that Program (whose mark of overflow is in the thread's data in
    // that Program); a write of an anchor that no watch watches any more is dropped
    bool others = dw_others_watch(*this);
    for (unsigned wi = 0; wi < writes.n; ++wi) {
        bool own = writes.pgms[wi] == pgm;
        if ((own && !others) || !dw_anchor_watched(writes.anchors[wi])) {
            continue;
        }
        if (own) {
            dw_note_foreign(writes.anchors[wi], pgm);
        } else {
            tw.add(writes.anchors[wi], writes.pgms[wi]);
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
    bool foreign_hits = false;
    for (unsigned round = 0; !pending.empty() && round < 100; ++round) {
        bool any = false;
        for (Candidate* cp : pending) {
            Candidate& c = *cp;
            ValueHolder root(xsink);
            switch (c.kind) {
                case DW_GLOBAL:
                    root = c.gvar->eval();
                    break;
                case DW_THREAD_LOCAL:
                    // the thread's value; a thread with none reads no value, which it would get
                    root = c.gvar->evalThreadValueIfAny();
                    break;
                case DW_CLOSURE:
                    root = c.cvv->eval(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    break;
                case DW_MEMBER: {
                    bool deleted;
                    root = qore_object_private::get(*c.obj)->getMemberValueForDataWatch(c.member.c_str(), deleted);
                    if (deleted) {
                        c.expired = true;
                        c.end_reason = "object";
                        any = true;
                        continue;
                    }
                    break;
                }
                case DW_LOCAL: {
                    if (tlpd->lvstack.getFrameCount() < c.depth) {
                        c.expired = true;
                        c.end_reason = "scope";
                        any = true;
                        continue;
                    }
                    const LocalVarValue* slot = dw_get_live_slot(tlpd->lvstack, c.block, c.index);
                    if (!slot || slot->frame_boundary || slot->local_var != c.decl) {
                        c.expired = true;
                        c.end_reason = "scope";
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
                    break;
                }
            }
            ValueHolder cur_holder(xsink);
            {
                QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
                cur_holder = dw_descend(*root, c.path).refSelf();
            }
            const QoreValue cur = *cur_holder;
#ifdef DEBUG
            data_watch_compare_gate();
#endif
            // compared and copied in one state: no other thread changes a part of the value through a weak reference
            // meanwhile (qore#9670)
            QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
            if (c.take_snapshot) {
                DataWatchCount cnt(c.max_elements);
                c.new_snapshot = dw_snap_copy(cur, xsink, cnt);
                if (*xsink) {
                    return nullptr;
                }
                if (cnt.over) {
                    c.expired = true;
                    c.end_reason = "size";
                } else {
                    c.update = true;
                    c.elements = cnt.n;
                }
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
            DataWatchCount cnt(c.max_elements);
            c.new_snapshot = dw_snap_copy(cur, xsink, cnt);
            if (*xsink) {
                return nullptr;
            }
            // a new value with more elements than the watch allows is reported, and then the watch ends
            c.too_big = cnt.over;
            c.elements = cnt.n;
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
                    if (expire(w, c.end_reason) && expired) {
                        expired->push_back(w.id);
                    }
                    continue;
                }
                // the snapshot of the thread's value of a thread_local variable, which only the thread drops (with
                // its data)
                Watch::ThreadSnapshot* ts = nullptr;
                if (w.isThreadLocal()) {
                    auto ti = w.tl_snaps.find(tlpd);
                    assert(ti != w.tl_snaps.end());
                    if (ti == w.tl_snaps.end()) {
                        c.hit = false;
                        continue;
                    }
                    ts = &ti->second;
                }
                uint64_t& gen = ts ? ts->gen : w.gen;
                QoreValue& snap = ts ? ts->snapshot : w.snapshot;
                bool& snap_valid = ts ? ts->valid : w.snapshot_valid;
                // another thread compared the watch, or it was enabled again, since the snapshot was read: the
                // comparison is made again against the new snapshot
                if (gen != c.gen) {
                    released.push_back(c.snapshot);
                    released.push_back(c.new_snapshot);
                    released.push_back(c.new_value);
                    c.snapshot = snap.refSelf();
                    c.new_snapshot = QoreValue();
                    c.new_value = QoreValue();
                    c.gen = gen;
                    c.take_snapshot = !report || !snap_valid;
                    c.update = false;
                    c.hit = false;
                    c.too_big = false;
                    retry.push_back(cp);
                    continue;
                }
                c.update = false;
                if (c.too_big) {
                    // the old value is reported and stays the last snapshot of the watch, which ends
                    c.old_snapshot = snap.refSelf();
                    released.push_back(c.new_snapshot);
                    c.new_snapshot = QoreValue();
                    ++gen;
                    if (ts) {
                        // the thread's snapshot is the last value of the watch
                        released.push_back(w.snapshot);
                        w.snapshot = snap.refSelf();
                        w.snapshot_valid = snap_valid;
                        w.elements = ts->elements;
                        w.tid = ts->tid;
                    }
                    if (expire(w, "size") && expired) {
                        expired->push_back(w.id);
                    }
                } else {
                    if (ts) {
                        // the last snapshot of the watch, in any thread
                        released.push_back(w.snapshot);
                        w.snapshot = c.new_snapshot.refSelf();
                        w.snapshot_valid = true;
                        w.tid = ts->tid;
                        ts->elements = c.elements;
                    }
                    c.old_snapshot = snap;
                    snap = c.new_snapshot;
                    c.new_snapshot = QoreValue();
                    snap_valid = true;
                    w.elements = c.elements;
                    ++gen;
                }
                if (c.hit) {
                    c.target = w.target->hashRefSelf();
                    if (c.foreign) {
                        foreign_hits = true;
                    } else {
                        hits = true;
                    }
                }
            }
        }
        for (QoreValue& v : released) {
            v.discard(xsink);
        }
        pending.swap(retry);
    }
    if (!hits && !foreign_hits) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(xsink);
    ReferenceHolder<QoreListNode> frv(xsink);
    for (auto& c : cands) {
        if (!c.hit || !c.target) {
            continue;
        }
        ReferenceHolder<QoreListNode>& l = c.foreign ? frv : rv;
        if (!l) {
            l = new QoreListNode(hashdeclDataBreakpointHit->getTypeInfo());
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataBreakpointHit, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("id", static_cast<int64>(c.id), xsink);
        // each value is taken before it is stored: the hash releases a value whose member cannot be created
        // (std::bad_alloc), which the guard must not release again (qore#8772)
        h->setKeyValue("target", std::exchange(c.target, nullptr), xsink);
        // the snapshot: an object in it is a weak reference, which gives the object while it exists
        h->setKeyValue("old_value", std::exchange(c.old_snapshot, QoreValue()), xsink);
        h->setKeyValue("new_value", std::exchange(c.new_value, QoreValue()), xsink);
        if (c.foreign) {
            h->setKeyValue("foreign", true, xsink);
            if (c.writer_tid) {
                h->setKeyValue("writer_tid", static_cast<int64>(c.writer_tid), xsink);
            }
        }
        l->push(h.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (foreign && frv) {
        *foreign = frv.release();
    }
    return rv.release();
}
