/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreDataBreakpoint.h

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

#ifndef _QORE_INTERN_QOREDATABREAKPOINT_H
#define _QORE_INTERN_QOREDATABREAKPOINT_H

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

class QoreProgram;
class QoreHashNode;
class QoreListNode;
class ExceptionSink;
class ThreadLocalVariableData;
struct ThreadLocalProgramData;

//! The most elements and keys in all that the value of a data breakpoint can have (qore#5565)
/** A value is compared element by element at the debugger events; a data breakpoint whose value has more is refused
    when it is added or enabled, and ends when its snapshot is refreshed with a larger value.  A data breakpoint can
    give a smaller limit (Qore::DataBreakpointTarget::max_elements).
*/
#define QORE_DATA_BREAKPOINT_MAX_ELEMENTS 100000

//! The data breakpoints (watches) of a Program (qore#5565)
/** A data breakpoint watches a global variable, a local variable of a frame of a thread, a closure-bound variable,
    a member of an object or a thread_local variable (the value of each thread), with an optional path of hash keys
    and list indices into its value.  A watch is not checked
    in the stores of the variable: the thread compares the watched value with a snapshot at its debugger events
    (ThreadLocalProgramData::dbgStep(), dbgFunctionExit() and dbgException()), which run only while a debugger is
    attached; a write of a watched global variable or of a member of a watched object notes the writing thread
    (qore_data_watch_note_write(), qore_data_watch_note_object_write()), so that only that thread compares the watches
    of the variable or object, and the thread that made the change stops.  A writer that has no debugger events of the
    Program (the code of another Program, a thread that no debugger debugs, a C++ thread) is recorded process-wide,
    and the next event of any thread of the Program compares the watch and reports the change without stopping.  Each
    thread compares its own value of a watched thread_local variable at each of its events, with a snapshot of its
    own, as only the thread changes its value.  See design/debugger-data-breakpoints.md.

    The registry is thread-safe: watches can be added, enabled, disabled and removed while the threads of the
    Program run.  Its lock is a leaf lock: no value is read, copied or compared while it is held.
*/
class QoreDataWatchRegistry {
public:
    DLLLOCAL QoreDataWatchRegistry();
    DLLLOCAL ~QoreDataWatchRegistry();

    DLLLOCAL QoreDataWatchRegistry(const QoreDataWatchRegistry&) = delete;
    DLLLOCAL QoreDataWatchRegistry& operator=(const QoreDataWatchRegistry&) = delete;

    //! returns true if the Program has a watch that is enabled and in scope, or a watch of a member or a
    //! closure-bound variable that has not ended; the gate of the debugger events
    /** Relaxed loads only: the events of a Program with no watch pay nothing more.  A disabled watch of a member or
        a closure-bound variable keeps the events checking whether its object was deleted or its variable released
    */
    DLLLOCAL bool active() const {
        return count.load(std::memory_order_relaxed) || shared_count.load(std::memory_order_relaxed);
    }

    //! returns true if the Program has a watch of a thread_local variable, which can hold snapshots of the values of
    //! threads (see dropThread()); a relaxed load
    DLLLOCAL bool hasThreadLocalWatches() const {
        return tl_count.load(std::memory_order_relaxed);
    }

    //! returns the state of the registry's watches of global variables and members: bit 0 is set while it has one,
    //! ended or not, and the other bits count the changes of bit 0 (see the record of writes for other Programs in
    //! design/debugger-data-breakpoints.md); a sequentially consistent load
    DLLLOCAL uint64_t anchorState() const {
        return anchor_state.load(std::memory_order_seq_cst);
    }

    //! counts a watch of a global variable or member; the lock of the watched flags must be held
    DLLLOCAL void refAnchorWatch();
    //! uncounts a watch of a global variable or member; the lock of the watched flags must be held
    DLLLOCAL void unrefAnchorWatch();

    //! adds and enables a watch of the Program
    /** @param pgm the Program
        @param target the target (\c var, \c path, \c frame, \c access, \c max_elements; see
        Qore::DataBreakpointTarget); a local variable is looked up in the frame of the current thread, counted as for
        get_local_vars(); a path that reaches a member of an object anchors the watch at the member of that object

        @param owner the number of the attachment of the debugger that adds the watch (see clear())
        @param check if not null, the watch is checked and not added: set to its Qore::DataBreakpointInfo hash (with
        \c id 0), and 0 is returned

        @return the ID of the watch, or 0 if an exception was raised (\c DATA-BREAKPOINT-ERROR)
    */
    DLLLOCAL unsigned add(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink, uint64_t owner,
            QoreHashNode** check = nullptr);

