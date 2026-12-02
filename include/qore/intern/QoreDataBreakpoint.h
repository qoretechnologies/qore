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
#include <map>
#include <memory>
#include <mutex>
#include <vector>

class QoreProgram;
class QoreHashNode;
class QoreListNode;
class ExceptionSink;
struct ThreadLocalProgramData;

//! The data breakpoints (watches) of a Program (qore#5565)
/** A data breakpoint watches a global variable, or a local variable of a frame of a thread, with an optional path of
    hash keys and list indices into its value.  A watch is not checked in the stores of the variable: the thread
    compares the watched value with a snapshot at its debugger events (ThreadLocalProgramData::dbgStep(),
    dbgFunctionExit() and dbgException()), which run only while a debugger is attached; a write of a watched global
    variable notes the writing thread (qore_data_watch_note_write()), so that only that thread compares the watches of
    the variable, and the thread that made the change stops.  See design/debugger-data-breakpoints.md.

    The registry is thread-safe: watches can be added, enabled, disabled and removed while the threads of the
    Program run.  Its lock is a leaf lock: no value is read, copied or compared while it is held.
*/
class QoreDataWatchRegistry {
public:
    DLLLOCAL QoreDataWatchRegistry();
    DLLLOCAL ~QoreDataWatchRegistry();

    DLLLOCAL QoreDataWatchRegistry(const QoreDataWatchRegistry&) = delete;
    DLLLOCAL QoreDataWatchRegistry& operator=(const QoreDataWatchRegistry&) = delete;

    //! returns true if the Program has a watch that is enabled and in scope; the gate of the debugger events
    /** One relaxed load: the events of a Program with no watch pay nothing more
    */
    DLLLOCAL bool active() const {
        return count.load(std::memory_order_relaxed);
    }

    //! adds and enables a watch of the Program
    /** @param pgm the Program
        @param target the target (\c var, \c path, \c frame, \c access; see Qore::DataBreakpointTarget); a local
        variable is looked up in the frame of the current thread, counted as for get_local_vars()

        @return the ID of the watch, or 0 if an exception was raised (\c DATA-BREAKPOINT-ERROR)
    */
    DLLLOCAL unsigned add(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink);

    //! removes a watch; returns 0 for OK, -1 if the watch does not exist (exception raised)
    DLLLOCAL int remove(unsigned id, ExceptionSink* xsink);

    //! enables or disables a watch; returns 0 for OK, -1 for an error (exception raised)
    /** A watch that went out of scope cannot be enabled again
    */
    DLLLOCAL int setEnabled(unsigned id, bool enabled, ExceptionSink* xsink);

    //! returns the watches of the Program (a list of Qore::DataBreakpointInfo hashes)
    DLLLOCAL QoreListNode* getList(ExceptionSink* xsink) const;

    //! removes every watch: when the Program leaves its debugger or is deleted
    DLLLOCAL void clear();

    //! compares the watches that the thread checks at a debugger event
    /** Called in the thread of \a tlpd for its Program, with no lock held: the watches of the global variables that the
        thread wrote since its last event, and the watches of the local variables of the thread

        @param report false to take new snapshots of the watches without comparing them (the values that the
        debugger set while the thread was stopped); then nullptr is returned

        @param expired if not null, the IDs of the watches of local variables that the comparison found out of scope
        are appended (see ThreadLocalProgramData::dbgDataBreakpointsExpired())

        @return the hits (a list of Qore::DataBreakpointHit hashes), or nullptr if no watched value changed
    */
    DLLLOCAL QoreListNode* check(ThreadLocalProgramData* tlpd, ExceptionSink* xsink, bool report = true,
            std::vector<unsigned>* expired = nullptr);

    //! ends the watches of the local variables of the frames that end (those whose frame depth is at least
    //! \a depth) in the thread of \a tlpd
    /** @param expired if not null, the IDs of the watches that end are appended
    */
    DLLLOCAL void frameExit(ThreadLocalProgramData* tlpd, int depth, std::vector<unsigned>* expired = nullptr);

    //! ends the watches of the local variables of a thread whose data in the Program is deleted
    DLLLOCAL void dropThread(ThreadLocalProgramData* tlpd);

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

    //! counts a watch that becomes enabled and in scope; \a m must be held
    DLLLOCAL void activate(Watch& w);
    //! uncounts a watch that is enabled and in scope; \a m must be held
    DLLLOCAL void deactivate(Watch& w);
    //! uncounts a watch that is removed or expires (see activate() and ThreadLocalProgramData::dbg_data_watches);
    //! \a m must be held
    DLLLOCAL void unlink(Watch& w);
    //! ends a watch of a local variable that went out of scope; \a m must be held; returns true if it ended now,
    //! false if it had ended before
    DLLLOCAL bool expire(Watch& w);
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
#endif

#endif
