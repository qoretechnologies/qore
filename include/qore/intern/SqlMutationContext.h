/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SqlMutationContext.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Datasource/pool-scoped structured mutation observer support; see
    design/datasource-mutation-observer.md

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

#ifndef _QORE_SQLMUTATIONCONTEXT_H

#define _QORE_SQLMUTATIONCONTEXT_H

#include <qore/QoreReferenceCounter.h>
#include <qore/QoreThreadLock.h>

#include <atomic>
#include <memory>
#include <map>
#include <string>
#include <vector>

struct QoreReceiverLocationView;

/** @defgroup sql_mutation_event_codes SQL mutation observer event codes

    Values for the \c "event" key of \c SqlMutationEventInfo.  Event codes are stable; new codes may
    be added in the future, so observers must ignore unknown codes.
*/
///@{
//! a transaction has been started on the datasource
#define SQL_MUTATION_EVENT_TX_BEGIN         1
//! an operation is about to be executed; this is an admission point
#define SQL_MUTATION_EVENT_PRE_EXEC         2
//! an operation has been executed
#define SQL_MUTATION_EVENT_POST_EXEC        3
//! a transaction outcome is known
#define SQL_MUTATION_EVENT_OUTCOME          4
//! a bounded stream is about to start; this is an admission point
#define SQL_MUTATION_EVENT_STREAM_BEGIN     5
//! a bounded stream has consumed more bytes; this is an admission point
#define SQL_MUTATION_EVENT_STREAM_PROGRESS  6
//! a bounded stream has finished
#define SQL_MUTATION_EVENT_STREAM_END       7
///@}

/** @defgroup sql_stmt_class_codes SQL statement class codes

    Values for the \c "stmt_class" key of \c SqlMutationEventInfo.  The statement class is derived
    structurally from the core API used; no SQL text is ever inspected.
*/
///@{
//! a read operation: select, selectRow, selectRows, the typed and columnar variants, or describe
#define SQL_STMT_CLASS_READ         1
//! a mutating operation issued with Datasource::exec() or Datasource::execRaw()
#define SQL_STMT_CLASS_EXEC         2
//! a mutating operation issued with a prepared SQLStatement
#define SQL_STMT_CLASS_STMT_EXEC    3
//! a transaction start
#define SQL_STMT_CLASS_BEGIN        4
//! a commit, including an autocommit
#define SQL_STMT_CLASS_COMMIT       5
//! a rollback
#define SQL_STMT_CLASS_ROLLBACK     6
//! a bounded stream operation
#define SQL_STMT_CLASS_STREAM       7
///@}

/** @defgroup sql_mutation_outcome_codes SQL mutation observer outcome codes

    Values for the \c "outcome" key of \c SqlMutationEventInfo.  All outcomes are derived from
    control flow; no error text is ever matched.
*/
///@{
//! the operation completed and the transaction remains open
#define SQL_MUTATION_OUTCOME_OK                 1
//! the driver raised an exception and the connection is intact
#define SQL_MUTATION_OUTCOME_ERROR              2
//! the transaction was committed and the commit is known to have succeeded
#define SQL_MUTATION_OUTCOME_COMMIT             3
//! a commit was attempted but its result is unknown; this is never reported as a rollback
#define SQL_MUTATION_OUTCOME_COMMIT_AMBIGUOUS   4
//! the transaction was rolled back
#define SQL_MUTATION_OUTCOME_ROLLBACK           5
//! a rollback was attempted and failed; no commit was attempted
#define SQL_MUTATION_OUTCOME_ROLLBACK_ERROR     6
//! the connection was lost or aborted with no commit in flight
#define SQL_MUTATION_OUTCOME_LOST_CONNECTION    7
//! the operation was rejected at an admission point and was not executed
#define SQL_MUTATION_OUTCOME_NOT_EXECUTED       8
///@}

/** @defgroup sql_mutation_effect_codes SQL mutation declared effect codes

    Values for the \c "effect" key of \c SqlMutationInfo.  This is a closed set; the core assigns no
    policy meaning to any of these values.
*/
///@{
//! the operation cannot increase storage
#define SQL_MUTATION_EFFECT_NONE            0
//! the operation may increase storage, bounded by \c "max_growth_bytes" if declared
#define SQL_MUTATION_EFFECT_MAY_GROW        1
//! the operation only reclaims storage
#define SQL_MUTATION_EFFECT_RECLAIM_ONLY    2
///@}