    //! removes a watch; returns 0 for OK, -1 if the watch does not exist (exception raised)
    DLLLOCAL int remove(unsigned id, ExceptionSink* xsink);

    //! enables or disables a watch; returns 0 for OK, -1 for an error (exception raised)
    /** A watch that ended cannot be enabled again
    */
    DLLLOCAL int setEnabled(unsigned id, bool enabled, ExceptionSink* xsink);

    //! returns the watches of the Program (a list of Qore::DataBreakpointInfo hashes)
    DLLLOCAL QoreListNode* getList(ExceptionSink* xsink) const;

    //! removes the watches of a debugger that leaves the Program or is replaced, or every watch
    /** @param owner the number of the attachment of the debugger to the Program; 0 for every watch, when the Program is
        deleted
    */
    DLLLOCAL void clear(uint64_t owner = 0);

    //! compares the watches that the thread checks at a debugger event
    /** Called in the thread of \a tlpd for its Program, with no lock held: the watches of the global variables and
        objects that the thread wrote since its last event, the watches of the local variables of the thread, the
        watches of the closure-bound variables of the code that the thread runs, the watches of thread_local
        variables (the thread's own values, with its own snapshots), and the watches that writers with no debugger
        event of the Program changed

        @param report false to take new snapshots of the watches without comparing them (the values that the
        debugger set while the thread was stopped); then nullptr is returned

        @param expired if not null, the IDs of the watches that the comparison found ended (out of scope, an object
        deleted, a closure-bound variable released, a value with too many elements) are appended (see
        ThreadLocalProgramData::dbgDataBreakpointsExpired())

        @param foreign if not null, set to the changes made by writers with no debugger event of the Program (a list
        of Qore::DataBreakpointHit hashes with \c foreign set), which do not stop the thread, or nullptr

        @return the hits (a list of Qore::DataBreakpointHit hashes), or nullptr if no watched value changed
    */
    DLLLOCAL QoreListNode* check(ThreadLocalProgramData* tlpd, ExceptionSink* xsink, bool report = true,
            std::vector<unsigned>* expired = nullptr, QoreListNode** foreign = nullptr);

    //! ends the watches of the local variables of the frames that end (those whose frame depth is at least
    //! \a depth) in the thread of \a tlpd
    /** @param expired if not null, the IDs of the watches that end are appended
    */
    DLLLOCAL void frameExit(ThreadLocalProgramData* tlpd, int depth, std::vector<unsigned>* expired = nullptr);

    //! ends the watches of the local variables of a thread whose data in the Program is deleted, and drops the
    //! thread's snapshots of its values of the thread_local variables that the Program watches
    /** Called before the data is freed, so that no watch keeps its address, which the data of another thread can
        take
    */
    DLLLOCAL void dropThread(ThreadLocalProgramData* tlpd);

    //! moves the watches of the local variables of a thread whose entries move down by one on its stack
    /** Called in the thread of \a tlpd before the entry at \a index of \a block is removed and those above it move
        down (ThreadLocalVariableData::uninstantiateBelowTop()).  A watch of the variable that is removed gets no
        position: it ends at the next comparison
    */
    DLLLOCAL void localEntryRemoved(ThreadLocalProgramData* tlpd, const void* block, int index);

    //! makes the registry usable in a child process created with fork(), where only the forking thread exists
    DLLLOCAL void fixupAfterFork();

private:
    struct Watch;
    struct Candidate;

