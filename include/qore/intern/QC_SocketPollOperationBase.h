/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_SocketPollOperationBase.h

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

#ifndef _QORE_CLASS_SOCKETPOLLOPERATIONBASE_H

#define _QORE_CLASS_SOCKETPOLLOPERATIONBASE_H

// Public API — SocketPollOperationBase class definition
#include "qore/SocketPollOperationBase.h"
#include "qore/QoreThreadLock.h"
#include "qore/QoreCondition.h"

// Internal-only: QPP class init function
DLLLOCAL QoreClass* initSocketPollOperationBaseClass(QoreNamespace& qorens);

//! Called by the destructor of the Qore object of a C++ poll operation that releases its state with its last reference
/** An explicit \c delete runs the destructor while an async I/O controller can still hold the operation and continue
    it on an I/O thread; the controller then cancels the operation (see AsyncIoControllerPriv::opObjectDeleted()).
    Does not wait for the I/O threads and runs no Qore code.

    @param op the operation of the object
*/
DLLLOCAL void qore_socket_poll_op_object_deleted(SocketPollOperationBase* op);

//! Releases the claim of a socket poll operation on its socket (its non-blocking mode) once the operation has ended
/** Called where the operation is continued (SocketPollOperation::continuePoll(), the async I/O controller) when a step
    raised an error (\a error) or the operation reached its goal, so that an operation that ended never keeps its
    socket from new operations, whether or not its object is still referenced (qore#8298); the release in the
    operation's deref() is the backstop.  Does nothing for an operation that is not a SocketPollSocketOperationBase,
    or that has not ended

    @param op the operation
    @param error true if the step that ended the operation raised an error
*/
DLLLOCAL void qore_socket_poll_op_release_claim_if_ended(SocketPollOperationBase* op, bool error);

//! Makes one step of a poll operation: SocketPollOperationBase::continuePoll() at the boundary that every caller of a
//! step uses (the Qore-language continuePoll() and the asynchronous I/O controller; qore#8298)
/** For an operation that claims a socket, the step begins and ends under the socket's lock: an operation that ended
    with an error is not continued (SOCKET-POLL-OPERATION-ENDED), nor is one whose step runs in another thread
    (SOCKET-POLL-OPERATION-ERROR); a step that raises an error ends the operation and releases its claim (also the
    last attempt of an operation whose deadline has passed: an I/O error ends it as an error, while one that asks to
    wait again times out and is aborted by the controller), and one that reaches its goal releases its claim

    A step that is refused is not a step of the operation: it changes nothing of the operation, whose step the other
    caller drives, and \a rejected tells the caller so that the refusal is reported without ending the operation or
    releasing its claim

    @param op the operation
    @param xsink for the exceptions of the step
    @param rejected if not null, set to true if the step was refused (the operation ended, or another thread runs a
    step)
    @param terminal if not null, set to true if the step was refused because the operation has ended or is being
    aborted (it is never continued again), false if another caller runs its step (qore#8311)
*/
DLLLOCAL QoreHashNode* qore_socket_poll_op_continue(SocketPollOperationBase* op, ExceptionSink* xsink,
        bool* rejected = nullptr, bool* terminal = nullptr);

//! Makes a step of a poll operation for the Qore-language method continuePoll()
/** As qore_socket_poll_op_continue(), but a refusal is reported only with its exception: if the method is called by
    code that runs in the step of another operation, that step was not refused.
*/
DLLLOCAL QoreHashNode* qore_socket_poll_op_continue_from_code(SocketPollOperationBase* op, ExceptionSink* xsink);

//! Aborts a poll operation at the boundary that every caller of abort() from outside the operation uses (the
//! Qore-language abort(), the asynchronous I/O controller, a DelegatingPollOperation; qore#8311)
/** For an operation that claims a socket, an abort and a step never overlap: an abort requested while a step runs is
    made when the step ends (the step's result is then discarded with SOCKET-POLL-OPERATION-ENDED), and no step
    begins while an abort runs.  The claim is thus handed over only once no step can use the socket any more.  An
    aborted operation has ended and is not continued again.
*/
DLLLOCAL void qore_socket_poll_op_abort(SocketPollOperationBase* op, ExceptionSink* xsink);

//! The aborts of the inner operations of a server poll operation (Http2PollOperation, Http3ServerPollOperation;
//! qore#8496)
/** The first abort of the operation takes its inner operations under the operation's lock and aborts them once it has
    released the lock, as their aborts wait for the I/O thread of the socket, which takes the lock when it continues
    the operation.  Another abort that comes meanwhile returns only once they are aborted (as when the first abort held
    the lock while it aborted them), unless it runs on an I/O thread of the asynchronous I/O controller, which the
    first abort can be waiting for: it then returns at once, and the first abort ends the abort of the inner
    operations.
*/
class ServerInnerAbortGate {
public:
    //! Ends the aborts of the inner operations that the caller took, whatever happens
    class End {
    public:
        //! @p lock is the server operation's lock, not held by the caller
        DLLLOCAL End(ServerInnerAbortGate& gate, QoreThreadLock& lock) : gate(gate), lock(lock) {
        }