/** @defgroup sql_mutation_mask_codes SQL mutation observer event mask codes

    Values for the event mask passed when registering an observer.
*/
///@{
//! transaction start and transaction outcome events
#define SQL_MUTATION_MASK_TX        (1 << 0)
//! pre- and post-execution events for mutating statements
#define SQL_MUTATION_MASK_EXEC      (1 << 1)
//! pre- and post-execution events for read operations
#define SQL_MUTATION_MASK_READ      (1 << 2)
//! bounded stream events
#define SQL_MUTATION_MASK_STREAM    (1 << 3)
//! the default mask: transactions, mutating statements, and streams, but not reads
#define SQL_MUTATION_MASK_DEFAULT   (SQL_MUTATION_MASK_TX | SQL_MUTATION_MASK_EXEC \
                                        | SQL_MUTATION_MASK_STREAM)
//! all events
#define SQL_MUTATION_MASK_ALL       (SQL_MUTATION_MASK_TX | SQL_MUTATION_MASK_EXEC \
                                        | SQL_MUTATION_MASK_READ | SQL_MUTATION_MASK_STREAM)
///@}

//! the default error code raised when an observer rejects an operation
#define SQL_MUTATION_REJECTED_ERR "SQL-MUTATION-REJECTED"
//! the error code raised when an observer uses the transaction of the object that it observes in a way that it cannot
#define SQL_MUTATION_OBSERVER_ERR "SQL-MUTATION-OBSERVER-ERROR"
//! the error code raised for an invalid mutation declaration
#define SQL_MUTATION_DECLARATION_ERR "SQL-MUTATION-DECLARATION-ERROR"

#ifdef DEBUG
/** @defgroup sql_mutation_debug_fault_codes SQL mutation debug fault boundary codes

    Debug builds only.  Values selecting the boundary at which an armed connection abort is
    triggered; see dbg_ds_arm_connection_abort() in lib/ql_debug.cpp.
*/
///@{
//! no fault is armed
#define SQL_MUTATION_FAULT_NONE             0
//! abort the connection after the statement has been executed and before any commit
/** the operation is reported with \c LOST_CONNECTION; \c replay_safe is \c True, but in autocommit mode with a driver
    whose server commits each statement itself it is \c False
*/
#define SQL_MUTATION_FAULT_AFTER_EXEC       1
//! abort the connection while a commit is in flight
/** the transaction is reported with \c COMMIT_AMBIGUOUS, since the core cannot know whether the
    server applied the commit
*/
#define SQL_MUTATION_FAULT_ON_COMMIT        2
//! abort the connection after the driver has successfully committed
/** the transaction is reported with \c COMMIT_AMBIGUOUS even though the debug harness knows that
    the server applied the commit; this deterministically exercises the durable branch of commit
    uncertainty without changing production commit handling
*/
#define SQL_MUTATION_FAULT_AFTER_COMMIT     3
///@}

//! the error code raised by an armed debug connection abort
#define SQL_MUTATION_DEBUG_ABORT_ERR "DBI:DBG:CONNECTION-ABORTED"
#endif

class Datasource;
class ResolvedCallReferenceNode;
class QoreSandboxContext;
class QoreObject;

//! how a mutation declaration is pushed or removed: by the code that owns the datasource or pool, or by other code
//! (qore#9040)
/** A declaration that code pushes on a datasource or pool that it does not own (sandboxed code under tenant isolation
    that uses an object that the host lends it) is scoped to that code's sandbox: only operations that the code of that
    sandbox issues carry it, and only that code removes it; so a declaration that such code leaves pushed on a thread
    describes no later operation of other code on that thread, and such code cannot remove a declaration of the owner.
    A declaration of the owner describes the operations of every code on the thread, as before.
*/
class SqlMutationDeclarationScope {
public:
    //! the scope of a push or removal by the calling code on \a obj
    DLLLOCAL explicit SqlMutationDeclarationScope(const QoreObject& obj);

    //! the scope of the owner (the C++ API, which trusted code calls)
    DLLLOCAL SqlMutationDeclarationScope() = default;

    DLLLOCAL ~SqlMutationDeclarationScope();

