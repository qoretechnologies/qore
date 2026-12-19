/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QoreWaitGraph.h

  Qore Programming Language

  Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QOREWAITGRAPH_H
#define _QORE_INTERN_QOREWAITGRAPH_H

#include "qore/common.h"

#include <vector>

struct QoreLazySharedEntry;

//! One thread of a cycle of waits that qore_wait_graph_add_value_wait() or qore_wait_graph_add_thread_wait() found
struct QoreWaitGraphHop {
    //! the thread
    int tid;
    //! true if the thread waits for a value that another thread builds, false if it waits for a module load
    bool value_wait;
};

//! The wait-for graph of the threads that wait for the build of a lazy shared value or for the load of a module that
//! another thread runs (qore#7684, qore#8919)
/** Each waiting thread has one edge: to the entry of the value that it waits for, whose builder it waits for (read
    when the graph is walked, as the builder of an entry changes when a build fails), or to the thread that loads the
    module, which stops when that load ends (qore_wait_graph_end_thread_waits()), before the waiting thread runs
    again.  A wait that would close a cycle of such waits, of one kind or mixed, is refused, and the caller raises an
    exception instead of waiting.

    The graph has a lock of its own, a leaf lock that is taken with the lock of a lazy shared value or the module
    manager's lock held, and under which no other lock is taken.  A thread removes its edge when it stops waiting.
*/

//! Records that thread \a tid waits for the builder of \a entry, or returns -1 (and records nothing) if the wait would
//! close a cycle
/** @param tid the waiting thread
    @param entry the entry of the value; it must stay allocated until the edge is removed (the waiting thread holds it)
    @param cycle if not null and the wait would close a cycle, receives the threads of the cycle, from \a tid back to
    \a tid

    @throw std::bad_alloc nothing is recorded then
*/
DLLLOCAL int qore_wait_graph_add_value_wait(int tid, const QoreLazySharedEntry* entry,
        std::vector<QoreWaitGraphHop>* cycle = nullptr);

//! Records that thread \a tid waits for thread \a owner_tid, or returns -1 (and records nothing) if the wait would
//! close a cycle
/** @param tid the waiting thread
    @param owner_tid the thread that it waits for
    @param key the load that it waits for: qore_wait_graph_end_thread_waits() with the same key ends the wait for
    \a owner_tid when the load ends; the key must not be reused for another load while the edge exists
    @param cycle if not null and the wait would close a cycle, receives the threads of the cycle, from \a tid back to
    \a tid

    @throw std::bad_alloc nothing is recorded then
*/
DLLLOCAL int qore_wait_graph_add_thread_wait(int tid, int owner_tid, const void* key,
        std::vector<QoreWaitGraphHop>* cycle = nullptr);

//! The load that the edges of qore_wait_graph_add_thread_wait() with \a key wait for has ended
/** The waiting threads wait for nothing until they run again and record their next wait, if any: otherwise a thread
    that the ended load ran could be seen as waited for by a thread that will run, and its next wait for a value that
    such a thread builds would be refused as a cycle
*/
DLLLOCAL void qore_wait_graph_end_thread_waits(const void* key);

//! Removes the edge of thread \a tid, if any
DLLLOCAL void qore_wait_graph_remove(int tid);

#ifdef DEBUG
//! Waits until thread \a tid waits for the builder of a lazy shared value; returns false on timeout (qore#7684)
DLLLOCAL bool qore_wait_graph_dbg_wait_value_waiting(int tid, int64 timeout_ms);
#endif

#endif
