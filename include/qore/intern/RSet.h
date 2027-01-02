/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  RSet.h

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

#ifndef _QORE_INTERN_RSETHELPER_H

#define _QORE_INTERN_RSETHELPER_H

#include "qore/intern/RSection.h"
#include "qore/vector_set"
#include "qore/vector_map"

#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class RSet;
class RSetHelper;
class RSetDerefHelper;
class QoreRemovedValueTracker;

#ifdef DEBUG
//! Returns the number of recursive sets that scans in the current thread have created
/** A scan that finds the sets it would compute already in place creates none; see dbg_get_rset_create_count().
*/
DLLLOCAL int64 q_get_rset_create_count();

//! Returns the number of objects that recursive-reference scans have entered in the current thread
/** A scan takes the rsection of every object it enters and follows all of its references, so this is the cost
    of the scans a thread has made; see dbg_get_scan_object_count().
*/
DLLLOCAL int64 q_get_scan_object_count();

//! Returns the number of references that recursive-reference scans have followed in the current thread
/** A scan follows each reference of the graph it walks once, so this is the work of the scans a thread has made,
    which grows with the size of the graphs they walk; see dbg_get_scan_edge_count().
*/
DLLLOCAL int64 q_get_scan_edge_count();

//! Returns the number of regions whose dependencies scans in the current thread have walked
/** RSetHelper::regionCurrent() walks the regions a region depends on unless the region was found current since the
    last event that could have changed that; see RRegion::invalidations and dbg_get_region_walk_count().
*/
DLLLOCAL int64 q_get_region_walk_count();

//! Returns the number of times a scan in the current thread gave up a pass and waited to start over
/** A pass is given up when the scan cannot take the r-section of an object it has to enter; it registers a
    notification with the owner, releases everything it holds and waits.  Tests use this to verify that a
    contended workload really does exercise that path; see dbg_get_rset_restart_count().
*/
DLLLOCAL int64 q_get_rset_restart_count();

//! Returns the number of times a dereference in the current thread took an object's exclusive r-section
/** A dereference of an object that is in no recursive set has nothing to decide and takes no lock at all, so
    this stays put while threads call methods on a shared object that is not part of a cycle.  A dereference
    that has to rescan takes the r-section once per pass; see dbg_get_deref_rsection_count().
*/
DLLLOCAL int64 q_get_deref_rsection_count();

//! Records that a dereference took an object's exclusive r-section
DLLLOCAL void q_inc_deref_rsection_count();

//! Returns the number of dereferences in the current thread that took the locking path
/** A dereference with nothing to decide releases its reference with no lock (RObject::tryFastDeref()); every other
    one constructs a robject_dereference_helper, which takes the object's rlck; see dbg_get_deref_locked_count().
*/
DLLLOCAL int64 q_get_deref_locked_count();
#endif

class RObject;
class RSetOrphans;

//! A closed region: the part of the graph walked by a committed scan that cannot reach the scan's root
/** A scan that commits has found the strongly connected components of everything reachable from its root; a
    component other than the root's cannot reach the root, and one whose every edge leads into such a component, or
    into a region the scan skipped because it was current, has a completely known subgraph.  Those components make up
    the region.  A later scan does not enter an object of a current region (other than in its own root's component):
    nothing in it can reach that scan's root either.

    A region is current while no edge has been added to any of its objects since it was recorded (the object's
    RObject::edgesAdded() sets \c invalid), no object has been taken out of it by a later scan, the untracked edge
    epoch is the one it recorded, and every region it depends on is current.  Removing an edge never ends currency:
    it cannot make a node reach a root it could not reach before.

    Reference counted: each object holds a reference to its region and each region to the regions it depends on,
    which only exist longer than it (a region only depends on regions recorded before it), so the references cannot
    form a cycle.  See design/dgc.md, "Closed regions".
*/
class RRegion {
public:
    //! set when an edge is added to an object of the region, or an object is taken out of it
    std::atomic_bool invalid{false};
    //! RSet::untracked_edge_epoch as read by the scan that recorded the region
    const unsigned epoch;
    //! the regions that edges from the region's objects enter; each is referenced
    std::vector<RRegion*> deps;
    //! objects of closed recursive sets that edges from the region's objects enter, each held with a weak reference
    /** A closed set references nothing outside it, so it is a complete region of its own for as long as it is
        closed; the region is only current while each of these objects is still in a closed set.
    */
    std::vector<RObject*> closed_deps;

    //! RRegion::invalidations as read by the RSetHelper::regionCurrent() call that last found the region current, or 0
    std::atomic<uint64_t> current_at{0};

    //! Counts the events that can make a current region no longer current
    /** A region is current while it is not invalid, its epoch is RSet::untracked_edge_epoch, each of its closed
        dependencies is in a closed set and each region it depends on is current.  Each event that can change one of
        these increments the count after it is made: a region marked invalid (invalidate()), an object of a closed
        set leaving it (closedSetLeft()) and an untracked edge.  A region found current when the count was N stays
        current while the count is N, so RSetHelper::regionCurrent() decides it without walking the regions it
        depends on again; a chain of objects built head first adds a region per object depending on the previous
        one, and walking them in every scan made building the chain quadratic.  Starts at 1, so a region never
        found current never matches.
    */
    DLLLOCAL static std::atomic<uint64_t> invalidations;

    DLLLOCAL explicit RRegion(unsigned epoch) : epoch(epoch) {
    }

    //! Marks the region invalid
    DLLLOCAL void invalidate() {
        if (!invalid.exchange(true, std::memory_order_seq_cst)) {
            invalidations.fetch_add(1, std::memory_order_seq_cst);
        }
    }

    //! Records that an object left a closed recursive set, after its flag is cleared; see invalidations
    DLLLOCAL static void closedSetLeft() {
        invalidations.fetch_add(1, std::memory_order_seq_cst);
    }

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! Releases a reference; deletes the region, and releases the ones it depends on, with the last one
    DLLLOCAL static void deref(RRegion* r) noexcept;

private:
    std::atomic<int> refs{1};
    //! Intrusive link used by deref() when a region's reference count reaches 0 (allocation-free iterative teardown)
    RRegion* deref_next = nullptr;

    DLLLOCAL ~RRegion() = default;
};

//! Returns true if this thread has a dereference of the object in progress; for assertions
DLLLOCAL bool qore_robject_deref_inprogress_on_this_thread(const RObject* o);
#ifdef DEBUG
//! Debug hook: called from RObject::tDeref() right before deleteObject() (qore#9652)
DLLLOCAL void qore_dbg_dgc_note_tderef_delete(const RObject* obj) noexcept;
#endif

class RObject {
    friend class robject_dereference_helper;

public:
    // read-write lock with special rsection handling
    mutable RSectionLock rml;
    // weak references
    QoreReferenceCounter tRefs;

    //! the generation (qore_fork_vanished_generation) in which a thread of this process last counted itself under rlck
    /** Written under rlck.  A stamp from an earlier generation means that rwaiting, ref_waiting, rref_waiting,
        rcond's waiters and rref_wait count only threads that do not exist in this child of fork() (forkStale(),
        repairForkIntern()).  In the padding after tRefs, so that no member of RObject or of its subclasses moves
        (checked in RSet.cpp).  A new object has no counts, so it starts current: an object created in a child of
        fork() is never repaired.  qore_fork_vanished_generation is only written in the child handler of fork(),
        before the child has another thread, so a plain load is enough.
    */
    uint32_t fork_gen = qore_fork_vanished_generation;

    // ensures atomicity of robject reference counting and notification actions
    mutable QoreThreadLock rlck;

    QoreCondition rcond; // condition variable (used with rlck)

    int rscan = 0,          // TID flag for starting a recursive scan
        rcount = 0,         // the number of unique recursive references to this object
        rwaiting = 0,       // the number of threads waiting for a scan of this object
        ref_inprogress = 0, // the number of dereference actions in progress
        ref_waiting = 0,    // the number of threads waiting on a dereference action to complete
        rref_waiting = 0;   // the number of threads waiting on an rset invalidation to complete

#ifdef DEBUG
    //! the number of deleting dereferences waiting for other dereferences to complete; see derefDone()
    int dbg_del_waiting = 0;
#endif

    //! The number of references released in the locking path (deref()), written under rlck; wraps around
    /** A dereference that decided to delete the object tells the references counted at its decision that have been
        released since from references taken since with it (qore_object_private::takeLastDeleteReference(),
        takeCollectDeleteReference(), qore#7509): every release made since is made there, as the count was zero, or as
        the object is in a recursive set or has a collection pending (see collect_pending)
    */
    unsigned locked_releases = 0;

    //! The number of dereferences that have decided to collect the object and have not marked it yet
    /** Raised under rlck while the decision's rsection is held, so while the object is in a committed recursive set,
        whose releases are made in the locking path; tryFastDeref() leaves the releases to that path while it is not
        zero, also once a change of the graph has taken the object out of its set, so that they are counted in
        locked_releases (qore#7509).  Lowered under rlck when the dereference marks the object or abandons.
    */
    std::atomic<int> collect_pending{0};

    //! Whether the last scan rooted at this object had to assign a recursive set
    /** Chooses the mode of the next scan started here.  A scan that changes nothing can share the rsection of
        every object it enters with other scans, but a scan that finds it has to change a set has to walk the
        graph again with the rsection to itself, so guessing wrong costs a second walk.  The last outcome is a
        good guess: an object whose graph has settled keeps finding the same sets, and an object that is
        having a cycle built around it keeps changing them.  True to begin with, because the first scan of a
        new object nearly always assigns a set.
    */
    std::atomic_bool scan_wrote{true};

    //! The number of scans trying the lock of a container in this object's private data right now
    /** A Pattern B container (a Queue, a TreeMap, ...) reports its values to a scan under its own lock, which the
        scan only tries: a scan that finds it held cannot read the values, and makes a scan due at this object again
        (privateScanContended()).  The lock can be released, and this object dereferenced, between the try and that
        mark; while this count is non-zero a dereference therefore treats a scan as due, as for deferred_scan.  See
        design/dgc.md, "A container that a scan finds locked".

        In the padding after scan_wrote, so that no member of RObject or of its subclasses moves; at most one per
        thread, so it cannot overflow (MAX_QORE_THREADS is below its range; asserted in RSet.cpp).
    */
    std::atomic<uint16_t> private_scan_tries{0};

    //! Advanced every time an edge from this object may have been added without a scan of it following
    /** The object's recursive set records the references between its members when a scan assigns or confirms it.
        An edge added between members afterwards is missing from those counts, so the set reads the reference it
        makes as one from outside the set, and keeps a verdict of "cannot delete" that is no longer true.  An edge
        that a scan of the object follows is counted by that scan; edgesAdded() is called for every other one, and
        by RSetHelper for the object a scan starts at, and RSet::edgesUnchangedSinceScan() compares the count with
        scan_edge_gen.  See design/dgc.md, "Knowing that a set's counts are current".

        Removing an edge needs no mark here: it only lowers the number of references from inside the set, so it
        cannot make a verdict of "cannot delete" wrong.  A value that a container gives up without a scan can make a
        verdict of "can delete" wrong, which remove_gen covers.
    */
    std::atomic<unsigned> edge_gen{0};

    //! edge_gen as read by the scan that last assigned or confirmed the object's recursive set
    /** Read before the scan follows the object's edges, so an edge added while the scan runs leaves the two
        different.  Atomic because RSet::canDelete() reads it with no lock of the object.
    */
    std::atomic<unsigned> scan_edge_gen{0};