    SqlMutationDeclarationScope(const SqlMutationDeclarationScope&) = delete;
    SqlMutationDeclarationScope& operator=(const SqlMutationDeclarationScope&) = delete;

    //! returns true if the calling code owns the object
    DLLLOCAL bool isOwner() const {
        return !sandbox;
    }

    //! returns a new reference to the sandbox of the calling code if it does not own the object, otherwise nullptr
    DLLLOCAL QoreSandboxContext* refSandbox() const;

    //! returns the object of the push or removal, or nullptr for the scope of the owner
    DLLLOCAL const QoreObject* getReceiver() const {
        return receiver;
    }

private:
    //! the sandbox of the code that does not own the object; never nullptr for such code
    QoreSandboxContext* sandbox = nullptr;
    //! the object of the push or removal; its provenance is not the calling code's sandbox (qore#9040)
    const QoreObject* receiver = nullptr;
};

//! the declaration that a SqlMutationDeclaration object pushes and removes (qore#9040)
/** The constructor of SqlMutationDeclaration pushes the declaration through the object's own API, which records here
    the entry that it pushed; its destructor removes that entry, whatever code destroys the object, so that code that
    hands its declaration object to other code does not make that code remove another declaration.
*/
struct SqlMutationDeclarationTicket {
    //! the datasource or pool object
    const QoreObject* ds;
    //! the identity of the entry pushed; 0 = none, or removed
    int64 id = 0;
    //! the thread that pushed the entry, whose declaration stack it is on
    int tid = 0;
    //! true while the entry is pushed, false while it is removed
    bool push = true;

    DLLLOCAL SqlMutationDeclarationTicket(const QoreObject* ds) : ds(ds) {
    }
};

//! the ticket of the SqlMutationDeclaration object that pushes or removes a declaration in this thread, if any
DLLLOCAL extern constinit thread_local SqlMutationDeclarationTicket* sql_mutation_declaration_ticket;

//! returns the ticket of the SqlMutationDeclaration object that pushes a declaration on \a ds in this thread, if any
DLLLOCAL inline SqlMutationDeclarationTicket* sql_mutation_push_ticket(const QoreObject* ds) {
    SqlMutationDeclarationTicket* t = sql_mutation_declaration_ticket;
    // only the first push on the object records its entry
    return (t && t->ds == ds && t->push && !t->id) ? t : nullptr;
}

//! returns the ticket of the SqlMutationDeclaration object that removes its declaration from \a ds in this thread,
//! if any
DLLLOCAL inline SqlMutationDeclarationTicket* sql_mutation_pop_ticket(const QoreObject* ds) {
    SqlMutationDeclarationTicket* t = sql_mutation_declaration_ticket;
    return (t && t->ds == ds && !t->push) ? t : nullptr;
}

//! sets the ticket of a SqlMutationDeclaration object for the calls that it makes in this thread
class SqlMutationDeclarationTicketHelper {
public:
    DLLLOCAL SqlMutationDeclarationTicketHelper(SqlMutationDeclarationTicket* t)
            : prev(sql_mutation_declaration_ticket) {
        sql_mutation_declaration_ticket = t;
    }

    DLLLOCAL ~SqlMutationDeclarationTicketHelper() {
        sql_mutation_declaration_ticket = prev;
    }

private:
    SqlMutationDeclarationTicket* prev;
};

//! a single mutation observer event; all fields are supplied by the core
struct SqlMutationEvent {
    //! @ref sql_mutation_event_codes
    int event = 0;
    //! @ref sql_stmt_class_codes
    int stmt_class = 0;
    //! @ref sql_mutation_outcome_codes; 0 = not an outcome event
    int outcome = 0;
    //! -1 = not applicable, 0 = false, 1 = true
    int replay_safe = -1;
    //! -1 = not applicable
    int64 declared_bytes = -1;
    //! -1 = not applicable
    int64 consumed_bytes = -1;
    //! transaction identity assigned by the core
    const char* tx_id = nullptr;
    //! sequence of this event within the transaction
    int64 tx_seq = 0;
    //! transaction state at the boundary
    bool in_transaction = false;
    //! autocommit state of the datasource
    bool autocommit = false;
    //! if non-null and holding an exception, the driver exception reported to the observer
    /** the exception is not consumed and is not modified
    */
    ExceptionSink* driver_xsink = nullptr;

