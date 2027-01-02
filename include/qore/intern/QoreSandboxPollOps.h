/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxPollOps.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORESANDBOXPOLLOPS_H
#define _QORE_INTERN_QORESANDBOXPOLLOPS_H

#include <qore/PollPipeline.h>
#include <qore/QoreSandboxManager.h>

#include <memory>
#include <utility>

struct QoreNetworkLeaseState;
class QorePollPipelineState;

/** The non-virtual DLLLOCAL member functions of PollPipelinePriv, QoreSandboxManager and QoreNetworkSecurityManager were declared in the public headers although no module can call them (they are
    not exported); they are members of the classes below, in the implementation of the library.  Each class is a friend
    of the class it serves; call an operation through a temporary object:

    @code
    qore_sandbox_manager_ops(mgr).releaseThreadSlot();
    @endcode

    A function that stays out of line is a static fooImpl(Cls* b, ...) with an inline wrapper, so that the temporary is
    optimized away and the call costs what the member function cost (a temporary whose address a call takes makes GCC
    add a stack-protector canary to the caller).
*/

//! The library-internal operations of PollPipelinePriv (qore#4380)
class qore_poll_pipeline_ops {
public:
    //! the object
    PollPipelinePriv* b;

    DLLLOCAL explicit qore_poll_pipeline_ops(PollPipelinePriv* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_poll_pipeline_ops(H& holder) : qore_poll_pipeline_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_poll_pipeline_ops(const PollPipelinePriv* n_b) : b(const_cast<PollPipelinePriv*>(n_b)) {
    }

    DLLLOCAL explicit qore_poll_pipeline_ops(PollPipelinePriv& r) : b(&r) {
    }

    DLLLOCAL explicit qore_poll_pipeline_ops(const PollPipelinePriv& r) : b(const_cast<PollPipelinePriv*>(&r)) {
    }

    //! returns true if @p op is the operation of a delegate step (addDelegate()), which is the caller's (qore#8311)
    DLLLOCAL static bool isDelegateOpImpl(const PollPipelinePriv* b, const SocketPollOperationBase* op);
    DLLLOCAL bool isDelegateOp(const SocketPollOperationBase* op) const {
        return isDelegateOpImpl(b, op);
    }

    //! returns the caller's operation of the delegate step that runs, or nullptr (qore#8311)
    DLLLOCAL static SocketPollOperationBase* currentDelegateOpImpl(PollPipelinePriv* b);

    //! Build result hash from context
    DLLLOCAL static QoreHashNode* buildResultHashImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* buildResultHash(ExceptionSink* xsink) {
        return buildResultHashImpl(b, xsink);
    }

    //! the same of the given values
    DLLLOCAL static QoreHashNode* buildResultHash(int status_code, const QoreHashNode* headers, const BinaryNode* body,
        const QoreValue& last_output, const QoreHashNode* extra, ExceptionSink* xsink);

    //! returns true if the state of the pipeline is that of @p s
    DLLLOCAL static bool isStateImpl(const PollPipelinePriv* b, const QorePollPipelineState& s);
    //! stores the state of the pipeline in @p s, which has no values, with references to the values
    DLLLOCAL static void getStateImpl(const PollPipelinePriv* b, QorePollPipelineState& s);
    //! returns the state string
    DLLLOCAL static const char* getStateStringImpl(const PollPipelinePriv* b);
    //! publishes the state for the methods that other threads call; see QoreSyncPollPipeline::publish()
    DLLLOCAL static void publishImpl(PollPipelinePriv* b);
    DLLLOCAL void publish() {
        publishImpl(b);
    }

    //! called before the "extra" hash of the context is changed: it is copied if anything else references it
    DLLLOCAL static void prepareExtraImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL void prepareExtra(ExceptionSink* xsink) {
        prepareExtraImpl(b, xsink);
    }

    //! returns the Queue with the given ID or nullptr
    DLLLOCAL static Queue* findQueueImpl(const PollPipelinePriv* b, int64 id);

    //! sets the result action, whose reference is taken over, and returns the one that was set
    DLLLOCAL static AbstractAsyncAction* swapResultActionImpl(PollPipelinePriv* b, AbstractAsyncAction* action);

    //! Create the inner poll operation for a step
    DLLLOCAL static SocketPollOperationBase* createInnerOpImpl(PollPipelinePriv* b, const PollPipelinePriv::Step& step, ExceptionSink* xsink);
    DLLLOCAL SocketPollOperationBase* createInnerOp(const PollPipelinePriv::Step& step, ExceptionSink* xsink) {
        return createInnerOpImpl(b, step, xsink);
    }

    //! Arms a CRLF-delimited line read as the current inner op (RECV_IMAP_RESPONSE)
    /** @return 0 on success, -1 on error (an exception has been raised)
    */
    DLLLOCAL static int armImapLineReadImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL int armImapLineRead(ExceptionSink* xsink) {
        return armImapLineReadImpl(b, xsink);
    }

    //! Arms a fixed-size literal read as the current inner op (RECV_IMAP_RESPONSE)
    /** @return 0 on success, -1 on error (an exception has been raised)
    */
    DLLLOCAL static int armImapLiteralReadImpl(PollPipelinePriv* b, size_t count, ExceptionSink* xsink);
    DLLLOCAL int armImapLiteralRead(size_t count, ExceptionSink* xsink) {
        return armImapLiteralReadImpl(b, count, xsink);
    }

    //! Handles completion of an inner op for a RECV_IMAP_RESPONSE step
    /** Appends the chunk just read to ctx.imap_accum, then either arms the next inner
        read (line or literal) or completes the step.

        @return 1 if the step is complete and execution should advance, 0 if a new inner
        op was armed and the continuePoll loop should iterate, -1 on error (an exception
        has been raised)
    */
    DLLLOCAL static int handleImapResponseImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL int handleImapResponse(ExceptionSink* xsink) {
        return handleImapResponseImpl(b, xsink);
    }

    //! Deliver result via action
    DLLLOCAL static void deliverResultImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL void deliverResult(ExceptionSink* xsink) {
        deliverResultImpl(b, xsink);
    }

    //! Extract output from current_op into context
    /** @return true if the operation has an output that is not an empty string or binary value
    */
    DLLLOCAL static bool extractOutputImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL bool extractOutput(ExceptionSink* xsink) {
        return extractOutputImpl(b, xsink);
    }

    //! returns true if @p idx is the index of a step; raises POLL-PIPELINE-ERROR if not
    DLLLOCAL static bool checkStepImpl(const PollPipelinePriv* b, int64 idx, ExceptionSink* xsink);
    DLLLOCAL bool checkStep(int64 idx, ExceptionSink* xsink) const {
        return checkStepImpl(b, idx, xsink);
    }

    //! returns true if @p id is the ID of a Queue of the pipeline; raises PIPELINE-QUEUE-ERROR if not
    DLLLOCAL static bool checkQueueImpl(const PollPipelinePriv* b, int64 id, ExceptionSink* xsink);
    DLLLOCAL bool checkQueue(int64 id, ExceptionSink* xsink) const {
        return checkQueueImpl(b, id, xsink);
    }

    //! ends the pipeline with a POLL-PIPELINE-ERROR exception with the given description
    DLLLOCAL static void endWithErrorImpl(PollPipelinePriv* b, const char* desc, ExceptionSink* xsink);
    DLLLOCAL void endWithError(const char* desc, ExceptionSink* xsink) {
        endWithErrorImpl(b, desc, xsink);
    }

    //! Release current inner operation
    DLLLOCAL static void releaseCurrentOpImpl(PollPipelinePriv* b, ExceptionSink* xsink);
    DLLLOCAL void releaseCurrentOp(ExceptionSink* xsink) {
        releaseCurrentOpImpl(b, xsink);
    }

    //! Set error state
    DLLLOCAL static void setErrorImpl(PollPipelinePriv* b, const char* err, const char* desc, ExceptionSink* xsink);
    DLLLOCAL void setError(const char* err, const char* desc, ExceptionSink* xsink) {
        setErrorImpl(b, err, desc, xsink);
    }

};

//! The library-internal operations of QoreSandboxManager (qore#4380)
class qore_sandbox_manager_ops {
public:
    //! the object
    QoreSandboxManager* b;