    //! protects the watches; a leaf lock
    mutable std::mutex m;
    //! the watches by ID
    std::map<unsigned, std::unique_ptr<Watch>> watches;
    //! the number of watches that are enabled and in scope
    std::atomic<unsigned> count{0};
    //! the number of the watches of closure-bound variables and members of objects that have not ended, enabled or
    //! not: the events check whether their objects were deleted or their variables released, and the threads that
    //! run the code of a closure-bound variable compare its watches
    std::atomic<unsigned> shared_count{0};
    //! the number of the watches of thread_local variables, ended or not, from when they are added until they are
    //! removed: the threads compare them at their events, and their data drops its snapshots when it is deleted;
    //! changed under \a m
    std::atomic<unsigned> tl_count{0};
    //! the sequence number of the last record of a writer with no debugger event that the registry has processed
    //! (see qore_data_watch_note_write()); changed under \a m
    std::atomic<uint64_t> foreign_seen;
    //! the number of watches of global variables and members, ended or not; changed under the lock of the watched
    //! flags (see refAnchorWatch())
    unsigned anchor_watch_count = 0;
    //! bit 0: \a anchor_watch_count is not 0, set after the registry is counted in the process-wide count of
    //! registries with such watches, and cleared before it is uncounted; the other bits: the number of changes of
    //! bit 0, so that a reader tells whether it changed between two loads (see anchorState()); changed under the lock
    //! of the watched flags
    std::atomic<uint64_t> anchor_state{0};

    //! counts a watch that becomes enabled and in scope; \a m must be held
    DLLLOCAL void activate(Watch& w);
    //! uncounts a watch that is enabled and in scope; \a m must be held
    DLLLOCAL void deactivate(Watch& w);
    //! uncounts a watch that is removed or ends (see activate() and ThreadLocalProgramData::dbg_data_watches);
    //! \a m must be held
    DLLLOCAL void unlink(Watch& w);
    //! ends a watch; \a m must be held; returns true if it ended now, false if it had ended before
    /** @param reason the reason (a static string: \c "scope", \c "object", \c "closure" or \c "size")
    */
    DLLLOCAL bool expire(Watch& w, const char* reason);
    //! releases a removed watch, with no lock held
    DLLLOCAL static void release(std::unique_ptr<Watch> w);
};

#ifdef DEBUG
//! Debug-only: stops the next comparison of a watched value, after the value has been read and before it is copied
//! and compared, until released (qore#5565, tests)
DLLLOCAL void qore_dbg_arm_data_watch_compare_gate();
//! Debug-only: waits up to \a timeout_ms milliseconds for a comparison to stop at the gate; returns true if it did
DLLLOCAL bool qore_dbg_wait_data_watch_compare_gate(int64 timeout_ms);
//! Debug-only: lets the comparison stopped at the gate go on, and disarms the gate
DLLLOCAL void qore_dbg_release_data_watch_compare_gate();
//! Debug-only: stops the next write of a member of a watched object once the write is noted (after the value is
//! stored), until released (qore#5565, tests)
DLLLOCAL void qore_dbg_arm_data_watch_note_gate();
//! Debug-only: waits up to \a timeout_ms milliseconds for a write to stop at the note gate; returns true if one did
DLLLOCAL bool qore_dbg_wait_data_watch_note_gate(int64 timeout_ms);
//! Debug-only: lets the write stopped at the note gate go on, and disarms the gate
DLLLOCAL void qore_dbg_release_data_watch_note_gate();
//! Debug-only: stops the next addition of a data breakpoint by a debugger twice, until released: at stage 1, after
//! the Program has been checked to be a debug target and before the data breakpoint is added, and at stage 2, after
//! it has been added (and holds its reference to a watched variable) and before the Program is checked again
//! (qore#5565, tests)
DLLLOCAL void qore_dbg_arm_data_watch_add_gate();
//! Debug-only: waits up to \a timeout_ms milliseconds for the addition to stop at the given stage of the add gate;
//! returns true if it did
DLLLOCAL bool qore_dbg_wait_data_watch_add_gate(int stage, int64 timeout_ms);
//! Debug-only: lets the addition stopped at the given stage of the add gate go on; stage 2 (or more) disarms the gate
DLLLOCAL void qore_dbg_release_data_watch_add_gate(int stage);
//! Debug-only: stops the addition of a data breakpoint at the given stage of the armed add gate, with no lock held
DLLLOCAL void qore_dbg_data_watch_add_gate(int stage);
//! Debug-only: returns the number of records of writes for the other Programs made so far in the process (tests)
DLLLOCAL int64 qore_dbg_data_watch_foreign_records();
#endif

//! moves the watches of the local variables of the current thread when an entry of \a lvstack, its stack of local
//! variables, is removed below the top; see QoreDataWatchRegistry::localEntryRemoved()
DLLLOCAL void qore_data_watch_local_entry_removed(const ThreadLocalVariableData& lvstack, const void* block, int index);

#endif