    DLLLOCAL SqlMutationEvent(int event, int stmt_class) : event(event), stmt_class(stmt_class) {
    }

    //! returns the event mask bit that gates this event
    DLLLOCAL int64 getMaskBit() const;

    //! returns true if this event is an admission point
    DLLLOCAL bool isAdmission() const {
        return event == SQL_MUTATION_EVENT_PRE_EXEC
            || event == SQL_MUTATION_EVENT_STREAM_BEGIN
            || event == SQL_MUTATION_EVENT_STREAM_PROGRESS;
    }
};

//! returns the object whose private data a registration walk reads with a private-data visitor now, or nullptr
//! (qore#6948)
/** Set by the walks of the registration check and of the mark around the call of the visitor of each object; a
    visitor of a class whose private data shares state with other objects records it there (see
    SqlMutationContext::appendValuesForCheck())
*/
DLLLOCAL QoreObject* qore_private_data_visit_object();

//! returns true if the private-data visitor that runs now reads the values for the marking walk of a registration,
//! not for its check (qore#6948), or for a store of host code in a registered object (qore#9346)
/** The contents of a queue are channel data, which that walk does not mark (qore#7882): a visitor of a class that
    holds a queue leaves them out then, so that they are treated as those of a queue that the value holds directly
*/
DLLLOCAL bool qore_private_data_visit_marks();

//! returns false if the private-data visitor that runs now must not wait for a lock that is held (qore#9732)
/** The thread of the check can hold the lock of an object then: the visitor only tries the lock, and reports one that is
    held with qore_private_data_values_busy()
*/
DLLLOCAL bool qore_private_data_visit_waits();

//! a change of the mutation observer or of the declarations of a datasource or pool, checked against the registered
//! objects that read its mutation context through other objects (qore#6948)
/** A mutation context is shared by the copies of an object, and inherited by the objects made from it with
    newDatasource() and newPool(), whose operations its observer observes as well (qore#9040).  A registration reads
    the context of the object that it registers and the contexts that it inherits, and records the object in each
    (SqlMutationContext::appendValuesForCheck()), so a change of a context made through any object that shares it
    or that is the original of an object that inherits it is checked as a store into each registered object that
    reads it, as it would be if it were made on that object: a change that a store into the registered object
    would refuse is refused (\c SANDBOX-REGISTRATION-ERROR), and the values of a change of code that no sandbox
    governs are marked as such a store marks them.  This is the counterpart of the Promise and Future objects that
    guard a shared Future state (qore_future_private::getGuardObjects()).

    Declarations are checked only against the objects whose own context it is (that share it): an object that
    inherits a context does not run with its declarations.

    The objects read are checked without the lock, and the change is then made with the lock of the context held
    only if no object was recorded in it and none of the objects checked was registered since: otherwise the change
    is not made (stale()) and the caller checks it again.  A registration records an object after it marked it and
    before it reads the context, with the lock held, so a change that it does not read is checked.  No walk waits
    for a change.

    Usage (the scope is consumed by the first change of a context that the thread makes in it):
    @code{.cpp}
while (true) {
    SqlMutationGuardedChange gc(false);
    if (gc.check(self, ctx, args, what, xsink)) {
        return QoreValue();
    }
    ds->setMutationObserver(...);
    if (!gc.stale()) {
        break;
    }
}
    @endcode
*/
class SqlMutationGuardedChange {
public:
    //! installs the change for the thread; \a declaration: a change of the declarations
    DLLLOCAL SqlMutationGuardedChange(bool declaration);

    //! releases the objects read and restores the change of the thread that this one replaced
    DLLLOCAL ~SqlMutationGuardedChange();

    SqlMutationGuardedChange(const SqlMutationGuardedChange&) = delete;
    SqlMutationGuardedChange& operator=(const SqlMutationGuardedChange&) = delete;

    //! reads the objects recorded in \a ctx (nullptr: the object has no context yet) and checks \a args against
    //! each registered one but \a self as a store into it
    /** @return 0 for OK, -1 if the change is refused (an exception is raised in \a xsink)
    */
    DLLLOCAL int check(const QoreObject* self, const SqlMutationContext* ctx, const QoreListNode* args,
            const char* what, ExceptionSink* xsink);

    //! returns true if the change was not made because an object was recorded in the context or registered after
    //! check(): the caller checks it again
    DLLLOCAL bool stale() const {
        return is_stale;
    }