    DLLLOCAL explicit qore_sandbox_manager_ops(QoreSandboxManager* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_sandbox_manager_ops(H& holder) : qore_sandbox_manager_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_sandbox_manager_ops(const QoreSandboxManager* n_b) : b(const_cast<QoreSandboxManager*>(n_b)) {
    }

    DLLLOCAL explicit qore_sandbox_manager_ops(QoreSandboxManager& r) : b(&r) {
    }

    DLLLOCAL explicit qore_sandbox_manager_ops(const QoreSandboxManager& r) : b(const_cast<QoreSandboxManager*>(&r)) {
    }

    //! Notes that the current thread has found the interrupt that is requested
    /** The time of the host's code that sandboxed code called starts with it, once for each interrupt and
        thread, whatever Programs the thread enters and leaves meanwhile

        @param known set to true if the thread had found it before (for a composition: that of any member)
        @param added set to true if the thread had not found it before (for a composition: that of any member)

        @return the monotonic time in microseconds at which the time of the code of the host ends, or INT64_MAX if no
        interrupt is requested any more
    */
    DLLLOCAL static int64 noteInterruptFoundImpl(const QoreSandboxManager* b, bool& known, bool& added);
    DLLLOCAL int64 noteInterruptFound(bool& known, bool& added) {
        return noteInterruptFoundImpl(b, known, added);
    }

    //! Returns true if the current thread has found the interrupt that is requested, or started after it
    DLLLOCAL static bool isInterruptFoundImpl(const QoreSandboxManager* b);
    DLLLOCAL bool isInterruptFound() {
        return isInterruptFoundImpl(b);
    }

    //! Starts the rest of the current thread in an interrupted sandbox: the interrupt has been reported to its code
    /** See "Calls after an exceeded limit" in design/sandbox-resource-limits.md.  A thread that started after
        the interrupt was requested has nothing to clean up and gets no calls
    */
    DLLLOCAL static void startInterruptRestImpl(const QoreSandboxManager* b);
    DLLLOCAL void startInterruptRest() {
        startInterruptRestImpl(b);
    }

    //! Returns true if the interrupt that is requested has been reported to the code of the current thread
    DLLLOCAL static bool isInterruptReportedImpl(const QoreSandboxManager* b);
    DLLLOCAL bool isInterruptReported() {
        return isInterruptReportedImpl(b);
    }

    //! Returns the monotonic time in microseconds at which the rest of the current thread ends
    /** @return INT64_MAX if the rest has not started
    */
    DLLLOCAL static int64 getInterruptRestDeadlineImpl(const QoreSandboxManager* b);
    DLLLOCAL int64 getInterruptRestDeadline() {
        return getInterruptRestDeadlineImpl(b);
    }

    //! Takes a call of user code from the rest of the current thread; returns false if nothing is left of it
    /** The rest ends with the interrupt (clearInterrupt())
    */
    DLLLOCAL static bool takeInterruptRestCallImpl(const QoreSandboxManager* b);
    DLLLOCAL bool takeInterruptRestCall() {
        return takeInterruptRestCallImpl(b);
    }

    //! Raises the interrupt if it is requested; returns true if it was raised
    DLLLOCAL static bool raiseInterruptImpl(const QoreSandboxManager* b, ExceptionSink* xsink, const char* operation);
    DLLLOCAL bool raiseInterrupt(ExceptionSink* xsink, const char* operation) {
        return raiseInterruptImpl(b, xsink, operation);
    }

    //! Calls \a f with the rest of the current thread for the requested interrupt, or nullptr if it has none
    /** The rest exists only during the call: another thread can clear the interrupt afterwards.  For a composition,
        \a f is called for each member with an interrupt requested until it returns false

        @return true if each call of \a f returned true

        @param create create the rest if the thread has none and the interrupt is requested
    */
    template <typename F>
    DLLLOCAL static bool withInterruptRest(const QoreSandboxManager* b, bool create, F f);

    //! Counts a new thread governed by this sandbox; raises THREAD-CREATION-FAILURE at the thread limit unless
    //! \a limit_reached is given
    /** @param xsink exception sink
        @param limit_reached if non-null, set to true without raising when the sandbox thread limit is reached
        @return 0 if the thread is counted, -1 if the limit has been reached or another error occurred
    */
    DLLLOCAL static int acquireThreadSlotImpl(QoreSandboxManager* b, ExceptionSink* xsink,
        bool* limit_reached = nullptr);
    DLLLOCAL int acquireThreadSlot(ExceptionSink* xsink, bool* limit_reached = nullptr) {
        return acquireThreadSlotImpl(b, xsink, limit_reached);
    }

    //! Counts an OS thread that this sandbox starts until it is joined; waits while the limit is reached by threads
    //! that have ended but are not joined yet (qore#9437)
    /** Called after acquireThreadSlot(), so the threads that the limit counts here are either running threads that
        hold a slot, fewer than the limit, or threads that have ended and will be joined.  The wait ends when one is
        joined, or when the calling thread is cancelled or interrupted.

        @return 0 if the thread is counted, -1 if the wait was interrupted (an exception is raised)
    */
    DLLLOCAL static int chargeOsThreadImpl(QoreSandboxManager* b, ExceptionSink* xsink);
    DLLLOCAL int chargeOsThread(ExceptionSink* xsink) {
        return chargeOsThreadImpl(b, xsink);
    }

    //! Counts an OS thread like chargeOsThread() without waiting: false if the limit is reached by threads that have
    //! not been joined yet
    DLLLOCAL static bool tryChargeOsThreadImpl(QoreSandboxManager* b);
    //! The same with the lock of the OS thread counts held (lib/QoreSandboxManager.cpp)
    DLLLOCAL static bool tryChargeOsThreadLocked(QoreSandboxManager* b);
    DLLLOCAL bool tryChargeOsThread() {
        return tryChargeOsThreadImpl(b);
    }

    //! Returns true if an OS thread could be counted now; counts nothing
    DLLLOCAL static bool canChargeOsThreadImpl(QoreSandboxManager* b);
    //! The same with the lock of the OS thread counts held (lib/QoreSandboxManager.cpp)
    DLLLOCAL static bool canChargeOsThreadLocked(QoreSandboxManager* b);
    DLLLOCAL bool canChargeOsThread() {
        return canChargeOsThreadImpl(b);
    }

    //! Wakes the threads waiting in chargeOsThread(), which check the limit again (it was changed)
    DLLLOCAL static void wakeOsThreadWaitersImpl();

    //! Stops counting an OS thread counted with chargeOsThread(), once it was joined, and wakes the threads waiting
    //! in chargeOsThread() and the thread pools waiting for a slot
    DLLLOCAL static void releaseOsThreadImpl(QoreSandboxManager* b);
    DLLLOCAL void releaseOsThread() {
        releaseOsThreadImpl(b);
    }

    //! The number of OS threads counted against this sandbox that have not been joined yet (for the tests; a
    //! composition has no count of its own)
    DLLLOCAL static int getOsThreadCountImpl(QoreSandboxManager* b);
    DLLLOCAL int getOsThreadCount() {
        return getOsThreadCountImpl(b);
    }

#ifdef DEBUG
    //! Makes the allocation of the \a n-th entry of the OS thread counts that the next charges get (one for each
    //! member of a composition, counted from 1) fail with std::bad_alloc; 0 disarms it (for the tests)
    DLLLOCAL static void dbgFailOsThreadEntryImpl(int n);
#endif

    //! Waits until at least \a count starts wait in chargeOsThread() (for the tests); false on timeout
    DLLLOCAL static bool waitOsThreadWaitersImpl(int count, int64_t timeout_ms);
    //! Waits until at most \a max_count OS threads are counted against this sandbox or \a timeout_ms has passed (for
    //! the tests); returns the count
    DLLLOCAL static int waitOsThreadCountImpl(QoreSandboxManager* b, int max_count, int64_t timeout_ms);
    DLLLOCAL int waitOsThreadCount(int max_count, int64_t timeout_ms) {
        return waitOsThreadCountImpl(b, max_count, timeout_ms);
    }

    //! Counts a new thread like acquireThreadSlot() without waking the thread pools waiting for a slot
    /** For a ThreadPool taking a slot with its lock held.  A composition that cannot take a slot of every member
        releases the slots it took again; \a released is then set to true, and the caller must call
        notifyThreadSlotReleased() once it has released its lock.
    */
    DLLLOCAL static int acquireThreadSlotQuietImpl(QoreSandboxManager* b, ExceptionSink* xsink, bool& released,
        bool* limit_reached = nullptr);
    DLLLOCAL int acquireThreadSlotQuiet(ExceptionSink* xsink, bool& released, bool* limit_reached = nullptr) {
        return acquireThreadSlotQuietImpl(b, xsink, released, limit_reached);
    }

    //! Wakes the thread pools waiting for a slot of this manager or of a member of this composition
    /** Must not be called with the lock of a ThreadPool held

        @param except a pool not to wake: the pool that released slots itself, which retries only when another
        thread released one
    */
    DLLLOCAL static void notifyThreadSlotReleasedImpl(QoreSandboxManager* b, const AbstractPrivateData* except);
    DLLLOCAL void notifyThreadSlotReleased(const AbstractPrivateData* except = nullptr) {
        notifyThreadSlotReleasedImpl(b, except);
    }

    //! Stops counting a thread counted with acquireThreadSlot() and wakes the thread pools waiting for a slot
    /** Must not be called with the lock of a ThreadPool held; see releaseThreadSlotQuiet()
    */
    DLLLOCAL static void releaseThreadSlotImpl(QoreSandboxManager* b);
    DLLLOCAL void releaseThreadSlot() {
        releaseThreadSlotImpl(b);
    }

    //! Returns a unique monotonic ID for \a b (0 for nullptr), never reused after destruction (qore#8988)
    DLLLOCAL static uint64_t getIdImpl(const QoreSandboxManager* b);
    DLLLOCAL uint64_t getId() const {
        return getIdImpl(b);
    }

    //! Stops counting a thread counted with acquireThreadSlot() without waking the thread pools waiting for a slot
    /** For a ThreadPool releasing a slot with its lock held, which notifies the waiting pools once it has released
        its lock
    */
    DLLLOCAL static void releaseThreadSlotQuietImpl(QoreSandboxManager* b);
    DLLLOCAL void releaseThreadSlotQuiet() {
        releaseThreadSlotQuietImpl(b);
    }

};

//! The library-internal operations of QoreNetworkSecurityManager (qore#4380)
class qore_network_security_manager_ops {
public:
    //! the object
    QoreNetworkSecurityManager* b;