    //! Advanced every time a value is taken out of a container of this object and handed to the caller
    /** Containers whose values the object scanner reports through private data (Pattern B in design/dgc.md) hand
        a value they give up to the caller with the container's reference, under the container's own lock and with
        no scan of the object.  A recursive set that counted the container's reference as internal then reads the
        same number of references as before, now held from outside the set, so its counts look exact and the set can
        be collected while the caller still holds the value.  A value that is released instead lowers the count
        below the one recorded, which RSet::canDelete() already treats as stale.  edgesRemoved() is called for every
        value handed over, and RSet::canDelete() collects a set only while every member's generation is the one
        recorded by the scan that assigned or confirmed it (scan_remove_gen).  See design/dgc.md, "Values handed
        out by a container".
    */
    std::atomic<unsigned> remove_gen{0};

    //! remove_gen as read by the scan that last assigned or confirmed the object's recursive set
    /** Read before the scan follows the object's edges, so a value handed out while the scan runs leaves the two
        different.  Atomic because RSet::canDelete() reads it with no lock of the object.
    */
    std::atomic<unsigned> scan_remove_gen{0};

    // The scan generation: incremented every time a committed scan assigns this object's recursive set,
    // so a thread that sampled an older value knows that another thread has scanned this object since.
    // Atomic because it is sampled without holding any lock, before waiting for the scan lock (see
    // RScanHelper in lib/RSet.cpp).
    std::atomic_int rcycle{0};

    //! The number of scans started at this object that are in progress
    /** A scan that confirms the recursive sets it finds in place advances the scan generation of the object it
        started at, and of every object it enters for which this is non-zero: the scans in progress there, which
        sampled the generation before, can then take its result as current once they have waited for another thread
        (RScanHelper::needScan()) instead of walking the same set again.  Advancing it for every object entered would
        make every scan that changes nothing a writer of every object of a shared graph.  See design/dgc.md, "A scan
        waits for the scan it collided with to complete".  At most one per thread, so it cannot overflow
        (MAX_QORE_THREADS is below its range; asserted in RSet.cpp).
    */
    std::atomic<uint16_t> scan_awaiting{0};

    // the number of "real" refs (i.e. refs not possibly part of a recursive graph)
    // atomic because it is read without rlck in some paths (customDeref, scanMembersIntern)
    std::atomic_int rrefs{0};

    //! The recursive set this object belongs to, or nullptr when it is in none
    /** Written only under the rsection held exclusively, by setRSet() and removeInvalidateRSetIntern().

        Atomic because a dereference reads it with no lock at all to decide whether it has anything to do:
        an object that is in no recursive set has no collection decision to make, so
        qore_object_private::customDeref() and ClosureVarValue::deref() return on a plain load instead of
        upgrading to the exclusive rsection.  See design/dgc.md, "A dereference that has nothing to decide
        takes no lock".

        Invariant: a null rset implies rcount == 0.  setRSet() is the only function that assigns a non-zero
        rcount and it is passed 0 whenever the set is null (asserted there); removeInvalidateRSetIntern()
        clears both.  The lock-free dereference path relies on this to skip the rcount comparison it cannot
        read atomically.
    */
    std::atomic<RSet*> rset{nullptr};

    //! The object's recursive set while that set is closed, otherwise nullptr
    /** A set is closed when no value of any of its nodes references a node outside the set. Nothing in such a
        set can reach a node that a scan started outside it is examining, so the set can never become part of a
        larger cycle and a scan that reaches one of its objects does not enter it; see
        RSetHelper::checkNode(RObject&).

        Assigned by setRSet() under the object's rsection and cleared by RSet::invalidateIntern(). The mark is
        only accurate while nothing can add a reference out of the set without a scan that enters it;
        design/dgc.md states the three rules that establish this (lvalue assignments, object removals through
        clearRSetClosed(), and valuesCanChangeWithoutScan() for private data containers).

        Read without any lock and never dereferenced: it is only compared with the set that the scan started
        in, and it is never assigned to point at a set the object is not in, so a stale read can only make the
        scan enter a set it could have skipped.
    */
    std::atomic<RSet*> rclosed{nullptr};

    // reference count
    std::atomic_int& references;

    // These are separate members rather than bit-fields packed into one storage unit.
    // needs_is_valid is read with no lock at all, from isValid() on the scan path, while
    // deferred_scan and rref_wait are written under rlck.  Writing a bit-field is a
    // read-modify-write of the whole storage unit it lives in, so packing them together made
    // every deferred_scan write overlap the needs_is_valid read: a data race that can lose the
    // write, or -- on a weakly ordered machine -- publish a byte in which needs_is_valid has been
    // clobbered, which decides whether a scan asks the object whether it may be deleted at all.
    // Distinct objects are distinct memory locations, so unpacking them removes the overlap.

    //! do we need to make a scan when the object is eligible for it?  written under rlck
    /** Atomic because tryFastDeref() reads it with no lock: a dereference that would have to make the deferred scan
        takes the locking path.
    */
    std::atomic_bool deferred_scan;
    // do we need to call isValidImpl()?  set at construction and never written again
    bool needs_is_valid;
    //! set by the dereference that collects a closure-bound variable with its recursive set; see claimCollection()
    /** In the padding after needs_is_valid, so that no member of RObject or of its subclasses moves.
    */
    std::atomic_bool collection_claimed{false};
    // the number of rset invalidations in progress; written under rlck
    /** A count rather than a flag: a scan deferred while the object has real references invalidates the recursive
        set recorded for it, and more than one thread can be doing that at once, so the real references may only
        be released once the last of them has finished.
    */
    unsigned rref_wait;

#ifdef DEBUG
    //! returns the recursive set of the object, or nullptr (used by unit tests)
    DLLLOCAL RSet* dbgGetRSet() const {
        return rset.load(std::memory_order_acquire);
    }
#endif

    DLLLOCAL RObject(std::atomic_int& n_refs, bool niv = false) :
        references(n_refs), deferred_scan(false), needs_is_valid(niv), rref_wait(0) {
    }

    DLLLOCAL virtual ~RObject();

    //! Returns true if the counts under rlck can include threads that do not exist in this child of fork()
    /** True when no thread of this process has counted itself under rlck since the fork() (see fork_gen); called with
        rlck held, where a thread is about to count itself, to wait or to wake the waiters.
    */
    DLLLOCAL bool forkStale() const {
        return fork_gen != qore_fork_vanished_generation;
    }

    //! Makes the counts under rlck current if no thread of this process has counted itself there since fork()
    DLLLOCAL void checkForkIntern() {
        if (forkStale()) {
            repairForkIntern();
        }
    }

    //! Drops the waiters, the scan lock and the set invalidations of threads that do not exist in this child of fork()
    /** Called with rlck held when forkStale() is true: every thread of this process that counted itself under rlck
        made the stamp current first, so the waiters (rwaiting, ref_waiting, rref_waiting) and the set invalidations in
        progress (rref_wait) were counted by threads that do not exist; the forking thread is not in a scan while it
        calls fork() (scan_slots_fork_child()).  The condition is initialized again rather than broadcast to.  The
        dereferences in progress (ref_inprogress) are not dropped, as the forking thread can be in one; see
        design/fork-handlers.md, "Counts of vanished threads".  Out of line, as it is only reached in a child of fork().
    */
    DLLLOCAL void repairForkIntern() noexcept;

    DLLLOCAL void tRef() const {
#ifdef QORE_DEBUG_OBJ_REFS
        printd(QORE_DEBUG_OBJ_REFS, "RObject::tRef() this: %p tref %d->%d\n", this, tRefs.reference_count(),
            tRefs.reference_count() + 1);
#endif
        tRefs.ROreference();
    }

    DLLLOCAL void tDeref() {
#ifdef QORE_DEBUG_OBJ_REFS
        printd(QORE_DEBUG_OBJ_REFS, "RObject::tDeref() this: %p tref %d->%d\n", this, tRefs.reference_count(),
            tRefs.reference_count() - 1);
#endif
        if (tRefs.ROdereference()) {
            // the memory of an object that this thread is still dereferencing further up its stack must not be
            // freed: that dereference uses the object's locks when it resumes (see customDeref() and
            // ClosureVarValue::deref(), which hold a weak reference for their duration)
            assert(!qore_robject_deref_inprogress_on_this_thread(this));
#ifdef DEBUG
            qore_dbg_dgc_note_tderef_delete(this);
#endif
            deleteObject();
        }
    }

    // real: decrement rref too
    // do_scan: is the object eleigible for a scan? (rrefs = 0)
    // rescan: do we need to force a rescan of the object?
    // return value: the final reference value after the deref
    DLLLOCAL int deref(bool real, bool& do_scan, bool& rescan);

    // decrements rref; called with rlck held
    DLLLOCAL void derefRealIntern();

    //! Releases a reference with no lock at all when the dereference has nothing to decide
    /** @param real whether the reference is a real reference (see realRef())

        @return 1 if the reference was released and others remain, in which case the caller must not touch the
        object again; 0 if the reference was released and it was the last one, in which case the caller continues
        as the object's deleter (see robject_dereference_helper's released-last constructor); -1 if nothing was
        released, in which case the caller takes the locking path

        The locking path has nothing to do when the object is in no recursive set and no deferred scan is due, so
        that is decided before the reference is released: afterwards another thread may delete the object, and a
        dereference that returns 1 never touches it again, which is why it does not have to register as a
        dereference in progress.  A real reference is taken from the real reference count here only while other
        real references remain, because the last one has to wait for rset invalidations in progress and may have to
        make the deferred scan; see derefRealIntern().  Its reference can still be the last one, when the holders of
        the other real references release theirs in the locking path before it is released here.  See design/dgc.md,
        "A dereference that has nothing to decide takes no lock".
    */
    DLLLOCAL int tryFastDeref(bool real);