    //! called by a change of \a ctx with its lock held: returns true if the change must not be made (stale)
    /** Only the first change of a context that the thread makes in the scope is the guarded one: a change of
        another context, or a later one, is not affected
    */
    DLLLOCAL static bool staleLocked(const SqlMutationContext* ctx);

private:
    SqlMutationGuardedChange* prev;
    const SqlMutationContext* ctx = nullptr;
    std::vector<QoreObject*> objs;
    std::vector<bool> was;
    unsigned gen = 0;
    bool declaration;
    bool checked = false;
    bool consumed = false;
    bool is_stale = false;
};

#ifdef DEBUG
//! Sets the code that the next guarded change of a mutation context of the calling thread runs once, after the change
//! was checked and before it is made (tests, qore#6948)
DLLLOCAL void qore_dbg_set_mutation_guard_hook(ResolvedCallReferenceNode* hook);
//! Runs the hook set with qore_dbg_set_mutation_guard_hook(), if any, and clears it; returns -1 if it raised an
//! exception
DLLLOCAL int qore_dbg_run_mutation_guard_hook(ExceptionSink* xsink);
#endif

//! makes a change of the mutation context of \a self with \a change, checked against the registered objects that read
//! the context through other objects (see SqlMutationGuardedChange; qore#6948)
/** @param self the object whose context is changed
    @param get_ctx returns the context of \a self, or nullptr if it has none yet
    @param declaration true for a change of the declarations
    @param args the values stored (the arguments of the method)
    @param what the change, for the message of a refusal
    @param xsink for the refusal
    @param change makes the change; it is called again if the context was read by a registration after the check

    @return 0 for OK, -1 if the change is refused (an exception is raised in \a xsink)
*/

template <typename C, typename F>
DLLLOCAL int sql_mutation_guarded_change(const QoreObject* self, C get_ctx, bool declaration, const QoreListNode* args,
        const char* what, ExceptionSink* xsink, F change) {
    while (true) {
        SqlMutationGuardedChange gc(declaration);
        if (gc.check(self, get_ctx(), args, what, xsink)) {
            return -1;
        }
#ifdef DEBUG
        // a test registers an object that reads the context here, after the check and before the change (once)
        if (qore_dbg_run_mutation_guard_hook(xsink)) {
            return -1;
        }
#endif
        change();
        if (!gc.stale()) {
            return 0;
        }
    }
}

//! datasource- or pool-scoped mutation observer and declaration state
/** One context is shared by a DatasourcePool and all of its pooled Datasource objects, which is
    what allows a per-thread declaration to survive connection allocation and release within a
    transaction, and what keeps two pools in the same process independent.

    The context is created lazily; qore_ds_private::mutation_ctx is nullptr until an observer or a
    declaration is registered, or until the object is copied (copy(), newDatasource() and newPool()
    create it first, so that the copy shares or inherits it; qore#9040), so unmonitored datasources
    cost one null pointer test per operation.

    All public methods are thread-safe.
*/
class SqlMutationContext {
public:
    DLLLOCAL SqlMutationContext() = default;

    //! creates the context of a new datasource or pool that the calling code makes from one whose context is
    //! \a inherited (newDatasource(), newPool(); qore#9040)
    /** The observer of \a inherited (and of the context that it inherits from, if any) observes the operations on
        the new object as well, with the declarations pushed on the new object, and it is not changed through the new
        object: setObserver() and clearObserver() change only the new object's own observer, which is called after
        it.  The owner of the original changes it on the original, which changes it for the new object as well.  A
        new object can be made from a new object again, so the chain of inherited contexts can be of any length: every
        walk of it (hasObserver(), observes(), dispatch(), deref()) is a loop, never a recursion.

        @param inherited the context of the original, which is referenced for the new one
    */
    DLLLOCAL explicit SqlMutationContext(SqlMutationContext* inherited) : inherited(inherited->refSelf()) {
    }

    DLLLOCAL ~SqlMutationContext();

    //! returns a new reference to this object
    DLLLOCAL SqlMutationContext* refSelf() const {
        refs.ROreference();
        return const_cast<SqlMutationContext*>(this);
    }

    //! dereferences the object and deletes it when the last reference is removed
    DLLLOCAL void deref(ExceptionSink* xsink);

