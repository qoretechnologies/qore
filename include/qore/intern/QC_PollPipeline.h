/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_PollPipeline.h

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

#ifndef _QORE_CLASS_POLLPIPELINE_H

#define _QORE_CLASS_POLLPIPELINE_H

#include "qore/PollPipeline.h"
#include "qore/QoreThreadLock.h"

#include <vector>

//! What the methods of a PollPipeline that only read give: the state of the pipeline at a point of a step
/** The values are referenced and are not changed any more
*/
class QorePollPipelineState {
public:
    int status_code = 0;
    QoreHashNode* headers = nullptr;
    BinaryNode* body = nullptr;
    QoreValue last_output;
    QoreHashNode* extra = nullptr;
    //! the caller's operation of the delegate step that runs; not referenced, as the pipeline keeps it until its end
    SocketPollOperationBase* delegate_op = nullptr;
    //! the state string, which is static
    const char* state = "done";
    bool completed = false;
    bool closed = false;

    DLLLOCAL QorePollPipelineState() = default;
    DLLLOCAL QorePollPipelineState(const QorePollPipelineState&) = delete;
    DLLLOCAL QorePollPipelineState& operator=(const QorePollPipelineState&) = delete;
    DLLLOCAL QorePollPipelineState(QorePollPipelineState&& other) noexcept {
        swap(other);
    }

    DLLLOCAL ~QorePollPipelineState() {
        // the values are released with release(), except when a C++ exception ends the scope
        if (headers || body || extra || last_output.hasNode()) {
            ExceptionSink xsink;
            release(&xsink);
        }
    }

    DLLLOCAL void swap(QorePollPipelineState& other) noexcept;

    //! references the values
    DLLLOCAL void copyRefs(const QorePollPipelineState& other);

    //! releases the values, which can run the destructors of objects: never call it with a lock held
    DLLLOCAL void release(ExceptionSink* xsink);
};

//! The pipeline of a PollPipeline object, whose methods can be called in any thread while it is continued
/** One thread at a time makes a step (continuePoll()) or an abort: what these use is not locked.  A second caller of
    continuePoll() is refused, as for the socket poll operations, and an abort that is requested while a step runs is
    made by the thread of the step when the step ends.  The methods that change the steps are refused while a step
    runs.

    The methods that only read use @ref published, which the thread of the step replaces with the lock held: when the
    step ends, and before anything that another thread can wait for (the result action, an item pushed to a Queue, and
    the step of a delegate operation).  The answer that a WebSocket pipeline gives itself to a control frame is not one
    of these: it goes to the Queue that the pipeline sends from.  The lock is never held while a value is released or
    other code runs.

    The public class has no members for this: it is exported, and its layout does not change
    (design/module-api-version.md).
*/
class QoreSyncPollPipeline : public PollPipelinePriv {
    friend class QorePollPipelineBuildGuard;
public:
    DLLLOCAL QoreSyncPollPipeline(QoreObject* self, QoreSocketObject* sock) : PollPipelinePriv(self, sock) {
    }

    DLLLOCAL bool goalReached() const override;
    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;
    DLLLOCAL QoreValue getOutput() const override;
    DLLLOCAL int getAndClearItemsPushed() override;
    DLLLOCAL void setReadyEvents(int events) override;
    DLLLOCAL void deref(ExceptionSink* xsink) override;
    DLLLOCAL void deref() override;

    // the following hide the methods of the base class, which are not virtual

    DLLLOCAL QoreHashNode* getResult(ExceptionSink* xsink) const;
    DLLLOCAL bool isClosed() const;
    DLLLOCAL int getStepCount() const;
    DLLLOCAL QoreValue getQueueItem(int64 queue_id, ExceptionSink* xsink);
    DLLLOCAL QoreValue getQueueItemBlocking(int64 queue_id, int timeout_ms, ExceptionSink* xsink);
    DLLLOCAL void pushQueueItem(int64 queue_id, QoreValue item, ExceptionSink* xsink);
    DLLLOCAL bool queueHasItems(int64 queue_id) const;
    DLLLOCAL int getQueueSize(int64 queue_id) const;
    //! takes over the reference to the action
    DLLLOCAL void setResultAction(AbstractAsyncAction* action, ExceptionSink* xsink);

    //! publishes the current state; only called by the thread that makes a step or an abort
    DLLLOCAL void publish();

    //! returns the caller's operation of the delegate step that runs, or nullptr
    DLLLOCAL SocketPollOperationBase* currentDelegateOp() const;

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! protects the members below and the tables of the steps and Queues, which change only while no step runs
    mutable QoreThreadLock m;
    //! true while a thread makes a step or an abort
    bool stepping = false;
    //! true if an abort was requested while a step ran, which makes it when it ends
    bool abort_requested = false;
    //! true from the start of an abort: the pipeline is closed for all callers and is not continued any more
    bool aborted = false;
    //! the number of items that the last step pushed to Queues
    int items_pushed = 0;
    //! the events for the next step
    int next_ready_events = 0;
    //! what the methods that only read give
    QorePollPipelineState published;

    //! the states replaced in a step, released when it has ended; only used by the thread of the step
    std::vector<QorePollPipelineState> replaced;

    //! ends a step when it leaves scope
    class StepEnd;

    //! makes the abort; only called by the thread that holds @ref stepping
    DLLLOCAL void abortIntern(ExceptionSink* xsink);

    //! publishes the final state, makes an abort that waited for the step, and releases the states replaced
    /** @return true if an abort was made
    */
    DLLLOCAL bool endStep(ExceptionSink* xsink);

    //! returns the Queue, which the pipeline keeps until its end, or nullptr
    DLLLOCAL Queue* findQueue(int64 queue_id) const;
};

//! Holds the lock of a pipeline while its steps are changed; refused with an exception while a step runs
class QorePollPipelineBuildGuard {
public:
    DLLLOCAL QorePollPipelineBuildGuard(QoreSyncPollPipeline* p, ExceptionSink* xsink);
    DLLLOCAL ~QorePollPipelineBuildGuard();

    DLLLOCAL explicit operator bool() const {
        return p;
    }

    DLLLOCAL QorePollPipelineBuildGuard(const QorePollPipelineBuildGuard&) = delete;
    DLLLOCAL QorePollPipelineBuildGuard& operator=(const QorePollPipelineBuildGuard&) = delete;

private:
    QoreSyncPollPipeline* p;
};

DLLLOCAL QoreClass* initPollPipelineClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_POLLPIPELINE_H