    //! Releases a reference that is no real reference only if the release decides nothing
    /** As tryFastDeref(), but the last reference is not released either, for a thread that must not run the object's
        destructor (see AsyncIoControllerPriv::releaseObject()).

        @return true if the reference was released, in which case the caller must not touch the object again; false if
        nothing was released, as the release can delete the object: the caller still holds the reference
    */
    DLLLOCAL bool tryDerefNotLast();

#ifdef DEBUG
    //! Test hook run by tryFastDeref() between releasing a real reference and releasing the reference itself
    typedef void (*dbg_after_fast_real_release_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_after_fast_real_release_t> dbg_after_fast_real_release;

    //! Test hook run by qore_object_private::customDeref() between releasing the reference and scanning
    typedef void (*dbg_before_deref_scan_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_before_deref_scan_t> dbg_before_deref_scan;

    //! Test hook run by privateScanContended() before it makes the scan due, with the scan's locks held
    typedef void (*dbg_scan_contended_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_scan_contended_t> dbg_scan_contended;

    //! Test hook run by qore_object_private::customDeref() when a dereference has a decision to make, before it takes
    //! the object's rsection; with no lock held
    typedef void (*dbg_deref_decides_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_deref_decides_t> dbg_deref_decides;

    //! Test hook run by tryFastDeref() after it has decided that there is nothing to decide, before the release
    /** See design/dgc.md, "A lock-free release and a scan that commits a set: hazard slots".
    */
    typedef void (*dbg_before_fast_release_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_before_fast_release_t> dbg_before_fast_release;

    //! Test hook run by RSetHelper::waitHazards() before it waits for a lock-free release of the object to finish,
    //! with the lock of the waits held
    typedef void (*dbg_hazard_wait_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_hazard_wait_t> dbg_hazard_wait;

    //! Test hook run by a thread that waits on rcond, with rlck held, after it has counted itself as a waiter and
    //! before it waits: a scan waiting for the scan lock (rwaiting, RScanHelper::acquire()), a dereference waiting for
    //! the dereferences in progress (ref_waiting, derefDone()) and a release of the last real reference waiting for
    //! the set invalidations in progress (rref_waiting, derefRealIntern())
    typedef void (*dbg_rcond_wait_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_rcond_wait_t> dbg_rcond_wait;

    //! Test hook run by checkDeferScan() once it has counted its set invalidation in rref_wait and released rlck,
    //! before it marks the set stale
    typedef void (*dbg_invalidation_t)(RObject* o);
    DLLLOCAL static std::atomic<dbg_invalidation_t> dbg_invalidation;
#endif

    // wait_only=true means: we do not claim deleter status (so the "deleter vs. waiter" invariant
    // is not tripped) but we still wait for other in-progress derefs to complete — used by the
    // handed-off path in robject_dereference_helper so a following tDeref() does not fire
    // deleteObject() while another thread is still in its deref window
    DLLLOCAL void derefDone(bool del, bool wait_only = false);

    DLLLOCAL int refs() const {
        return references;
    }

    //! Assigns the object's recursive set
    /** @param rs the new set, or nullptr if the object is in none
        @param rcnt the number of references to the object from members of the set
        @param closed whether the set is closed
        @param seen_edge_gen edge_gen as read by the scan before it followed the object's edges
        @param seen_remove_gen remove_gen as read by the scan before it followed the object's edges
        @param advance_generation false if the scan skipped a container whose lock was held, so that a scan waiting
        for it is still made (see RSetHelper::containerContended())
    */
    DLLLOCAL void setRSet(RSet* rs, int rcnt, bool closed, unsigned seen_edge_gen, unsigned seen_remove_gen,
            bool advance_generation = true);

    //! Records that an edge from this object may have been added without a scan of it following
    DLLLOCAL void edgesAdded() {
        // sequentially consistent, so that a scan that reads edge_gen after this cannot miss the new edge
        edge_gen.fetch_add(1, std::memory_order_seq_cst);
        // the object's closed region no longer describes what it reaches
        if (region_word.load(std::memory_order_seq_cst)) {
            invalidateRegion();
        }
    }

    //! Records that a container of this object handed a value it held to the caller without a scan
    /** Called under the container's lock, before the lock is released and the caller can release the value; see
        remove_gen.
    */
    DLLLOCAL void edgesRemoved() {
        // sequentially consistent, so that a dereference that reads remove_gen after the value was released cannot
        // miss the mark
        remove_gen.fetch_add(1, std::memory_order_seq_cst);
        // the object's closed region no longer describes what it reaches
        if (region_word.load(std::memory_order_seq_cst)) {
            invalidateRegion();
        }
    }

    //! A scan is about to try the lock of a container in this object's private data; see private_scan_tries
    /** Made before the lock is tried, so that a dereference of the object made after the lock has been released
        finds either this count or the mark that privateScanContended() makes.
    */
    DLLLOCAL void privateScanTry() {
        private_scan_tries.fetch_add(1, std::memory_order_seq_cst);
        // the count is visible before the container's lock is tried: the thread holding the lock releases it after
        // the try, and its dereference of the object after that reads the count
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }

    //! A scan's try of a container's lock is over; see privateScanTry()
    DLLLOCAL void privateScanTryDone() {
        assert(private_scan_tries.load(std::memory_order_relaxed));
        private_scan_tries.fetch_sub(1, std::memory_order_seq_cst);
    }

    //! A scan found a container of this object's private data locked by another thread and skipped its values
    /** The scan does not see the edges the container holds, so what it records for this object cannot be trusted:
        a scan is made due again at the object's next dereference that finds no real reference (deferred_scan), and a
        recursive set recorded by the scan is not trusted, as for an edge added without a scan (edgesAdded()).
        Without the mark, the dereference that made the scan had taken the scan due and the cycle that the container
        closed was never found.  Called between privateScanTry() and privateScanTryDone(), with the scan's locks held;
        takes rlck, a leaf lock.  See design/dgc.md, "A container that a scan finds locked".
    */
    DLLLOCAL void privateScanContended();

    //! The closed region the object is in, or 0; bit 0 is a spin lock guarding the pointer and region_comp
    /** Read and written without the object's other locks: edgesAdded() is called by containers under their own
        locks.  The lock is held for a few instructions and nothing is acquired while it is held.
    */
    std::atomic<uintptr_t> region_word{0};
    //! the object's component in its region; guarded by the lock bit of region_word
    int region_comp = -1;

    //! Marks the object's region, if any, as no longer current
    DLLLOCAL void invalidateRegion();

    //! Returns the object's region with a new reference, or nullptr, and the object's component in it
    DLLLOCAL RRegion* getRegionRef(int& comp);

    //! Puts the object in a region, taking over the caller's reference, or in none
    /** A region the object leaves is marked invalid: its other objects can still reach this one, whose edges it
        no longer tracks.
    */
    DLLLOCAL void setRegion(RRegion* r, int comp);

    //! Returns true if the object can be part of a closed region
    /** A closure-bound variable can be written through its frame without a scan (see
        design/closure-bound-locals.md), so it is never part of one.
    */
    DLLLOCAL virtual bool canBeInRegion() const {
        return true;
    }

    //! Returns true if no edge from this object was added since the scan that assigned or confirmed its set
    DLLLOCAL bool edgesUnchangedSinceScan() const {
        return edge_gen.load(std::memory_order_seq_cst) == scan_edge_gen.load(std::memory_order_relaxed);
    }

    //! Returns true if no value was handed out of a container of this object since the scan that assigned or
    //! confirmed its set; see remove_gen
    DLLLOCAL bool removalsUnchangedSinceScan() const {
        return remove_gen.load(std::memory_order_seq_cst) == scan_remove_gen.load(std::memory_order_relaxed);
    }

    //! Records that a scan found the recursive set that is already in place, without changing it
    /** @param advance_generation whether to advance the scan generation as a committed scan does
        @param seen_edge_gen edge_gen as read by the scan before it followed the object's edges
        @param seen_remove_gen remove_gen as read by the scan before it followed the object's edges

        The set itself and rcount are left alone, so a scan of an unchanged graph does not replace a set with
        an identical one.

        RScanHelper samples the scan generation of the object a scan starts at and of no other, so only that
        object's generation has to advance for a scan waiting there to see that its set is current.  A scan
        that changed something advances the generation of every object it entered anyway: that is what stops
        scans waiting on those objects from repeating work and making every scan in flight restart, and such a
        scan is holding the rsection exclusively in any case.  A scan that changed nothing conflicts with no
        other scan, so paying a contended write on every object of a shared graph, in every scan, would buy
        only the odd avoided rescan.

        The edge generation the scan read is recorded either way, and only when it has actually moved:
        RSet::canDelete() trusts the set's counts only while every member's generation is the recorded one; see
        RObject::edgesAdded().
    */
    DLLLOCAL void confirmRSet(bool advance_generation, unsigned seen_edge_gen, unsigned seen_remove_gen) {
        // a scan that changes nothing holds the rsection in shared mode
        assert(rml.checkRSectionHeld());
        if (rset.load(std::memory_order_relaxed)) {
            // the scan counted every edge that existed when it read the generation
            if (scan_edge_gen.load(std::memory_order_relaxed) != seen_edge_gen) {
                scan_edge_gen.store(seen_edge_gen, std::memory_order_relaxed);
            }
            // and none of the values handed out before it read the removal generation
            if (scan_remove_gen.load(std::memory_order_relaxed) != seen_remove_gen) {
                scan_remove_gen.store(seen_remove_gen, std::memory_order_relaxed);
            }
        }
        if (advance_generation) {
            ++rcycle;
        }
    }

    // check if we should defer the scan, marks the object for a deferred scan if necessary
    // returns 0 if the scan can be made now, -1 if deferred
    DLLLOCAL int checkDeferScan();

    //! Claims the collection of a closure-bound variable that a dereference has decided to collect with its set
    /** Two dereferences of the variable can decide to collect it at the same time: RSet::canDelete() decides with
        the count as it is now when releases have superseded a dereference's count, and the dereference that made
        the last of those releases decides as well.  Only the one that claims the collection deletes the
        variable.  An object needs no claim: its deletion is decided under its lock (in_destructor; see
        qore_object_private::customDeref()).

        @return true if the caller claimed the collection, false if another dereference had claimed it
    */
    DLLLOCAL bool claimCollection() {
        return !collection_claimed.exchange(true, std::memory_order_acq_rel);
    }

    //! returns true if another thread has taken a reference to a closure-bound variable since its collection was
    //! decided (RSet::canDelete()), and then abandons the collection; lowers collect_pending
    /** As qore_object_private::takeCollectDeleteReference() for an object (qore#7509, qore#7546): the count plus the
        releases made since the decision, which collect_pending keeps in the locking path that counts them, is above
        \a decided exactly when a reference has been taken since (a closure that captured the variable is called
        through a weak reference to an object of the set, for one, which references the variable).  The collection
        is then released (claimCollection()), and the releases of that thread decide again.  Called with the
        object's lock held exclusively.

        @param decided the count with which the collection was decided
        @param releases locked_releases, read with that count
        @param others_referenced true if another member or a node of the set has been referenced since the decision
        (RSetDerefHelper::referencedSinceDecision(), qore#7556): the collection is abandoned as well
    */
    DLLLOCAL bool abandonCollectionIfReferenced(int decided, unsigned releases, bool others_referenced) {
        AutoLocker al(rlck);
        collect_pending.fetch_sub(1, std::memory_order_relaxed);
        int since = static_cast<int>(locked_releases - releases);
        if (others_referenced || references.load(std::memory_order_acquire) + since > decided) {
            collection_claimed.store(false, std::memory_order_release);
            return true;
        }
        return false;
    }

    //! Takes the object's rsection exclusively and calls removeInvalidateRSetInternIfNotValid()
    DLLLOCAL bool removeInvalidateRSetIfNotValid();

    //! Takes the object's rsection exclusively and calls removeInvalidateRSetIntern(RSetOrphans&)
    DLLLOCAL void removeInvalidateRSet(RSetOrphans& keep);

    //! Marks the object's recursive set stale, and not closed, instead of invalidating it; see RSet::markStale()
    DLLLOCAL void markRSetStale();

    //! Hands the scan of a write at this object to a member of its recursive set that has real references
    /** Called instead of a scan after a write that removed no value counted by a recursive set.  While a member
        of the set has real references, every member is live: the member reaches all of them.  Its scan is deferred
        to the release of its last real reference, and that scan starts inside the set and reaches this object and
        whatever the write added to it, as the write removed no edge between members.  The set is marked stale
        until then (checkDeferScan()).

        @return true if the scan was handed over; false if the object is in no set, has real references itself
        (its own scan is deferred), or no member of its set has real references, and the caller scans as usual

        See design/dgc.md, "A write inside a set that a real reference holds".
    */
    DLLLOCAL bool deferScanToPinnedMember();

    //! Returns true if \a o is in this object's recursive set and the set is valid and not stale
    /** The set is read with this object's rsection held: setRSet() replaces this object's set, and frees the old one
        when it holds the last reference to it, only with the rsection held exclusively, and this object's reference
        to its set keeps the set alive while it is read.  A set loaded with no lock can be freed by a thread that
        recomputes it between the load and the reads (#6792).
    */
    DLLLOCAL bool hasInValidSet(const RObject& o);

    DLLLOCAL void removeInvalidateRSetIntern();

    //! Takes the object out of its recursive set and invalidates the set, unless the set is valid
    /** Called by a deletion, in the object's rsection held exclusively.  A deletion that invalidates a valid set
        keeps the set's other members to recheck them (removeInvalidateRSetIntern(RSetOrphans&), see RSetOrphans);
        it does so in a function of its own, called only when this returns false, so that the deletion of an object
        with no set or with an invalid set, which is the deletion of almost every object, runs the instructions that
        it ran before.

        @return false if the object is in a valid set, which is left as it is; true if the object had no set, or had
        an invalid set and has been taken out of it
    */
    DLLLOCAL bool removeInvalidateRSetInternIfNotValid();

    //! Takes the object out of its recursive set and invalidates the set, keeping the set's other members
    /** Called in the object's rsection held exclusively.

        @param keep takes the other members of a set that this call invalidates, with the set's weak references to
        them, so that the caller can recheck them once the object's members have been released (see RSetOrphans);
        nothing is kept if the set is already invalid, or if no memory can be allocated for a set with more members
        than RSetOrphans::InlineMembers, in which case the weak references are released as by
        removeInvalidateRSetIntern()
    */
    DLLLOCAL void removeInvalidateRSetIntern(RSetOrphans& keep);

    //! Rechecks this object after a deletion invalidated its recursive set; see RSetOrphans::recheck()
    /** Called with no lock held and with a weak reference to the object held by the caller.

        @param old the set that the deletion invalidated; the object is rechecked only if it still has it
        @param xsink for the exceptions of the destructors that a collection runs
    */
    DLLLOCAL void recheckInvalidatedSet(const RSet* old, ExceptionSink* xsink);

    //! Takes this object's recursive set out of the closed state, so that scans enter it again
    /** Called when a value is removed from the object, which can take a reference out of the set: the scan that
        follows the removal is rooted at the RObject holding the lvalue, which is not necessarily a member of the
        set, and would otherwise skip it and leave it describing a graph that no longer exists.

        Must be called with the object's rsection held exclusively (its write lock qualifies), so that the set
        cannot be replaced or released while its members are marked.
    */
    DLLLOCAL void clearRSetClosed();

    //! Reports a value referenced by this object to the scan in progress; always returns false
    DLLLOCAL bool scanCheck(RSetHelper& rsh, AbstractQoreNode* n);

    // very fast check if the object might have recursive references
    DLLLOCAL bool mightHaveRecursiveReferences() const {
        return rset.load(std::memory_order_relaxed) || rcount;
    }

    // if the object is valid (and can be deleted)
    DLLLOCAL bool isValid() const {
        return !needs_is_valid ? true : isValidImpl();
    }

    // if the object is valid (and can be deleted)
    DLLLOCAL virtual bool isValidImpl() const {
        assert(false);
        return true;
    }

    //! Reports each value referenced by this object to the scan with RSetHelper::checkNode(); the rsection lock is held
    /** @return false; a return value of true is ignored
    */
    DLLLOCAL virtual bool scanMembers(RSetHelper& rsh) = 0;

    // returns true if the object needs to be scanned for recursive references (ie could contain an object or closure or a container containing one of those)
    /** @param scan_now scan will be made now
    */
    DLLLOCAL virtual bool needsScan(bool scan_now) = 0;

    //! Returns true if the values this object references can change without any scan of it
    /** Values held in a private data container (design/dgc.md Pattern B) are changed by the container's own
        methods, which do not scan the object, so the graph reachable from it can gain or lose an edge with no
        scan at all.  A recursive set with such an object is never marked closed, as nothing would take the mark
        off when the container changes.
    */
    DLLLOCAL virtual bool valuesCanChangeWithoutScan() const {
        return false;
    }

    // deletes the object itself
    DLLLOCAL virtual void deleteObject() = 0;

    //! Deletes an object whose last reference has been released, or defers its deletion to a deletion loop
    /** Deleting an object or a closure-bound variable releases what it holds, whose deletion would otherwise recurse
        for each link in a chain of objects and closures.  Deletions nested more than 16 deep on the thread's stack are
        deferred to a loop run by the deletion that is 16 levels up, which makes them in the depth-first order of the
        recursion.  What the code of a destructor releases is deleted before the code goes on (DestructorCodeHelper).
        A deletion that starts beyond the thread's stack limit counts as 16 levels, so those that it causes are
        deferred.  See design/dgc.md, "Deleting long chains".

        @param xsink for exceptions raised by destructors
        @param cleanup the other members of the object's collected recursive set, which are released after the
        object's deletion
    */
    DLLLOCAL void deleteOrDefer(ExceptionSink* xsink, RSetDerefHelper& cleanup);

    //! Exists while a destructor runs Qore code: what the code releases is deleted at once
    /** The code of a destructor written in Qore, and the code that the destructors of builtin classes call, for example
        the methods of AbstractConnectionPool and AbstractThreadResource, the mutation observer of a datasource, or the
        exit hooks and the objects of a Program; see design/dgc.md, "Deleting long chains".

        The deletion loop that runs further out on the thread's stack does not take the deletions that the code makes:
        it would make them after the code has gone on, or returned (qore#10306).  Data nested deeply that the code
        releases gets a loop of its own.  A recursion through the code of destructors uses the stack, whose check
        bounds it.
    */
    class DestructorCodeHelper {
    public:
        //! Takes the deletion loop away until the helper is destroyed
        /** @param data_at_limit if True, the loop stays where the stack limit is reached: for a place that also
            releases data while the helper exists, such as the variables of a Program or the argument of a thread
            resource, which can hold the next link of a long chain, as no check of the stack bounds the release of
            data.  Code can run there too, on the part of the stack kept for destructors (destructor_stack_floor), so
            the call of code in such a place has a helper of its own without this option
        */
        DLLLOCAL explicit DestructorCodeHelper(bool data_at_limit = false);
        DLLLOCAL ~DestructorCodeHelper();

        DestructorCodeHelper(const DestructorCodeHelper&) = delete;
        DestructorCodeHelper& operator=(const DestructorCodeHelper&) = delete;

    private:
        //! the deletion loop (see RSet.cpp) that is set again afterwards, if any
        void* loop;
    };

    //! Counts a destructor running on this thread while it exists; see destructor_stack_floor
    class DestructorRunHelper {
    public:
        DLLLOCAL DestructorRunHelper();
        DLLLOCAL ~DestructorRunHelper();

        DestructorRunHelper(const DestructorRunHelper&) = delete;
        DestructorRunHelper& operator=(const DestructorRunHelper&) = delete;

    private:
        //! the deletion state of the thread (see RSet.cpp), kept so that the destructor does not look it up again
        void* state;
    };

    //! Makes the deletion that deleteOrDefer() makes now or defers
    /** The object must stay allocated until this is called.
    */
    DLLLOCAL virtual void deleteNow(ExceptionSink* xsink) = 0;

    //! Releases a temporary strong reference retained while a collectable recursive set is torn down
    DLLLOCAL virtual void releaseCycleReference(ExceptionSink* xsink) = 0;

    //! Activates a per-owner release budget guard if this object is governed by a sandbox (qore#9788)
    DLLLOCAL virtual void activateReleaseBudget(class QoreObjectReleaseBudgetGuard& guard) const {
    }

    // returns the name for the scan statistics: the class name of an object, one fixed name for all variables
    DLLLOCAL virtual const char* getName() const = 0;

#ifdef DEBUG
    //! returns the name by which the debug hooks select: the class name of an object, a variable's own name
    DLLLOCAL virtual const char* dbgHookName() const {
        return getName();
    }
#endif

    //! Intrusive link for the allocation-free DGC OOM retry list (protected by node_watch_lock in RSet.cpp; qore#9057)
    RObject* dgc_retry_next = nullptr;
    //! True while this object is queued on the DGC OOM retry list (which holds a weak tRef)
    bool dgc_retry_queued = false;
};

//! Registers the calling thread's hazard slot; called by ThreadEntry::activate() on the thread itself
/** A lock-free release (RObject::tryFastDeref()) publishes the object in the releasing thread's slot before it reads
    the object's recursive set, and clears the slot after the release; a scan that commits a set for an object that
    had none waits for each release of that object that a slot shows in progress (RSetHelper::waitHazards()), so that
    RSet::canDelete() reads the object's count with that release in it.  A thread with no slot releases in the locking
    path.  See design/dgc.md, "A lock-free release and a scan that commits a set: hazard slots".

    @param tid the thread's Qore TID, which indexes the slots
*/
DLLLOCAL void qore_robject_hazard_register(int tid);

//! Unregisters the calling thread's hazard slot; called before the thread's Qore data is deleted
DLLLOCAL void qore_robject_hazard_unregister();

//! Returns true if the calling thread has a hazard slot, so that its releases can take the lock-free path
DLLLOCAL bool qore_robject_hazard_registered();

//! Counts a scan's try of the locks of the containers in an object's private data for as long as it exists
/** See RObject::private_scan_tries.
*/
class PrivateScanTryHelper {
public:
    DLLLOCAL explicit PrivateScanTryHelper(RObject& obj) : obj(obj) {
        obj.privateScanTry();
    }

    DLLLOCAL ~PrivateScanTryHelper() {
        obj.privateScanTryDone();
    }

    PrivateScanTryHelper(const PrivateScanTryHelper&) = delete;
    PrivateScanTryHelper& operator=(const PrivateScanTryHelper&) = delete;

private:
    RObject& obj;
};

//! Members of recursive sets, each once
/** The code that adds a member knows that it is a new one: no member is searched for, as that would make the time of a
    scan grow with the square of the size of a set
*/
typedef std::vector<RObject*> rset_t;

//! Keeps the other cycle members alive until the initiating object's teardown finishes, then releases them
class RSetDerefHelper {
public:
    DLLLOCAL explicit RSetDerefHelper(ExceptionSink* xsink) : xsink(xsink) {
    }

    DLLLOCAL ~RSetDerefHelper();

    DLLLOCAL void add(RObject* obj) {
        objects.push_back(obj);
        AutoLocker al(obj->rlck);
        assert(obj->references > 0);
        ++obj->references;
    }

    //! Moves the retained members to a vector that is empty; the caller releases them
    DLLLOCAL void take(std::vector<RObject*>& vec) {
        assert(vec.empty());
        vec.swap(objects);
    }

    //! Records the members of the set other than the initiator, and its nodes, at the decision to collect the set
    /** Called by RSet::canDelete() with the set's write lock held, while the set is valid, before the members are
        retained and the set is invalidated (qore#7556).  Each member's count is read with its releases of the locking
        path (RObject::locked_releases) under its rlck, which is taken after rwl (rwl -> rlck, as for the
        retention), and its collect_pending is raised there, so that its releases are counted until
        referencedSinceDecision(): every member's rset is the set then, so none has been released in the lock-free
        path since the decision read its count.  The members are kept allocated with a weak reference, and the nodes
        with theirs, until releaseDecision().

        @return true if every member's count is the one the set recorded and every node's count the number of its
        references from the set; false if one has changed since the decision read it: the record is released, and
        the decision has to be made again with a scan
    */
    DLLLOCAL bool recordDecision(RSet& rs, RObject& initiator, bool* alloc_failed = nullptr);

    //! Returns true if a member of the set other than the initiator, or a node, has been referenced since the
    //! decision recorded by recordDecision(), and lowers the members' collect_pending
    /** Called before the collection is made, with the initiator's lock held exclusively; takes the rlck of each member
        in turn (the initiator's rml -> a member's rlck).  A member's count plus its releases since the decision is
        above the recorded count exactly when another thread has taken a reference since (the reasoning of
        qore_object_private::takeCollectDeleteReference()); a node's count above the number of its references from the
        set means a reference from outside the set (a closure of the set read through a weak reference to a hash of
        it, for one).  The record's weak references are released by releaseDecision().
    */
    DLLLOCAL bool referencedSinceDecision();

    //! Releases the record of recordDecision(): lowers the collect_pending of the members whose collection the record
    //! still holds pending, and releases the weak references
    /** Called with no lock held, or by recordDecision() with the set's write lock held, while the set's own weak
        references keep what the record holds allocated.
    */
    DLLLOCAL void releaseDecision() {
        if (decided) {
            releaseDecisionIntern();
        }
    }

private:
    //! A member of a set or a node recorded at the decision to collect the set; see recordDecision()
    struct DecidedValue {
        //! the member, or nullptr for a node (both are nullptr in the entry after the last one)
        RObject* obj;
        //! the node, or nullptr for a member
        AbstractQoreNode* node;
        //! the member's count at the decision (with the retention of the set's collection), or the node's number of
        //! references from the set
        int decided;
        //! RObject::locked_releases of the member, read with \a decided
        unsigned releases;
        //! true while the member's collect_pending is raised for the record
        bool pending;
    };

    ExceptionSink* xsink;
    std::vector<RObject*> objects;
    //! the members other than the initiator and the nodes of the set whose collection was decided, followed by an
    //! entry with neither, or nullptr; see recordDecision()
    /** A pointer, not a vector, as the helper is made by every dereference that takes the locking path, which
        constructs and destroys it whether or not a collection is decided
    */
    DecidedValue* decided = nullptr;

    //! releases a record; see releaseDecision()
    DLLLOCAL void releaseDecisionIntern();

    RSetDerefHelper(const RSetDerefHelper&) = delete;
    RSetDerefHelper& operator=(const RSetDerefHelper&) = delete;
};

/* Qore recursive reference handling works as follows: a scan divides the graph of objects, closure-bound variables,
   lists, hashes, closures and references that are reachable from an object into strongly connected components.
   The objects and closure-bound variables of each component with a cycle make up a recursive set.

   The members of a set go out of scope when every reference to each object, closure-bound variable, list, hash,
   closure and reference in the component is held by another node of the component.

   If any member still has other references, *none* of the members of the graph can be dereferenced.
   See design/dgc.md.
 */

//! The members of a recursive set that the deletion of one of its members invalidated
/** Deleting an object takes it out of its recursive set and invalidates the set (RObject::removeInvalidateRSetIntern()).
    The other members keep the invalid set, and each is rescanned by its next dereference; but releasing the members
    of the deleted object need not dereference any of them: the deleted object can reach the rest of a cycle through a
    list or hash that a remaining member holds as well, whose release only lowers its count.  A cycle that the
    deletion left with references from its own members only would then never be dereferenced again, and would never
    be collected.  So the deletion keeps the other members, with the set's weak references to them, and rechecks those
    that still have the invalid set once the deleted object's members have been released (recheck()), as a scan that
    replaces a set rechecks the members that it did not reach (RSetHelper::recheckOrphans()).

    An object of this class is a local variable of the function that makes such a deletion, which is called only for
    an object in a valid set (RObject::removeInvalidateRSetInternIfNotValid()); it keeps up to InlineMembers members
    without allocating memory.  The weak references are released by recheck() or, if it is not called, by the
    destructor.
*/
class RSetOrphans {
public:
    //! The number of members kept without allocating memory
    /** The sets that deletions invalidate are small: in the 22508 such deletions in the tests of qore/misc,
        qore/classes, qore/closures, qore/threads and qlib/RestSchemaActions, over 97 percent of the sets had at most 8
        members, and all but 197 (most of them made to test larger sets) at most 16.  The 128 bytes are on the stack of
        the cold function that deletes a member of a valid set only.  A set with more members is kept in memory
        allocated for it.
    */
    static constexpr size_t InlineMembers = 16;

    DLLLOCAL RSetOrphans() = default;

    //! Releases the weak references to the members that recheck() did not take, and the memory allocated for them
    DLLLOCAL ~RSetOrphans();

    RSetOrphans(const RSetOrphans&) = delete;
    RSetOrphans& operator=(const RSetOrphans&) = delete;

    //! Rechecks the members that still have the invalidated set, then releases the weak references to all of them
    /** Called with no lock held, after the members of the deleted object have been released.  See
        RObject::recheckInvalidatedSet().
    */
    DLLLOCAL void recheck(ExceptionSink* xsink) {
        if (count) {
            recheckIntern(xsink);
        }
    }

    //! Returns true if no member is kept
    DLLLOCAL bool empty() const {
        return !count;
    }

private:
    friend class RSet;

    //! the invalidated set, only compared with the members' sets; it is not referenced
    const RSet* old = nullptr;
    //! the members, each with a weak reference: inline_members, or memory allocated for a larger set
    RObject** members = inline_members;
    //! the number of members kept
    size_t count = 0;
    //! the members of a set with up to InlineMembers members
    RObject* inline_members[InlineMembers];

    //! Makes room for \a n members; returns false if there is no memory for them
    DLLLOCAL bool reserve(size_t n) noexcept;

    //! Rechecks the members; called with at least one member kept
    DLLLOCAL void recheckIntern(ExceptionSink* xsink);
};

// set of objects in a recursive directed graph
class RSet {
public:
    //! A list, hash, closure or reference in the recursive set
    struct SetNode {
        AbstractQoreNode* node;
        // the number of references to the node held by the members of the recursive set
        int internal;
    };

    QoreRWLock rwl;

    DLLLOCAL RSet() : acnt(0), valid(true) {
        // no code runs with the lock held, so no thread holds it while it calls fork() (qore#10075)
        qore_rwlock_ops(rwl).setInternal(false);
    }

    //! Returns true if a thread that does not exist in this child of fork() holds the write lock of the set
    /** That thread can have left the set half changed, and never releases the lock: the set is left as it is, with its
        memory, and nothing in it is collected (see design/fork-handlers.md, "Counts of vanished threads")
    */
    DLLLOCAL bool lockedByVanishedThread() const {
        return qore_rwlock_ops(rwl).writeLockedByVanishedThread();
    }

    DLLLOCAL ~RSet();

    DLLLOCAL void invalidate() {
        if (lockedByVanishedThread()) {
            return;
        }
        QoreAutoRWWriteLocker al(rwl);
        if (valid) {
            invalidateIntern();
        }
    }

    DLLLOCAL void invalidateDeref() {
        if (lockedByVanishedThread()) {
            return;
        }
        bool del = false;
        {
            QoreAutoRWWriteLocker al(rwl);
            if (valid) {
                invalidateIntern();
                valid = false;
            }
            //printd(5, "RSet::invalidateDeref() this: %p %d -> %d\n", this, acnt, acnt - 1);
            assert(acnt > 0);
            del = !--acnt;
        }
        if (del) {
            delete this;
        }
    }

    //! As invalidateDeref(), for a member leaving a valid set: takes the other members if it invalidates the set
    /** @param keep takes the members other than \a except with the set's weak references to them, if the set is
        invalidated here (see RSetOrphans)
        @param except the member leaving the set, whose weak reference is released here
    */
    DLLLOCAL void invalidateDerefKeep(RSetOrphans& keep, RObject* except);

    DLLLOCAL void ref() {
        QoreAutoRWWriteLocker al(rwl);
        ++acnt;
    }

    DLLLOCAL bool active() const {
        return valid;
    }

    /* return values:
        -1: the set cannot be trusted for this decision and the caller must rescan; the set is left in place
            unless it was already invalid
        0: cannot delete
        1: the rset has been invalidated already, the object can be deleted
    */
    /** @param ref_copy the reference count of the object being dereferenced
        @param rcount the object's count of references from members of the set
        @param rescanned true if this dereference has already rescanned the set; see keepNeedsRescan()
        @param initiator the object being dereferenced
        @param cleanup collects the members to release if the set is collected
    */
    //! returns 1 if the set can be deleted, 0 if not, -1 if it has to be rescanned
    /** @param decided if not null, set to the count of \a initiator with which the set is deleted
        @param releases if not null, set to RObject::locked_releases of \a initiator, read with that count (qore#7509)
    */
    DLLLOCAL int canDelete(int ref_copy, int rcount, bool rescanned, RObject& initiator, RSetDerefHelper& cleanup,
            int* decided = nullptr, unsigned* releases = nullptr);

    //! Returns true if a verdict of "cannot delete" must be checked by a rescan
    /** Called with rwl held.  A reference from outside the set keeps it, unless the set has gained an edge between
        its members since it was scanned (edgesUnchangedSinceScan()): the counts do not include that edge, so the
        reference it makes looks like one from outside.  A dereference that has already rescanned the set once
        trusts it.
    */
    DLLLOCAL bool keepNeedsRescan(bool rescanned) const;

    //! Returns true if the references between the members are the ones counted when the set was last scanned
    /** Called with rwl held.  True when no member has had an edge added since the scan that assigned or confirmed
        the set (RObject::edgesUnchangedSinceScan()), and no edge whose target could not be marked has been added
        anywhere since then (untracked_edge_epoch).  Removed edges are not considered: they cannot make a verdict
        of "cannot delete" wrong (see removalsUnchangedSinceScan() for "can delete").
    */
    DLLLOCAL bool edgesUnchangedSinceScan() const;

    //! Returns true if no member has handed out a value of a container since the set was last scanned
    /** Called with rwl held.  A value that a container of a member hands out keeps its references, now held from
        outside the set, so the counts of a set that counted the container's reference as internal look exact; see
        RObject::remove_gen.
    */
    DLLLOCAL bool removalsUnchangedSinceScan() const;

    //! Records the untracked edge epoch that a scan read before it followed any edge
    DLLLOCAL void setScanEpoch(unsigned epoch) {
        scan_epoch.store(epoch, std::memory_order_relaxed);
    }

    //! Marks the set as describing the graph before a change whose scan was deferred
    /** Called by RObject::checkDeferScan() with the deferring object's write lock held.  A stale set is kept by
        every dereference (canDelete() returns 0) until the deferred scan is made, when the object's last real
        reference is released: that scan confirms the set in place or replaces it, and either clears the mark.
        Replacing the set on every deferral instead cost a new set, and the exclusive r-section of the whole graph,
        each time.
    */
    DLLLOCAL void markStale() {
        stale.store(true, std::memory_order_release);
    }

    //! Clears the stale mark; called by a scan that has confirmed the set against the live graph
    DLLLOCAL void clearStale() {
        if (stale.load(std::memory_order_relaxed)) {
            stale.store(false, std::memory_order_release);
        }
    }

    //! Returns true if the set is stale; see markStale()
    DLLLOCAL bool isStale() const {
        return stale.load(std::memory_order_acquire);
    }

    //! Returns a member other than \a exclude that has real references, with a weak reference, or nullptr
    /** Returns nullptr also when a member's values can change without a scan (Pattern B private data): a write at
        such a set is always scanned.  See RObject::deferScanToPinnedMember().
    */
    DLLLOCAL RObject* findPinnedMember(RObject* exclude);

    //! Advanced when an edge is added whose target objects cannot be found to mark them; see edgesUnchangedSinceScan()
    DLLLOCAL static std::atomic<unsigned> untracked_edge_epoch;

#ifdef DEBUG
    DLLLOCAL void dbg();

    DLLLOCAL static bool isValid(const RSet* rs) {
        // not "rs ? rs->valid : false": since valid became std::atomic_bool the two arms of the
        // conditional have unrelated types, each convertible to the other, so the expression is
        // ambiguous and does not compile
        return rs && rs->valid;
    }
#endif

    //! Returns true if the set is valid now; read with no lock, as a set never becomes valid again once it is invalid
    DLLLOCAL bool isValidNow() const {
        return valid.load(std::memory_order_acquire);
    }

    DLLLOCAL bool assigned() const {
        return (bool)acnt;
    }

    //! Marks the set as not closed, so that scans started outside it enter it again
    DLLLOCAL void clearClosed();

    //! Adds a member, which the set must not have yet; see rset_t
    DLLLOCAL void add(RObject* o) {
        set.push_back(o);
    }

    //! Adds a list, hash, closure or reference in the recursive set before the set is assigned
    /** @param n the node, which the set keeps a weak reference to
        @param internal the number of references to the node held by the members of the recursive set

        Collecting the set also releases the node's remaining references, so the members are released together
        by the dereferences of the retained members; see RSetDerefHelper.
    */
    DLLLOCAL void addNode(AbstractQoreNode* n, int internal);

    DLLLOCAL void clear() {
        set.clear();
    }

    DLLLOCAL rset_t::iterator begin() {
        return set.begin();
    }

    DLLLOCAL rset_t::iterator end() {
        return set.end();
    }

    DLLLOCAL size_t size() const {
        return set.size();
    }

#ifdef DEBUG
    DLLLOCAL unsigned getCount() const {
        return acnt;
    }
#endif

    //! Returns the number of lists, hashes, closures and references in the recursive set
    DLLLOCAL size_t nodeCount() const {
        return nodes.size();
    }

    DLLLOCAL std::vector<SetNode>::const_iterator nodeBegin() const {
        return nodes.begin();
    }

    DLLLOCAL std::vector<SetNode>::const_iterator nodeEnd() const {
        return nodes.end();
    }

protected:
    rset_t set;
    std::vector<SetNode> nodes;
    unsigned acnt;
    //! whether this set still describes the graph; false once it has been invalidated
    /** Atomic because the fast paths in RSet::canDelete() and RSet::isValid() read it without
        taking rwl, while invalidateIntern() writes it under rwl's write lock.
    */
    std::atomic_bool valid;
    //! untracked_edge_epoch as read by the scan that last assigned or confirmed the set
    std::atomic<unsigned> scan_epoch{0};
    //! true while a scan of one of the members is deferred; see markStale()
    std::atomic_bool stale{false};
    //! the member last found with real references; see findPinnedMember().  The members of a set do not change,
    //! and the set holds a weak reference to each of them
    std::atomic<RObject*> pinned{nullptr};
    //! whether a write inside the set may be handed to a member (-1: not checked yet); see findPinnedMember()
    std::atomic<int8_t> pin_eligible{-1};

    // called with the write lock held
    DLLLOCAL void invalidateIntern() {
        invalidateInternImpl<false>(nullptr, nullptr);
    }

    //! Invalidates the set with the write lock held, keeping the members other than \a except in \a keep
    /** The weak references to the members are handed to \a keep, unless it cannot make room for them, in which case
        they are released as by invalidateIntern(); the weak reference to \a except is released in any case
    */
    DLLLOCAL void invalidateInternKeep(RSetOrphans* keep, RObject* except);

    //! Invalidates the set with the write lock held, keeping the weak references to the members in \a keep if \a Keep
    /** \a keep has room for every member; a template, so that invalidateIntern() has no test of its own for it
    */
    template <bool Keep>
    DLLLOCAL void invalidateInternImpl(RSetOrphans* keep, RObject* except) {
        assert(valid);
        valid = false;
        // remove the weak references to all contained objects, or hand them to the caller
        bool was_closed = false;
        for (rset_t::iterator i = begin(), e = end(); i != e; ++i) {
            // the set is gone, so scans must enter its objects again
            if ((*i)->rclosed.exchange(nullptr, std::memory_order_relaxed)) {
                was_closed = true;
            }
            if constexpr (Keep) {
                if (*i != except) {
                    // the caller made room for every member
                    keep->members[keep->count++] = *i;
                    continue;
                }
            }
            (*i)->tDeref();
        }
        // the regions that depend on the set being closed are no longer current
        if (was_closed) {
            RRegion::closedSetLeft();
        }
        clear();
        releaseNodes();
        //printd(6, "RSet::invalidateIntern() this: %p\n", this);
    }

    //! Removes the watches of the nodes and their weak references
    DLLLOCAL void releaseNodes();
};

typedef std::vector<RObject*> rvec_t;
//! The sets that a scan replaces; they can be as many as the objects scanned, if it joins small sets to a large one
typedef std::unordered_set<RSet*> rs_set_t;

inline bool RObject::removeInvalidateRSetInternIfNotValid() {
    assert(rml.checkRSectionExclusive());
    RSet* rs = rset.load(std::memory_order_relaxed);
    if (!rs) {
        return true;
    }
    // read with no lock: a set read as invalid is never valid again, and a set read as valid is invalidated, or
    // found invalid, under its lock by removeInvalidateRSetIntern(RSetOrphans&)
    if (rs->isValidNow()) {
        return false;
    }
    removeInvalidateRSetIntern();
    return true;
}

//! The number of watched lists, hashes, closures and references
/** A watched node is part of a recursive set that cannot be collected because the node has references from outside
    the set; releasing a reference to it can make the set collectable.
*/
DLLLOCAL extern std::atomic<unsigned> qore_dgc_node_watch_count;

//! Returns true if nodes of the given type can be watched
DLLLOCAL inline bool qore_dgc_watchable_type(qore_type_t t) {
    return t == NT_LIST || t == NT_HASH || t == NT_RUNTIME_CLOSURE || t == NT_REFERENCE || t == NT_FUNCREF;
}

//! Called after a reference to a list, hash, closure or reference was released while nodes are watched
/** Rechecks the recursive set of a watched node once its references are held by the set alone; the node must not be
    accessed unless it is watched, as the caller no longer holds a reference to it.
*/
DLLLOCAL void qore_dgc_node_dereferenced(AbstractQoreNode* n, ExceptionSink* xsink);

//! The number of objects queued for a deferred DGC retry after a persistent allocation failure (qore#9057)
DLLLOCAL extern std::atomic<size_t> qore_dgc_retry_count;

//! Drains objects queued after a persistent DGC allocation failure and rechecks their cycles (qore#9057)
DLLLOCAL void qore_dgc_drain_retry_list(ExceptionSink* xsink);

//! Keeps an RObject allocated for the duration of a slow dereference and drains the DGC OOM retry list
//! afterwards if an earlier dereference had queued entries on it (qore#9057, qore#9629)
/** Combines the weak tRef()/tDeref() guard and the relaxed retry-list check into a single lightweight RAII guard
    with no ScopeGuard/lambda overhead, preserving the exact tDeref()-before-drain ordering and exception safety.
*/
class RObjectDerefGuard {
public:
    DLLLOCAL RObjectDerefGuard(RObject* obj, ExceptionSink* xsink) noexcept
            : obj(obj), xsink(xsink),
              drain_retry(qore_dgc_retry_count.load(std::memory_order_relaxed) != 0) {
        obj->tRef();
    }

    DLLLOCAL ~RObjectDerefGuard() noexcept {
        obj->tDeref();
        if (__builtin_expect(drain_retry, 0)) {
            try {
                qore_dgc_drain_retry_list(xsink);
            } catch (...) {
            }
        }
    }

    RObjectDerefGuard(const RObjectDerefGuard&) = delete;
    RObjectDerefGuard& operator=(const RObjectDerefGuard&) = delete;

private:
    RObject* obj;
    ExceptionSink* xsink;
    bool drain_retry;
};

#ifdef DEBUG
//! Debug hook: enqueues an RObject onto the DGC retry list (qore#9652)
DLLLOCAL void qore_dbg_dgc_enqueue_retry(RObject* obj) noexcept;
//! Debug hook: returns the current DGC retry list count (qore#9652)
DLLLOCAL size_t qore_dbg_dgc_retry_count() noexcept;
//! Debug hook: watches whether target's tDeref() frees it before qore_dgc_drain_retry_list() runs (qore#9652)
DLLLOCAL void qore_dbg_dgc_watch_drain_order(const RObject* target) noexcept;
//! Debug hook: reads and disarms the drain-order observation (qore#9652)
DLLLOCAL void qore_dbg_dgc_drain_order_result(bool& drain_ran, bool& deleted_before_drain) noexcept;
//! Debug hook: exercises RSetHelper::recheckOrphans() with xsink == nullptr under DGC allocation failure (qore#9652)
DLLLOCAL void qore_dbg_dgc_test_recheck_orphans_oom(RObject* orphan, int64 fail_n, bool& bad_alloc_escaped,
        int64& retry_after_oom, int64& retry_after_drain, ExceptionSink* xsink);
//! Debug hook: exercises RSetHelper::releaseHeld() with non-null or null xsink under DGC allocation failure (qore#9652, qore#9728)
DLLLOCAL void qore_dbg_dgc_test_release_held(RObject* obj, AbstractQoreNode* node, int64 fail_n,
        bool use_null_xsink, bool& bad_alloc_escaped, int64& retry_after_oom, int64& retry_after_drain,
        ExceptionSink* xsink);
#endif

//! Pre-allocated batch used by RSetHelper::releaseHeld() to defer held_nodes onto the retry list on OOM (qore#9728)
struct DgcDeferredNodeBatch {
    DgcDeferredNodeBatch* next = nullptr;
    std::vector<AbstractQoreNode*> nodes;
};

//! Finds the strongly connected components of the graph reachable from an object and assigns its recursive sets
/** The scan is a depth-first search with an explicit stack. Each object and closure-bound variable reached is locked
    in its rsection until the scan is committed; a lock that another thread holds ends the attempt, which is retried
    after that thread releases it. See design/dgc.md.
*/
//! Records that a value was stored in an object without a scan of the object following
/** Called by containers whose values the object scanner reports through private data (Pattern B in design/dgc.md)
    when they store a value that needs a scan: the holder has a new edge, and so does every object that the value
    reaches directly, which marks both the holder's recursive set and the sets of those objects as needing a rescan
    before a verdict of "cannot delete" is trusted; see RObject::edgesAdded().

    @param holder the object that stored the value
    @param v the value stored
*/
DLLLOCAL void qore_dgc_value_stored(RObject& holder, const QoreValue& v);

class RSetHelper {
    friend class RSetHeldEdgeHelper;
#ifdef DEBUG
    friend void qore_dbg_dgc_test_recheck_orphans_oom(RObject* orphan, int64 fail_n, bool& bad_alloc_escaped,
            int64& retry_after_oom, int64& retry_after_drain, ExceptionSink* xsink);
    friend void qore_dbg_dgc_test_release_held(RObject* obj, AbstractQoreNode* node, int64 fail_n,
            bool use_null_xsink, bool& bad_alloc_escaped, int64& retry_after_oom, int64& retry_after_drain,
            ExceptionSink* xsink);
    struct DbgEmptyTag {};
    DLLLOCAL explicit RSetHelper(DbgEmptyTag, ExceptionSink* xsink) : xsink(xsink), write_removed(nullptr) {}
#endif
public:
    //! Scans the graph reachable from an object
    /** @param obj the object
        @param xsink for exceptions raised when releasing the temporary references that the scan holds
        @param write_removed the objects that the write whose scan this is removed and still holds, if any; they are
        not rechecked as orphans, as the write's release of them is the dereference that follows (see commit())
    */
    DLLLOCAL RSetHelper(RObject& obj, ExceptionSink* xsink = nullptr,
            const QoreRemovedValueTracker* write_removed = nullptr);

    DLLLOCAL ~RSetHelper();

    //! Returns true if the scan was not made because it was deferred; see RObject::checkDeferScan()
    /** A deferred scan is made when the object's last real reference is released, from that object, so it only
        repairs what can be reached from there then.  A caller that changed a recursive set the object does not
        belong to must scan from that set itself when this returns true; see LValueHelper::objectRemoved().
    */
    DLLLOCAL bool deferred() const {
        return scan_deferred;
    }

    //! Returns true if the scan was skipped because another thread scanned the object while this one waited
    /** That scan can have started before a change this thread made, so it does not show that the object's set
        counts the change.
    */
    DLLLOCAL bool skipped() const {
        return scan_skipped;
    }

    //! Returns true if the scan failed: it collided with a lock held by a thread that does not exist in this child of
    //! fork()
    /** The lock is never released, so the scan neither waits for it nor retries; nothing was committed, and the
        graph is not collectable: a dereference that made the scan decides nothing.  See design/fork-handlers.md,
        "What the child repairs".
    */
    DLLLOCAL bool failed() const {
        return scan_failed;
    }

    //! Reports a value referenced by the node being scanned; always returns false
    DLLLOCAL bool checkNode(AbstractQoreNode* n);

    //! Reports an object or closure-bound variable referenced by the node being scanned; always returns false
    DLLLOCAL bool checkNode(RObject& robj);

    //! Reports that a container in the private data of \a holder was skipped because another thread held its lock
    /** Called by a Pattern B scanner (and QorePrivateDataScanner::contended()) instead of reporting the container's
        values, which it cannot read; the scan is made due again at \a holder (RObject::privateScanContended()), and
        this pass's commit advances no scan generation (see contended).  See design/dgc.md, "A container that a scan
        finds locked".
    */
    DLLLOCAL void containerContended(RObject& holder) {
        holder.privateScanContended();
        contended = true;
    }

    //! Waits for the lock-free releases in progress of the objects that this scan's commit put in a set
    /** A release that read no set for one of those objects before the commit can still be to come, and a verdict made
        with the object's count before it lands reads its reference as one from outside the set; see
        qore_robject_hazard_register().
    */
    DLLLOCAL void waitHazards();

#ifdef DEBUG
    //! Test hook run by scan() in every pass once it holds the rsection of the scan's root, before following any edge
    /** Tests hold a scan here to make another scan collide with it deterministically; see dbg_hold_scan().
    */
    typedef void (*dbg_root_locked_t)(RObject& root);
    DLLLOCAL static std::atomic<dbg_root_locked_t> dbg_root_locked;

    //! Test hook run by scan() in every pass that has walked the graph, before it counts the internal references
    /** The pass holds the rsection of every object it entered; the values of containers in their private data can
        still be given up meanwhile.  Tests hold a scan here to release such a value deterministically after the scan
        has read it; see dbg_hold_scan_walked().
    */
    DLLLOCAL static std::atomic<dbg_root_locked_t> dbg_scan_walked;
#endif

private:
    enum class NodeKind : unsigned char {
        Object,
        List,
        Hash,
        Closure,
        BoundCallback,
        Reference,
    };

    //! A node of the scanned graph
    struct ScanNode {
        // the RObject or AbstractQoreNode
        void* ptr;
        NodeKind kind;
        // true while the node is on the component stack
        bool on_stack = false;
        // true if the scan acquired the object's rsection
        bool unlock = false;
        // true if the scan acquired the object's rsection in shared mode
        bool unlock_shared = false;
        // true for an object whose members are not scanned
        bool leaf = false;
        // true if the node keeps its component from being closed: it references an object that the scan did not
        // enter, or its values can change without a scan of it
        bool open = false;
        int index = -1;
        int lowlink = -1;
        int component = -1;
        // the number of references from nodes in the same component, if the component is marked as cyclic
        int internal = 0;
        // for an object, RObject::edge_gen as read before the scan followed its edges
        unsigned edge_gen = 0;
        // for an object, RObject::remove_gen as read before the scan followed its edges
        unsigned remove_gen = 0;
        // true if the node references an object the scan did not enter because it is in a closed set or a current
        // closed region: its component is not closed, but can be part of a new region
        bool refs_skipped = false;

        DLLLOCAL ScanNode(void* ptr, NodeKind kind) : ptr(ptr), kind(kind) {
        }
    };

    //! A reference from one node to another
    struct ScanEdge {
        int from;
        // the target node, or -1 if the target is not scanned or not yet reached
        int to;
        void* target;
        NodeKind kind;
    };

    //! A node whose edges are being followed
    struct ScanFrame {
        int node;
        size_t next;
        size_t end;
    };

    std::vector<ScanNode> nodes;
    // maps objects and nodes to their index in nodes, or to -1 for objects that are not scanned
    std::unordered_map<const void*, int> node_map;
    std::vector<ScanEdge> edges;
    std::vector<ScanFrame> frames;
    // the Tarjan component stack
    std::vector<int> stack;
    // the size of each component and whether it has a cycle with an object or closure-bound variable in it
    std::vector<unsigned> component_size;
    std::vector<char> component_cyclic;
    // whether no node of the component references a node outside it
    std::vector<char> component_closed;
    // whether the component's objects already have exactly the recursive set that this scan would assign
    std::vector<char> component_unchanged;
    // the object the scan started at; only its scan generation has to advance when nothing changed
    RObject* root_obj = nullptr;
    // the objects that the write whose scan this is removed and still holds; see the constructor
    const QoreRemovedValueTracker* write_removed = nullptr;
    // the recursive set of the object the scan started at, which the scan always enters
    RSet* root_rset = nullptr;
    // RSet::untracked_edge_epoch as read before the current pass followed any edge
    unsigned scan_epoch = 0;

    // the root's closed region, referenced, and the root's component in it: an object of that component is always
    // entered (see checkNode())
    RRegion* root_region = nullptr;
    int root_region_comp = -1;
    // whether each region reached is current, as decided in this pass; every key is referenced
    std::unordered_map<RRegion*, char> region_memo;
    // edges into regions that were not entered: the node, and the region (referenced by region_memo)
    std::vector<std::pair<int, RRegion*>> region_edges;
    // edges into closed sets that were not entered: the node, and the object reached (held with a weak reference)
    std::vector<std::pair<int, RObject*>> closed_edges;
    // true when the scan takes the rsection of every object it enters to itself, which it has to do to
    // change a recursive set; set from the root object's last outcome (RObject::scan_wrote)
    bool exclusive = false;
    // set when a pass in shared mode found a recursive set that it has to change
    bool need_exclusive = false;
    // set when the scan found a recursive set that it has to assign, in either mode
    bool changed = false;
    // set when the scan was not made because the object has real references; see deferred()
    bool scan_deferred = false;
    // true if another thread scanned the object while this one waited; see skipped()
    bool scan_skipped = false;
    // true if the scan collided with a lock held by a thread that does not exist in this child of fork(); see failed()
    bool scan_failed = false;
    //! Set when this pass skipped the values of a container whose lock another thread held; see containerContended()
    /** The commit of such a pass advances no scan generation: a scan waiting for this one would otherwise take its
        result as current (RScanHelper::needScan()) and skip the scan that reads the container.
    */
    bool contended = false;
    //! The objects that this scan's commit put in a set when they had none; see waitHazards()
    std::vector<RObject*> newly_set;
    //! Set when this pass registered a notification with the owner of a lock it could not take
    /** A scan that gives up asks the constructor to roll back and retry, and the retry only makes progress
        because notifier.wait() blocks until the owner of the lock releases it.  Every path that abandons a
        pass therefore has to go through tryRSectionLock*NotifyWaitRead(), which registers the notification
        the wait needs; a pass abandoned without one has nothing to wait for, so the retry loop spins at 100%
        CPU forever, producing no output and never completing.  Recorded here rather than read back from the
        notifier because the owner may release the lock, and clear the notification, before the constructor
        looks at it.
    */
    bool retry_notified = false;
    //! this scan's sequence number, recorded on the rsections it takes exclusively; see RNotifier::owner_scan
    uint64_t scan_id = 0;
    //! the passes this scan has abandoned on a lock conflict
    uint64_t abandoned = 0;
    int next_index = 0;
    // the node whose edges are being reported
    int current = -1;

    // true while the edges being reported are held by a private data container with its own lock, which may be
    // changed after the lock is released
    bool hold_edges = false;
    // the values held for such edges until the scan ends, also over restarts, as releasing them can run destructors
    // that scan the object that this scan started at
    std::unordered_set<const void*> held;
    std::vector<AbstractQoreNode*> held_nodes;
    std::vector<RObject*> held_objects;
    //! Pre-allocated batch for null-xsink scans so releaseHeld() can defer held_nodes without allocating on OOM (qore#9728)
    std::unique_ptr<DgcDeferredNodeBatch> held_nodes_batch;

    // list of RSet objects to be invalidated when the transaction is committed
    rs_set_t tr_invalidate;

    // objects of invalidated recursive sets that are not scanned
    rset_t tr_out;

    //! Objects of the invalidated recursive sets that this scan did not reach and that may now be garbage
    /** Each is held with a weak reference and rechecked by recheckOrphans() once the scan's locks are released;
        see commit().
    */
    std::vector<RObject*> recheck_objects;

    // RSectionLock notification helper when waiting on locks
    RNotifier notifier;

    ExceptionSink* xsink;

    //! true if this scan is accounted; see qore_scan_accounting_enabled()
    bool acct = false;
    //! the graph nodes this scan entered, when accounted
    uint64_t acct_nodes = 0;
    //! the nodes of the graph of this scan's commit that are not in a sealed component, when accounted
    /** The root's component and every component that cannot be part of a closed region: a later scan enters them
        again whatever regions are current.  Set by assignRegions(); see QoreScanAccountingRecord::unsealed.
    */
    uint64_t acct_unsealed = 0;
    //! the name of the object whose rsection the last abandoned pass could not take
    /** Copied when the pass abandons, while the edge that reached the object still keeps it alive: the object can
        be freed while this scan waits for its rsection.
    */
    std::string wait_on;

#ifdef DEBUG
    int lcnt = 0;
    DLLLOCAL void inccnt() { ++lcnt; }
    DLLLOCAL void deccnt() { --lcnt; }
#else
    DLLLOCAL void inccnt() {}
    DLLLOCAL void deccnt() {}
#endif

    //! Scans the graph; returns true on a lock error
    DLLLOCAL bool scan(RObject& root);

    //! Returns the index of the node for an object or other node, locking an object when it is first reached
    /** @return the index, or -1 if the object is not scanned or on a lock error, in which case lock_error is set
    */
    DLLLOCAL int getNode(void* ptr, NodeKind kind, bool& lock_error);

    //! Assigns the node its index, pushes it on the component stack and records its edges
    DLLLOCAL void startNode(int id);

    //! Counts the references within each component with a cycle
    DLLLOCAL void countInternalReferences();

    //! Marks each component from which no reference leaves
    DLLLOCAL void findClosedComponents();

    //! Marks each component whose recursive set is already in place and does not have to be replaced
    DLLLOCAL void findUnchangedComponents();

    //! Returns true if the set has exactly the objects and nodes that the scan found for the component
    DLLLOCAL bool matchesComponent(RSet& rs, int component);

    //! Locks the unscanned members of the recursive sets to be replaced; returns true on a lock error
    DLLLOCAL bool prepareCommit();

    // queues nodes not scanned to tr_invalidate and tr_out; returns true on a lock error
    DLLLOCAL bool removeInvalidate(RSet* ors, int tid);

    // commit transaction
    DLLLOCAL void commit();

    //! Rechecks the objects in recheck_objects, releasing the weak references held on them
    DLLLOCAL void recheckOrphans();

    // rollback transaction due to a lock error, or to start over with exclusive rsections
    DLLLOCAL void rollback(bool yield = true);

    //! Returns true if the region, and every region it depends on, is current; memoized in region_memo
    DLLLOCAL bool regionCurrent(RRegion* r);

    //! Records the components of the committed scan that cannot reach its root as a closed region
    /** Called by commit() while the scan still holds the rsections of the objects it entered; see RRegion.
    */
    DLLLOCAL void assignRegions();

    //! Releases the references to the regions held by the pass
    DLLLOCAL void releaseRegionState();

    //! Releases the rsection that the scan took for an object, in the mode it took it in
    DLLLOCAL void unlockNode(const ScanNode& n);

    class WeakContainerEdges;

    //! Releases the temporary references held for the edges of private data containers and of lists and hashes that
    //! weak references designate
    DLLLOCAL void releaseHeld();

    DLLLOCAL RSetHelper(const RSetHelper&) = delete;
    DLLLOCAL RSetHelper& operator=(const RSetHelper&) = delete;
};

//! Reports the values of a private data container, which may be changed after its lock is released
/** The scan keeps the values alive until it ends: each object with a weak reference, as the scan checks objects when
    it reaches them, and each other node with a strong reference, which also prevents changes to a list or hash.
*/
class RSetHeldEdgeHelper {
public:
    DLLLOCAL explicit RSetHeldEdgeHelper(RSetHelper& rsh) : rsh(rsh), old(rsh.hold_edges) {
        rsh.hold_edges = true;
    }

    DLLLOCAL ~RSetHeldEdgeHelper() {
        rsh.hold_edges = old;
    }

private:
    RSetHelper& rsh;
    bool old;
};

class qore_object_private;

//! one in-progress dereference on one thread, linked into an intrusive per-thread stack
/** Every node is a member of the robject_dereference_helper that owns the dereference, and that
    helper lives on the C++ stack for exactly the lifetime of the dereference, so the stack of
    in-progress dereferences needs no allocation and no thread_local destructor.  See
    t_deref_inprogress in lib/RSet.cpp for what the stack is used for.
*/
struct robject_deref_frame {
    const RObject* o = nullptr;
    robject_deref_frame* next = nullptr;
};

/** this class ensures that RObjects will not be deleted until all deref() calls are complete
 */
class robject_dereference_helper {
protected:
    RObject* o;
    qore_object_private* qo = nullptr;
    int refs;
    bool del,
        do_scan = false,
        deferred_scan,
        handed_off = false;
    // this thread's entry in the stack of in-progress dereferences; see lib/RSet.cpp
    robject_deref_frame frame;

public:
    DLLLOCAL robject_dereference_helper(RObject* obj, bool real = false);

    //! Creates the helper for a dereference whose reference may already have been released
    /** @param obj the object
        @param real whether the reference is a real reference
        @param released_last true if RObject::tryFastDeref() has already released the reference and it was the last
        one; the helper then only registers the dereference in progress, so that the deletion that follows waits for
        the dereferences of other threads that are still using the object
    */
    DLLLOCAL robject_dereference_helper(RObject* obj, bool real, bool released_last);

    DLLLOCAL ~robject_dereference_helper();

    // return our reference count as captured atomically in the constructor
    DLLLOCAL int getRefs() const {
        return refs;
    }

    //! Returns true if this dereference captured a deferred scan, without consuming it
    /** The lock-free fast path in qore_object_private::customDeref() has to know whether a rescan was
        requested before it decides to skip the rsection, and the slow path still has to consume the flag
        with deferredScan() afterwards.
    */
    DLLLOCAL bool hasDeferredScan() const {
        return deferred_scan;
    }

    // return an indicator if we have a deferred scan or not
    DLLLOCAL bool deferredScan() {
        if (deferred_scan) {
            deferred_scan = false;
            return true;
        }
        return false;
    }

    // return an indicator if we should do a scan or not
    DLLLOCAL bool doScan() const {
        return do_scan;
    }

    // mark for final dereferencing
    // another thread is already destroying the object: we hand off deletion responsibility
    // and the destructor will report del=false to derefDone so the waiter-vs-deleter invariant
    // in RObject::derefDone() is not tripped; the destructor releases the object's base weak
    // reference only if this dereference released the last reference (refs == 0), not when
    // del was set by willDelete() while references remained
    DLLLOCAL void finalDeref(qore_object_private* obj) {
        assert(!qo);
        qo = obj;
        handed_off = true;
    }

    // mark that we will be deleting the object
    // (and therefore need to wait for any in progress dereferences to complete before deleting)
    DLLLOCAL void willDelete() {
        assert(!del);
        del = true;
    }

    //! the deletion that this dereference decided is abandoned, as another thread has taken a reference since
    /** (qore_object_private::takeLastDeleteReference(), takeCollectDeleteReference()): the dereference does not delete
        the object, so it does not wait as a deleter for the other dereferences, and a scan that it captured and has not
    made is due again
    */
    DLLLOCAL void abandonDelete() {
        del = false;
        if (deferred_scan) {
            deferred_scan = false;
            o->deferred_scan.store(true, std::memory_order_release);
        }
    }
};

//! runtime scan accounting and scan waits; see design/dgc.md "Diagnosing scan contention"
/** Accounting is enabled for the life of the process when the \c QORE_SCAN_STATS environment variable is set at
    startup; its value is the path the table is written to at exit, with the process id appended.
*/
DLLLOCAL bool qore_scan_accounting_enabled();

//! scan accounting for one scan root, as returned by qore_scan_accounting_snapshot()
struct QoreScanAccountingRecord {
    //! the name of the scan root: an object's class name, or "<closure-variable>" for all closure-bound variables
    std::string root;
    //! scans started at the root that ran
    uint64_t scans = 0;
    //! scans started at the root that were deferred because it had real references
    uint64_t deferred = 0;
    //! scans skipped because another thread had just scanned the root
    uint64_t already = 0;
    //! passes abandoned because another thread held an rsection the scan needed
    uint64_t restarts = 0;
    //! passes restarted to take the rsections exclusively
    uint64_t exclusive = 0;
    //! graph nodes entered
    uint64_t nodes = 0;
    //! nodes of the committed graphs outside the closed regions recorded by their commits
    /** The nodes of the root's strongly connected component and of every component that cannot be recorded in a
        closed region (see RRegion), counted once per scan that commits.  Unlike \c nodes, it does not depend on
        which regions were current when a scan ran (a current region is not entered), nor on passes abandoned or
        restarted: for a given graph it is fixed, which makes it the measure of how a scan's work grows with a
        part of the graph that is not in a closed region.
    */
    uint64_t unsealed = 0;
    //! time spent in the scans, in nanoseconds
    uint64_t total_ns = 0;
    //! time spent waiting for other threads' rsections, in nanoseconds
    uint64_t wait_ns = 0;
    //! the longest single scan, in nanoseconds
    uint64_t max_ns = 0;
};

//! returns the accounting table; empty when accounting is not enabled
DLLLOCAL std::vector<QoreScanAccountingRecord> qore_scan_accounting_snapshot();

//! a thread waiting in a scan for another thread's rsection, as returned by qore_scan_wait_snapshot()
struct QoreScanWaitRecord {
    //! the waiting thread
    int tid;
    //! the name of the waiting scan's root; see QoreScanAccountingRecord::root
    std::string root;
    //! the name of the object or variable whose rsection the scan waits for; see QoreScanAccountingRecord::root
    std::string wait_on;
    //! the thread holding it, or -1 if it is held by scans in shared mode
    int owner_tid;
    //! when the wait started (monotonic clock, microseconds)
    int64_t since_us;
    //! true if the thread waits for the holder's scan to complete, false if it waits for the rsection's release
    bool scan_wait;
    //! the passes the scan has abandoned so far, this one included
    uint64_t restarts;
    //! the graph nodes the abandoned pass had entered: the size of the graph walked before the collision
    uint64_t nodes;
};

//! returns the threads currently waiting in a scan for another thread's rsection
DLLLOCAL std::vector<QoreScanWaitRecord> qore_scan_wait_snapshot();

#ifdef DEBUG
class Counter;
//! debug builds: sets a Counter to be decremented (once) when the next scan starts waiting for another thread
DLLLOCAL void q_set_scan_wait_notify(Counter* c);

//! the state of another thread's scan, faked by q_dbg_wait_scan_complete()
/** No std container or algorithm is used for this type (q_dbg_wait_scan_complete() takes an initializer list, not
    a std::vector): DLLLOCAL does not hide every instance of one.  The libstdc++ of GCC 13 (not that of GCC 15) copies
    and destroys the elements of a trivial type with static member templates of explicit specializations
    (std::__copy_move<...>::__copy_m(), std::_Destroy_aux<true>::__destroy()), and GCC gives such an instance the
    default visibility of its class (namespace std) whatever the visibility of its template arguments, so libqore
    would export std::__copy_move::__copy_m<QoreDbgScanSlot> (qore#9367; see tools/check-libqore-exports.py)
*/
struct DLLLOCAL QoreDbgScanSlot {
    //! the thread; a TID that no running thread uses
    int tid;
    //! the scan it runs, or 0
    uint64_t scan;
    //! the thread whose scan it waits for to complete, or -1
    int wait_tid;
    //! that scan, or 0
    uint64_t wait_scan;
    //! whether it waits for an rsection to be released by something other than a scan
    bool release_waiting;
};

//! debug builds: makes the calling thread's scan wait for a scan of a faked thread to complete
/** The slots of the faked threads are restored to idle before this returns.  The wait must end without another
    thread: the scan waited for is complete or waits for a release in \a slots, or the wait would close a cycle.

    @param slots the faked threads
    @param tid the thread whose scan to wait for
    @param scan the scan to wait for
    @param self the calling thread's scan

    @return false if the wait was not made because it would close a cycle, true if it ended
*/
DLLLOCAL bool q_dbg_wait_scan_complete(std::initializer_list<QoreDbgScanSlot> slots, int tid, uint64_t scan,
        uint64_t self);

//! debug builds: waits until at least \a n threads wait on the scan completion wait for the scan of thread \a tid
/** A thread is counted once it waits on the condition: it has released the lock there, so a child created with
    fork() after this returns inherits it as a waiter of the condition.

    @return true if the threads wait, false if the time limit expired first or \a tid has no scan slot
*/
DLLLOCAL bool q_dbg_wait_scan_done_waiters(int tid, unsigned n, int timeout_ms);

//! debug builds: waits until the scan of thread \a tid waits for an rsection to be released by something other than a
//! scan, as its scan slot shows
/** @return true if it does, false if the time limit expired first or \a tid has no scan slot
*/
DLLLOCAL bool q_dbg_wait_scan_release_waiting(int tid, int timeout_ms);

//! debug builds: waits until at least \a n scans wait on the condition of the hazard waits for a lock-free release
//! of \a obj to finish
/** A scan is counted once it waits on the condition: it has released the lock there, so a child created with fork()
    after this returns inherits it as a waiter of the condition.

    @return true if the scans wait, false if the time limit expired first
*/
DLLLOCAL bool q_dbg_wait_hazard_waiters(const RObject* obj, unsigned n, int timeout_ms);

//! the collector's state of one thread, as q_dbg_collector_thread_state() reads it
struct QoreDbgCollectorThreadState {
    //! the scan the thread runs, or 0
    uint64_t scan = 0;
    //! the number of threads waiting for its scan to complete or to start waiting for a release
    unsigned waiters = 0;
    //! the thread whose scan its scan waits for, or -1
    int wait_tid = -1;
    //! that scan, or 0
    uint64_t wait_scan = 0;
    //! whether its scan waits for an rsection to be released by something other than a scan
    bool release_waiting = false;
    //! whether its hazard slot publishes a lock-free release in progress
    bool hazard_published = false;
    //! whether a scan waits for that release to finish
    bool hazard_waiter = false;
    //! whether the registry of scan waits lists the thread
    bool scan_wait_registered = false;
};

//! debug builds: reads the collector's state of a thread: its scan slot, its hazard slot and its scan wait record
/** @return false if \a tid has no scan slot (TID 0, or a TID outside the thread list)
*/
DLLLOCAL bool q_dbg_collector_thread_state(int tid, QoreDbgCollectorThreadState& state);
#endif

#endif