    //! returns the number of objects recorded as ones whose registration walk read the context (tests, qore#6948)
    DLLLOCAL size_t getGuardCount() const {
        AutoLocker al(m);
        return guards.size();
    }

    //! returns true if an observer is currently registered, also an inherited one (see SqlMutationContext(SqlMutationContext*))
    /** this is the fast-path check; it performs a single relaxed atomic load for a context that inherits no observer
    */
    DLLLOCAL bool hasObserver() const {
        // the chain of inherited contexts is walked in a loop: it can be of any length (qore#9040)
        for (const SqlMutationContext* c = this; c; c = c->inherited) {
            if (c->observer_active.load(std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }

    //! returns true if an observer is registered and the given mask bit is selected, also an inherited one
    DLLLOCAL bool observes(int64 mask_bit) const {
        // the chain of inherited contexts is walked in a loop: it can be of any length (qore#9040)
        for (const SqlMutationContext* c = this; c; c = c->inherited) {
            if (c->observer_active.load(std::memory_order_relaxed)
                    && (c->event_mask.load(std::memory_order_relaxed) & mask_bit)) {
                return true;
            }
        }
        return false;
    }

    //! registers the own observer of the context; takes ownership of the callback reference and the argument
    /** An inherited observer is not changed (see SqlMutationContext(SqlMutationContext*)).  The view of the calling
        code is kept with the observer (qore#9255); if it cannot be captured (out of memory), an exception is raised in
        \a xsink, the callback and the argument are released and nothing is changed
    */
    DLLLOCAL void setObserver(ResolvedCallReferenceNode* cb, int64 mask, QoreValue arg, ExceptionSink* xsink);

    //! removes the own observer of the context, if any; an inherited observer is not changed
    DLLLOCAL void clearObserver(ExceptionSink* xsink);

    //! validates and pushes a declaration for the current thread
    /** @param info the declaration
        @param scope the code that pushes it (see SqlMutationDeclarationScope); the sandbox of code that does not own
        the object is taken from it
        @param ticket if not nullptr, the entry pushed is recorded in it

        @return 0 for OK, -1 if the declaration is invalid, in which case an exception has been
        raised in \a xsink and nothing has been pushed
    */
    DLLLOCAL int pushDeclaration(const QoreHashNode* info, SqlMutationDeclarationScope& scope,
            SqlMutationDeclarationTicket* ticket, ExceptionSink* xsink);

    //! validates and pushes a declaration of the owner for the current thread (the C++ API)
    DLLLOCAL int pushDeclaration(const QoreHashNode* info, ExceptionSink* xsink) {
        SqlMutationDeclarationScope scope;
        return pushDeclaration(info, scope, nullptr, xsink);
    }

    //! pops a declaration for the current thread
    /** With \a ticket, the entry recorded in it, if it is still pushed (a declaration that code that does not own
        the object left pushed is removed with the owner's declaration that it was pushed in; qore#9040).  Otherwise,
        for the owner, the innermost declaration of the owner, and with it any declaration of other code that was left
        pushed after it; for code that does not own the object, the innermost declaration of its sandbox.

        @return 0 for OK, -1 if there was no declaration to pop, in which case an exception has been
        raised in \a xsink
    */
    DLLLOCAL int popDeclaration(const SqlMutationDeclarationScope& scope, SqlMutationDeclarationTicket* ticket,
            ExceptionSink* xsink);

    //! pops the innermost declaration of the owner for the current thread (the C++ API)
    DLLLOCAL int popDeclaration(ExceptionSink* xsink) {
        SqlMutationDeclarationScope scope;
        return popDeclaration(scope, nullptr, xsink);
    }

    //! returns a new reference to the innermost declaration for the current thread that describes the operations of
    //! the calling code, or nullptr
    /** A declaration that code that does not own the object pushed describes only the operations of the code of its
        sandbox (qore#9040)
    */
    DLLLOCAL QoreHashNode* getDeclaration() const;

    //! returns a new unique transaction identity for this context
    DLLLOCAL void getNewTransactionId(std::string& tx_id);

    //! appends the observer callbacks and arguments (if any) of this context and of every context that it inherits
    //! to \a rv for sandbox registration checks (qore#6948)
    /** An inherited observer observes the operations of the object of this context as well (see
        SqlMutationContext(SqlMutationContext*)), so a registration reads it with the context's own.

        With \a guard (the object whose private data a registration walk reads; see
        qore_private_data_visit_object()), the object is recorded in this context and in every context that it
        inherits, before their values are read, with the lock of each held: a change made to one of them through
        another object (one that shares it, a copy, or that it was made from, with newDatasource() or newPool())
        is then checked as a store into \a guard if it is registered (see SqlMutationGuardedChange).

        @return true on success, false if the object could not be recorded (out of memory)
    */
    DLLLOCAL bool appendValuesForCheck(QoreListNode& rv, QoreObject* guard = nullptr) const;

#ifdef DEBUG
    //! arms a one-shot connection abort for the operation with the given \c "op_id"
    /** Debug builds only; exposed to %Qore as dbg_ds_arm_connection_abort() so that a test can
        produce a structural connection loss at an exact operation boundary on a real driver,
        deterministically and with no sleep, poll, retry, or randomness.

        The arming lives on the context rather than on the connection because a DatasourcePool
        shares one context with every connection it pools: a test arms the pool without knowing
        which connection its thread will be allocated.

        @param op_id the exact declared operation identity to abort on
        @param when the boundary; see @ref sql_mutation_debug_fault_codes
        @param observer_statement true to abort a statement that a mutation observer callback issues in the thread
        under the operation's declaration instead of the operation's own statement (issue #8358)
    */
    DLLLOCAL void dbgArmFault(const char* op_id, int when, bool observer_statement = false);

    //! returns true if the arming matches \a op_id and \a when, consuming it
    /** The arming is one-shot, so a test can never see a second abort it did not ask for, and it is
        consumed only by the exact boundary it names: an operation passes several boundaries, so
        matching on the operation alone would let an earlier boundary swallow an arming meant for a
        later one.  A statement that an observer callback issues in the calling thread runs under the
        declaration of the operation but is not that operation: it takes only an arming made for an
        observer's statement, and the operation's own statement takes only one that is not (issue #8358).

        @param op_id the declared operation identity at the boundary being passed
        @param when the boundary being passed; see @ref sql_mutation_debug_fault_codes
    */
    DLLLOCAL bool dbgTakeArmedFault(const char* op_id, int when);

    //! returns true if any fault is armed
    DLLLOCAL bool dbgFaultArmed() const {
        return dbg_fault_armed.load(std::memory_order_relaxed);
    }
#endif

    //! delivers an event to the observer
    /** The observer is called with a clean ExceptionSink; anything it raises is assimilated into
        \a xsink afterwards, so that a driver exception already present in \a xsink is always
        reported before an observer exception, and so that an observer never sees a partially
        unwound exception state.

        An inherited observer (see SqlMutationContext(SqlMutationContext*)) is called first, with the declarations
        of this context; if it rejects an admission event, the own observer is not called for it (qore#9040).

        @return 0 to continue; -1 if an admission event was rejected or raised an exception, in
        which case the caller must not execute the operation.  Notification events always return 0:
        an observer can never change an outcome that has already happened.
    */
    DLLLOCAL int dispatch(const SqlMutationEvent& event, const Datasource& ds, ExceptionSink* xsink);

private:
    //! a declaration pushed in a thread
    struct DeclEntry {
        QoreHashNode* decl;
        //! the identity of the entry, unique in the context
        int64 id;
        //! the sandbox of the code that pushed it if it does not own the object; nullptr for the owner (qore#9040)
        QoreSandboxContext* sandbox;
    };

    //! per-thread declaration stack and re-entrancy depth
    struct ThreadState {
        typedef std::vector<DeclEntry> decl_stack_t;

        decl_stack_t decls;
        //! non-zero while an observer callback is running in this thread
        int depth = 0;

        DLLLOCAL bool empty() const {
            return decls.empty() && !depth;
        }
    };

    typedef std::map<int, ThreadState> tmap_t;

    mutable QoreThreadLock m;
    mutable QoreReferenceCounter refs;

    //! an object whose registration walk read the context (see appendValuesForCheck(); qore#6948)
    struct Guard {
        //! a transient reference
        QoreObject* obj;
        //! true if the context is the object's own (shared with its copies), false if the object's context inherits
        //! it
        bool own;
    };
    //! the objects whose registration walk read the context, with the lock held (see appendValuesForCheck())
    mutable std::vector<Guard> guards;
    //! incremented with the lock held when an object is added to \a guards
    mutable unsigned guard_gen = 0;
    //! the size of \a guards at which the next addition removes the objects that were deleted first (see
    //! addGuardLocked())
    mutable size_t guard_prune_at = 16;

    friend class SqlMutationGuardedChange;

    //! records \a guard with the lock held; returns false if it could not be recorded (out of memory)
    /** Before the list grows past \a guard_prune_at, the objects in it that were deleted are removed from it: a deleted
        object is never registered again, so no change needs to be checked against it.  Their references are moved
        to \a dead, which the caller releases after the lock (qore#6948).
    */
    DLLLOCAL bool addGuardLocked(QoreObject* guard, bool own, std::vector<QoreObject*>& dead) const;

    //! removes the own observer of the context, if any, with no check of a guarded change (see
    //! SqlMutationGuardedChange)
    DLLLOCAL void clearObserverIntern(ExceptionSink* xsink);

    //! the context of the object that the object of this context was made from with newDatasource() or newPool(),
    //! whose observer observes the operations on this one as well; nullptr if none (qore#9040)
    SqlMutationContext* const inherited = nullptr;

    ResolvedCallReferenceNode* observer = nullptr;
    QoreValue observer_arg;
    //! the view of the call-stack locations of the code that registered \a observer, captured when it registered:
    //! the driver exceptions given to the observer are converted with it, not with the view of the code that runs
    //! the SQL (qore#9255); set and read with \a m held, with \a observer
    std::shared_ptr<const QoreReceiverLocationView> observer_view;

    //! fast-path flags; only ever written with the lock held
    std::atomic<bool> observer_active{false};
    std::atomic<bool> decl_active{false};
    std::atomic<int64> event_mask{0};

    //! the identity counter of the declarations pushed; written with the lock held
    int64 decl_counter = 0;

    //! transaction identity counter for this context
    std::atomic<int64> tx_counter{0};

    //! process-unique identity for this context, assigned lazily; 0 = not yet assigned
    mutable std::atomic<int64> ctx_id{0};

#ifdef DEBUG
    //! the operation identity the armed fault applies to; empty = no fault armed
    std::string dbg_fault_op_id;
    //! the armed boundary; see @ref sql_mutation_debug_fault_codes
    int dbg_fault_when = SQL_MUTATION_FAULT_NONE;
    //! true if the armed fault applies to a statement of a mutation observer callback (issue #8358)
    bool dbg_fault_observer = false;
    //! fast-path flag; only ever written with the lock held
    std::atomic<bool> dbg_fault_armed{false};
#endif

    tmap_t tmap;

    //! removes the thread state entry if it is empty; called with the lock held
    DLLLOCAL void pruneThreadIntern(tmap_t::iterator i) {
        if (i->second.empty()) {
            tmap.erase(i);
            if (tmap.empty()) {
                decl_active.store(false, std::memory_order_relaxed);
            }
        }
    }

    //! validates a declaration hash; returns 0 for OK, -1 with an exception raised
    DLLLOCAL static int checkDeclaration(const QoreHashNode* info, ExceptionSink* xsink);

    //! returns true if the declaration describes the operations of the calling code (qore#9040)
    DLLLOCAL static bool visibleToCaller(const DeclEntry& e);

    //! releases the declarations given; called without the lock held
    DLLLOCAL static void releaseEntries(std::vector<DeclEntry>& v, ExceptionSink* xsink);

    //! returns the innermost declaration visible to the calling code, from the declarations of a thread copied with
    //! references; releases the copies
    DLLLOCAL static QoreHashNode* selectVisible(std::vector<DeclEntry>& v);

    //! delivers an event to the own observer of this context; \a decls is the context whose declarations describe
    //! the operation
    DLLLOCAL int dispatchOwn(const SqlMutationEvent& ev, const Datasource& ds, const SqlMutationContext& decls,
            ExceptionSink* xsink);

    //! decrements the observer re-entrancy depth for the given thread
    DLLLOCAL void endDispatch(int tid);

    //! returns the process-unique identity of this context, assigning it on first use
    DLLLOCAL int64 getContextId() const;

    SqlMutationContext(const SqlMutationContext&) = delete;
    SqlMutationContext& operator=(const SqlMutationContext&) = delete;
};

#endif // _QORE_SQLMUTATIONCONTEXT_H