    DLLLOCAL explicit qore_network_security_manager_ops(QoreNetworkSecurityManager* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_network_security_manager_ops(H& holder) : qore_network_security_manager_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_network_security_manager_ops(const QoreNetworkSecurityManager* n_b) : b(const_cast<QoreNetworkSecurityManager*>(n_b)) {
    }

    DLLLOCAL explicit qore_network_security_manager_ops(QoreNetworkSecurityManager& r) : b(&r) {
    }

    DLLLOCAL explicit qore_network_security_manager_ops(const QoreNetworkSecurityManager& r) : b(const_cast<QoreNetworkSecurityManager*>(&r)) {
    }

    //! Returns true if a connection to the port with the protocol is allowed by the port rules
    /** True also when no port rule is set, which allows every port
    */
    DLLLOCAL static bool allowsPortImpl(QoreNetworkSecurityManager* b, int port, int proto);
    DLLLOCAL bool allowsPort(int port, int proto) {
        return allowsPortImpl(b, port, proto);
    }

    //! Adds the grant of a network fixture lease to the rules in one change (qore#8854)
    /** @return 0 for success, -1 if an exception was raised: the manager is a composition, which holds no rules of its
        own (its members decide each check)
    */
    DLLLOCAL static int addLeaseImpl(QoreNetworkSecurityManager* b, std::shared_ptr<const QoreNetworkLeaseState> state,
            ExceptionSink* xsink);
    DLLLOCAL int addLease(std::shared_ptr<const QoreNetworkLeaseState> state, ExceptionSink* xsink) {
        return addLeaseImpl(b, std::move(state), xsink);
    }

    //! Removes the grant of a lease from the rules in one change, if they hold it
    /** @throw std::bad_alloc if the copy of the rules cannot be allocated; the rules are then unchanged
    */
    DLLLOCAL static void removeLeaseImpl(QoreNetworkSecurityManager* b, const QoreNetworkLeaseState* state);
    DLLLOCAL void removeLease(const QoreNetworkLeaseState* state) {
        removeLeaseImpl(b, state);
    }

    //! Revokes every lease whose grant the rules hold and removes the grants, in one change
    /** @return the number of leases that this call revoked

        @throw std::bad_alloc if the copy of the rules cannot be allocated; the leases are revoked all the same
    */
    DLLLOCAL static int64 revokeLeasesImpl(QoreNetworkSecurityManager* b);
    DLLLOCAL int64 revokeLeases() {
        return revokeLeasesImpl(b);
    }

};

#endif // _QORE_INTERN_QORESANDBOXPOLLOPS_H
