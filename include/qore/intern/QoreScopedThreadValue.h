/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreScopedThreadValue.h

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

#ifndef _QORE_INTERN_QORESCOPEDTHREADVALUE_H
#define _QORE_INTERN_QORESCOPEDTHREADVALUE_H

#include <qore/Qore.h>

#include <cstddef>
#include <cstdint>

//! Maximum number of active scoped thread-value entries linked to one thread at a time
//! (mirrors QORE_CANCEL_SCOPE_MAX_PER_THREAD so restricted code cannot allocate unbounded entries)
constexpr unsigned QORE_SCOPED_VAL_MAX_PER_THREAD = 1024;

//! Maximum number of registered scoped thread-value slots in a process
//! (slots are allocated per unrestricted module load — e.g. 4 for DataProvider — and are not reclaimed: each further
//! copy of the module that is loaded takes 4 more.  Only the code of a module whose Program has no sandbox can register
//! one, see qore_scoped_val_check_caller())
constexpr size_t QORE_SCOPED_VAL_MAX_SLOTS = 1024;

//! One active thread-local scoped value entry owned by a thread's ThreadData
/** Linked into two intrusive doubly-linked lists on the owning thread:
    - the thread's global active list (all_prev / all_next), ordered by entry time so EXIT_SCOPE_BARRIER
      (ProgramThreadCountContextHelper::finishExitWork() and qore_thread_pop_foreign_code_entry()) can unlink
      all entries with call_depth > td->cancel_scope_call_depth from the tail in O(k) pure C++ with zero
      QoreValue::discard() and zero destructors during unwinding
    - the per-slot stack (slot_prev / slot_next), so get() reads slot_tail->val in O(1) without locks

    Only sandboxed Programs (qore_program_is_sandboxed(pgm)) set EXIT_SCOPE_BARRIER: code restricted by
    parse options alone without a SandboxManager sets no barrier (by design, matching CancellationScope).
    Unrestricted code outside any sandboxed call creates entries at call_depth == 0, which remain active
    until the owning helper is destroyed, or the piece of work (a task of a ThreadPool, an item of a callback worker,
    a signal handler) or the thread ends in which they were created.

    @par Retired value disposal and destructor execution
    When an entry is unlinked during EXIT_SCOPE_BARRIER, ThreadPool task end, or cross-thread release, its
    stored QoreValue is moved onto ThreadData::retired_scoped_val_head without running destructors during
    unwinding.  The retired list is drained — calling QoreValue::discard(), which may execute destructors of
    objects previously stored by sandboxed/tenant code — by the next one of these on the owning thread:
    - qore_scoped_val_enter()
    - qore_scoped_val_leave()
    - qore_scoped_val_get()
    - release_values_of_task() (at the end of each piece of work of a thread that runs several: an idle worker holds no
      ended value)
    - qore_release_main_thread_values() (in the library cleanup, before the modules are deleted: at its start, after the
      \c del functions of the modules, after the data of each module is cleared, and after the targets of their opaque
      references are cleared, for values whose class belongs to a module.  A value whose class belongs to the script,
      whose Program has been deleted by then, is not covered: the destructor does not run normally, and its exception is
      dropped)
    - end_thread_data() (at thread cleanup, until no value is left)
    Exceptions raised by a retired value's destructor during draining are logged via printd(5, ...), counted
    in qore_scoped_val_get_retired_dtor_exceptions(), and cleared so unrelated host calls are not disrupted
    and remaining retired nodes are still freed.
*/
struct qore_scoped_val {
    //! globally unique positive token encoding (tid, thread_gen, per_thread_seq)
    int64_t token = 0;
    //! registered slot index
    uint32_t slot_id = 0;
    //! active sandboxed-call barrier depth (ThreadData::cancel_scope_call_depth) when entered
    unsigned call_depth = 0;
    //! per-thread link sequence number (for ThreadPool task-end / thread-exit cleanup)
    int64_t link_seq = 0;
    //! strong reference to the scoped value (never discarded during unwinding; moved to retired_scoped_vals)
    QoreValue val;

    //! thread-wide active list links (owned exclusively by owning thread)
    qore_scoped_val* all_prev = nullptr;
    qore_scoped_val* all_next = nullptr;
    //! per-slot stack links (owned exclusively by owning thread)
    qore_scoped_val* slot_prev = nullptr;
    qore_scoped_val* slot_next = nullptr;
    //! true while linked in the owning thread's lists
    bool linked = false;

    DLLLOCAL qore_scoped_val(int64_t t, uint32_t s, unsigned depth, int64_t seq, QoreValue v)
        : token(t), slot_id(s), call_depth(depth), link_seq(seq), val(v) {
    }
};

//! Intrusive per-slot stack head/tail on ThreadData
struct QoreScopedValSlotStack {
    qore_scoped_val* head = nullptr;
    qore_scoped_val* tail = nullptr;
};

//! Registers (or looks up idempotently) a scoped thread-value slot owned by the calling unrestricted module
DLLLOCAL int64 qore_scoped_val_register_slot(const char* name, size_t len, ExceptionSink* xsink);

//! Pushes a scoped thread value onto the current thread's stack for \a slot_id; returns a positive token (0 on error)
//! @note May drain retired scoped values on this thread and run their destructors (see qore_scoped_val).
DLLLOCAL int64 qore_scoped_val_enter(const QoreObject* helper, int64 slot_id, QoreValue val, ExceptionSink* xsink);

//! Removes the scoped thread value identified by \a token (same-thread O(1) unlink or cross-thread deferred release)
//! @note May drain retired scoped values on this thread and run their destructors (see qore_scoped_val).
DLLLOCAL void qore_scoped_val_leave(const QoreObject* helper, int64 slot_id, int64 token, ExceptionSink* xsink);

//! Returns a referenced copy of the active value for \a slot_id on the current thread (or NOTHING if none)
//! @note May drain retired scoped values on this thread and run their destructors (see qore_scoped_val).
DLLLOCAL QoreValue qore_scoped_val_get(int64 slot_id, ExceptionSink* xsink);

//! Returns the process-wide count of exceptions raised by retired scoped-value destructors during draining
DLLLOCAL uint64_t qore_scoped_val_get_retired_dtor_exceptions();

#ifdef DEBUG
//! Debug-only: sets the current thread's scoped-value sequence counter (for testing 28-bit wrap behavior)
DLLLOCAL void qore_scoped_val_dbg_set_seq(int64 seq);
#endif

#endif // _QORE_INTERN_QORESCOPEDTHREADVALUE_H