        DLLLOCAL ~End() {
            AutoLocker al(lock);
            gate.running = false;
            gate.cond.broadcast();
        }

    private:
        ServerInnerAbortGate& gate;
        QoreThreadLock& lock;
    };

    //! Records that the caller took the inner operations to abort them; must be called with the operation's lock held
    DLLLOCAL void startLocked() {
        assert(!running);
        running = true;
    }

    //! Returns true while another caller aborts the inner operations; must be called with the operation's lock held
    DLLLOCAL bool runningLocked() const {
        return running;
    }

    //! Waits until the inner operations that another caller took are aborted, unless the current thread is an I/O
    //! thread of the asynchronous I/O controller; must be called without @p lock, the operation's lock
    /** @param lock the server operation's lock
        @param self the server operation (for the \c "server-abort-wait" debug hold point)
    */
    DLLLOCAL void wait(QoreThreadLock& lock, const void* self);

private:
    QoreCondition cond;
    //! true while a caller aborts the inner operations that it took
    bool running = false;
};

//! Reports the refusal of a nested step to the caller of the outer step (qore_socket_poll_op_continue()), for a wrapper
//! that makes the nested step with a refusal report of its own; \a terminal tells whether the refusal is terminal (the
//! operation ended) or another caller runs the step (qore#8311)
DLLLOCAL void qore_socket_poll_step_report_rejected(bool terminal);

//! the outcome of a request for an abort (requestAbort() of a socket poll operation; qore#8311)
enum : int {
    //! the caller makes the abort now
    QORE_POLL_ABORT_NOW = 0,
    //! a step runs: its end makes the abort
    QORE_POLL_ABORT_DEFERRED = 1,
    //! an abort is pending or runs already: the request is merged with it
    QORE_POLL_ABORT_COALESCED = 2,
};

//! Returns the caller-supplied inner operation of a DelegatingPollOperation that is a native operation, or nullptr
DLLLOCAL SocketPollOperationBase* qore_delegating_poll_op_inner_base(SocketPollOperationBase* op);

//! Returns the operation whose getOutput() creates a new object for the code that collects the output of @p op, or
//! nullptr (qore#9565)
/** Only an accept operation (SocketAcceptPollOperation) creates its output, the Socket of the accepted connection, when
    its getOutput() is called, and runs no %Qore code doing so; a chain of DelegatingPollOperation objects whose inner
    operations are all native is followed to it, as each one's getOutput() calls its inner operation's natively.
    SocketPollOperationBase::getOutput() and DelegatingPollOperation::getOutput() call the getOutput() of the returned
    operation in a creation scope for their caller.

    Each level is decided by its exact type (a vtable load and a type_info comparison; both classes are final), so
    that the call that most operations make returns after one comparison, and no member is added to the public
    SocketPollOperationBase, whose layout is part of the module API (design/module-api-version.md)
*/
DLLLOCAL SocketPollOperationBase* qore_poll_output_creator_for_caller(SocketPollOperationBase* op);

//! Returns the caller-supplied operation of the delegate step (PollPipeline::addDelegate()) that a PollPipeline runs,
//! or nullptr
DLLLOCAL SocketPollOperationBase* qore_poll_pipeline_delegate_op(SocketPollOperationBase* op);

#ifdef DEBUG
//! the points where a test holds a step of a socket poll operation (qore#8298)
enum class QoreDbgPollStepHoldPoint : int {
    //! qore_socket_poll_op_continue() admitted the step (step_active is set) and is about to call the operation
    Admitted = 0,
    //! the asynchronous I/O controller's step of the operation returned (or was refused), before its result is used
    ControllerStepped = 1,
    //! an admitted step has passed the check of its terminal state and is about to call the operation
    Checked = 2,
    //! a step has ended and is about to make the abort that waited for it
    AbortDeferred = 3,
    //! a step of a PollPipeline has been made, and the methods of the pipeline still give the state before it
    PipelineStepped = 4,
};

//! holds the thread at @p point if a test armed it for @p op (DEBUG builds only)
DLLLOCAL void qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint point, const SocketPollOperationBase* op);
//! arms the hold at @p point (a QoreDbgPollStepHoldPoint) for @p op (DEBUG builds only)
DLLLOCAL void qore_dbg_poll_step_arm(int point, const SocketPollOperationBase* op);
//! waits until a step is held at @p point; returns false on a timeout (DEBUG builds only)
DLLLOCAL bool qore_dbg_poll_step_wait_held(int point, int timeout_ms);
//! releases the step held at @p point and disarms it (DEBUG builds only)
DLLLOCAL void qore_dbg_poll_step_release(int point);
#endif

