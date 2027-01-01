/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_HttpKeepAlivePollOperationBase.h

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

#ifndef _QORE_CLASS_HTTPKEEPALIVEPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTPKEEPALIVEPOLLOPERATIONBASE_H

#include <qore/Qore.h>
#include "qore/SocketPollOperationBase.h"
#include "qore/SocketPollOperation.h"
#include "qore/QoreSocketObject.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QorePollOutput.h"

#include <atomic>

//! Default header read timeout: 5 seconds in microseconds (slow-loris protection)
constexpr int64_t DEFAULT_HEADER_READ_TIMEOUT_US = 5000000LL;

//! C++ private data for HttpKeepAlivePollOperationBase
/** Combined idle + header read poll operation for HTTP keep-alive connections.

    This operation has two phases:
    1. **Idle phase**: Monitors for incoming data (like HttpIdlePollOperation) —
       checks timeout, socket liveness, data availability. Returns POLLIN with
       poll_timeout_ms for the idle deadline.
    2. **Header phase**: Delegates to SocketReadHttpHeaderPollOperation (C++ inner op).
       Has its own timeout for slow-loris protection.

    When data arrives during idle, transitions to header reading inline
    (no return to controller).

    @since %Qore 3.0
*/
class HttpKeepAlivePollOperationPriv final : public SocketPollOperationBase, public QorePollOperationValues {
public:
    //! Operation phases
    enum class Phase {
        IDLE,           //!< Waiting for data or timeout
        HEADER          //!< Reading HTTP headers
    };

    //! Operation states
    enum class State {
        IDLE,               //!< Waiting for data or timeout (idle phase)
        HEADER_READING,     //!< Reading HTTP headers (header phase)
        HEADER_COMPLETE,    //!< Headers successfully read
        CLOSED,             //!< Socket was closed by peer or aborted
        TIMEOUT             //!< Timeout expired (idle or header)
    };

    //! Creates the keep-alive poll operation
    /** @param self the QoreObject wrapping this private data
        @param sock the socket to monitor (will be ref'd)
        @param ttl_ms keep-alive timeout in milliseconds
    */
    DLLLOCAL HttpKeepAlivePollOperationPriv(QoreObject* self, QoreSocketObject* sock, int64_t ttl_ms);

    DLLLOCAL ~HttpKeepAlivePollOperationPriv();

    //! Returns true when the operation is complete
    DLLLOCAL bool goalReached() const override;

    //! Continues the poll operation — dispatches on phase (idle vs header)
    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Aborts the operation by setting state to CLOSED
    DLLLOCAL void abort(ExceptionSink* xsink) override;

    //! Returns header output if available, else state hash
    DLLLOCAL QoreValue getOutput() const override;

    //! Returns true if the operation timed out (idle or header)
    DLLLOCAL bool timedOut() const {
        return op_state == State::TIMEOUT;
    }

    //! Returns true if headers were successfully read
    DLLLOCAL bool headersReady() const {
        return op_state == State::HEADER_COMPLETE;
    }

    //! Returns true if the connection was closed
    DLLLOCAL bool wasClosed() const {
        return op_state == State::CLOSED;
    }

    //! Returns true if the socket should be auto-closed on completion
    /** Terminal states (CLOSED, TIMEOUT) mean the connection is dead.
        HEADER_COMPLETE means the socket will be reused for request handling.
    */
    DLLLOCAL bool needsCloseOnComplete() const override {
        return op_state == State::CLOSED || op_state == State::TIMEOUT;
    }

    //! Returns the current phase as a string
    DLLLOCAL const char* getPhase() const {
        switch (phase) {
            case Phase::IDLE:   return "idle";
            case Phase::HEADER: return "header";
            default:            return "unknown";
        }
    }

    //! Resets all state for another idle cycle (persistent registration)
    DLLLOCAL void resetForIdle();

    //! Releases internal references
    DLLLOCAL void cleanup(ExceptionSink* xsink);

    //! Releases the operation's state (cleanup()) with its last reference
    /** An async I/O controller that holds the operation can still continue it after the destructor of its object
        (issue #6464)
    */
    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            cleanup(xsink);
            delete this;
        }
    }

    //! Releases the operation's state (cleanup()) with its last reference, without a caller's exception sink
    DLLLOCAL void deref() override {
        if (ROdereference()) {
            ExceptionSink xsink;
            cleanup(&xsink);
            delete this;
        }
    }

    //! gives the values of the operation (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Changes the state from @a from to @a to unless it changed meanwhile; returns false if it did
    /** abort() runs on any thread (the Qore-level abort() method, or a worker dispatched by the I/O controller for a
        timeout) and sets State::CLOSED; the I/O thread checks the state and the socket, then sets the next state.
        A compare-exchange from the state that the I/O thread found keeps an abort() made between the check and the
        store: the operation would otherwise read a request header (or report one) after it was aborted.

        @param from the state that the I/O thread found
        @param to the next state
        @param site where the state is set, for the debug hook (see PollStateCloseHook)
    */
    DLLLOCAL bool transitionState(State from, State to, const char* site);

    QoreSocketObject* sock_obj;                     //!< ref'd socket
    SocketReadHttpHeaderPollOperation* header_op;    //!< ref'd inner op for header phase

    //! Protects the @ref header_op pointer
    /** The I/O thread creates the operation and reads it without the lock; resetForIdle() (the owner's thread) and
        cleanup() release it; abort() runs on any thread (the Qore-level abort() method, or a timeout's worker abort)
        and takes a reference under the lock.  So the pointer is written with the lock held and nulled before its
        reference is released (see releaseHeaderOp()).
    */
    mutable QoreThreadLock op_lock;

    //! Nulls @ref header_op with @ref op_lock held, then releases it
    DLLLOCAL void releaseHeaderOp(ExceptionSink* xsink);
    //! ref'd result from header read; set with setHeaderOutput(), as getOutput() can be called in any thread
    QoreHashNode* header_output;

    //! Sets @ref header_output, whose reference is taken over; the old one is released without the lock
    DLLLOCAL void setHeaderOutput(QoreHashNode* output);
    Phase phase;
    //! the state; atomic: abort() sets it from any thread (see transitionState())
    std::atomic<State> op_state;
    int64_t deadline_us;                            //!< deadline of the idle phase (monotonic, nowUs())
    int64_t header_deadline_us;                     //!< deadline of the header phase (monotonic, nowUs())
    int64_t ttl_us;                                 //!< keep-alive timeout duration in microseconds
    bool registered_pollin = false;                  //!< True after first POLLIN registration

    //! Idle phase polling — register POLLIN on first call, transition to header on subsequent
    DLLLOCAL QoreHashNode* continueIdlePoll(ExceptionSink* xsink);

    //! Returns POLLIN poll_info with idle deadline timeout
    DLLLOCAL QoreHashNode* getIdlePollInfo(ExceptionSink* xsink);

    //! Transitions from idle to header reading phase
    DLLLOCAL QoreHashNode* transitionToHeaderPhase(ExceptionSink* xsink);

    //! Header phase polling — delegates to inner SocketReadHttpHeaderPollOperation
    DLLLOCAL QoreHashNode* continueHeaderPoll(ExceptionSink* xsink);

    //! Returns the monotonic clock in microseconds: the deadlines are intervals, which a step of the system clock
    //! must not end or stop (#6150)
    DLLLOCAL static int64_t nowUs() {
        return q_get_monotonic_us();
    }
};

DLLLOCAL QoreClass* initHttpKeepAlivePollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTPKEEPALIVEPOLLOPERATIONBASE_H