//! Ends a socket poll operation with an error without using its socket's descriptor (qore#8298)
/** Releases its claim on its socket and marks it ended, so that it is not continued again: the asynchronous I/O
    controller calls it for an operation whose wait's descriptor was closed or replaced
*/
DLLLOCAL void qore_socket_poll_op_end_with_error(SocketPollOperationBase* op);

//! Ends the operation of an HTTP/2 server connection, and the Queues of its streams; returns false for another one
DLLLOCAL bool qore_http2_server_poll_op_end_with_error(SocketPollOperationBase* op);

//! Ends the operation of an HTTP/3 listener, and the Queues of its streams; returns false for another one
DLLLOCAL bool qore_http3_server_poll_op_end_with_error(SocketPollOperationBase* op);

//! Sets the \c "sock" or \c "goal" of the object of a poll operation (qore#6839)
/** An operation of qore/SocketPollOperation.h keeps them with the operation (SocketPollOperationMembers); the other
    operations in the private:internal members of SocketPollOperationBase

    @param op_obj the object of the operation
    @param key \c "sock" or \c "goal"
    @param val the value; its reference is consumed
    @param xsink for Qore-language exceptions

    @return 0 = OK, -1 = exception raised
*/
DLLLOCAL int qore_poll_op_set_member(QoreObject* op_obj, const char* key, QoreValue val, ExceptionSink* xsink);

//! Sets the \c "sock" or \c "goal" of the object of a poll operation held by a ReferenceHolder (qore#6839)
template <typename T>
DLLLOCAL int qore_poll_op_set_member(ReferenceHolder<T>& op_obj, const char* key, QoreValue val,
        ExceptionSink* xsink) {
    return qore_poll_op_set_member(*op_obj, key, val, xsink);
}

//! Returns the referenced \c "sock" or \c "goal" of the object of a poll operation (qore#6839)
/** see qore_poll_op_set_member()
*/
DLLLOCAL QoreValue qore_poll_op_get_referenced_member(const QoreObject* op_obj, const char* key,
        ExceptionSink* xsink);

//! Releases the \c "sock" and \c "goal" that an operation keeps with it, when its object is deleted (qore#6839)
/** called by the destructor of SocketPollOperation, the class of the objects of these operations (the destructor of
    the virtual base class SocketPollOperationBase is not run for them)
*/
DLLLOCAL int qore_poll_op_release_members(QoreObject* self, SocketPollOperationBase* op, ExceptionSink* xsink);

//! Reports the socket that the operation of an object keeps with it to the scan for recursive references (qore#6839)
/** see design/dgc.md Pattern B
*/
DLLLOCAL bool qore_socket_poll_op_scan_members(AbstractPrivateData* priv_data, class RObject& obj,
        class RSetHelper& rsh);

//! Called by the destructor of the Qore object of a poll operation without a C++ poll operation (one implemented in
//! %Qore): a submitted operation is canceled (qore#6531)
/** Does not wait for the I/O threads and runs no Qore code; nothing is done for an operation that was not submitted
*/
DLLLOCAL void qore_poll_op_qore_object_deleted(const QoreObject* obj);

//! Releases a reference to a C++ poll operation; the last one is released by a callback worker
/** The release of the last reference runs the operation's cleanup(), which completes requests and releases objects,
    and so can run user code; a thread that holds a temporary reference in a method of the operation's connection
    (under its method guard, or a lock of the caller) or in a scan of the garbage collector must not run it.

    @param op the operation; the reference is released
*/
DLLLOCAL void qore_socket_poll_op_deref_off_thread(SocketPollOperationBase* op);

//! Holds a temporary reference to a C++ poll operation whose release must not run the operation's cleanup()
/** See qore_socket_poll_op_deref_off_thread()
*/
template <class T>
class QorePollOpOffThreadRef {
public:
    DLLLOCAL QorePollOpOffThreadRef() = default;

    //! Takes over the given reference
    DLLLOCAL explicit QorePollOpOffThreadRef(T* op) : op(op) {
    }

    DLLLOCAL ~QorePollOpOffThreadRef() {
        if (op) {
            qore_socket_poll_op_deref_off_thread(op);
        }
    }

    //! Takes over the given reference; the holder must be empty
    DLLLOCAL QorePollOpOffThreadRef& operator=(T* new_op) {
        assert(!op);
        op = new_op;
        return *this;
    }

    DLLLOCAL T* operator->() const {
        return op;
    }

    DLLLOCAL T* operator*() const {
        return op;
    }

    DLLLOCAL explicit operator bool() const {
        return op != nullptr;
    }

    DLLLOCAL QorePollOpOffThreadRef(const QorePollOpOffThreadRef&) = delete;
    DLLLOCAL QorePollOpOffThreadRef& operator=(const QorePollOpOffThreadRef&) = delete;

private:
    T* op = nullptr;
};

#endif // _QORE_CLASS_SOCKETPOLLOPERATIONBASE_H
