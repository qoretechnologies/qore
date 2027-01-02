/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    AsyncCompletionAction.h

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

#ifndef _QORE_INTERN_ASYNCCOMPLETIONACTION_H
#define _QORE_INTERN_ASYNCCOMPLETIONACTION_H

#include "qore/AsyncCompletionAction.h"

#include "qore/intern/QoreChannel.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif
#include "qore/intern/QoreEventNotifier.h"
#include "qore/intern/QoreFuture.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QorePollStepRelease.h"
#include "qore/intern/SseEventFramer.h"
#include "qore/intern/WebSocketStreamFrameState.h"
#include "qore/QoreLib.h"
#include "qore/QoreQueue.h"
#include "qore/QoreString.h"
#include "qore/ScopeGuard.h"

#include <atomic>
#include <memory>
#include "qore/intern/QoreConsumeHook.h"
#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/QoreIoClassesOps.h"
#include <mutex>

#ifdef DEBUG
//! the number of completion action locks that the calling thread holds (debug builds); see AsyncActionLocker
DLLLOCAL extern thread_local constinit int qore_dbg_async_action_locks_held;
#endif

//! Holds the lock of a completion action
/** A completion action releases the objects that can run user code (an EventNotifier object, whose class can be
    implemented in Qore) only after it has released its lock: the code can block on, or use, the action again.  In
    debug builds, the locks are counted for the calling thread, so that a test can check that no such lock is held
    when user code runs (\c dbg_async_action_locks_held()).
*/
class AsyncActionLocker {
public:
    DLLLOCAL AsyncActionLocker(std::mutex& m) : lg(m) {
#ifdef DEBUG
        ++qore_dbg_async_action_locks_held;
#endif
    }

#ifdef DEBUG
    DLLLOCAL ~AsyncActionLocker() {
        --qore_dbg_async_action_locks_held;
    }
#endif

    DLLLOCAL AsyncActionLocker(const AsyncActionLocker&) = delete;
    DLLLOCAL AsyncActionLocker& operator=(const AsyncActionLocker&) = delete;

private:
    std::lock_guard<std::mutex> lg;
};

//! The action of a request whose Promise object %Qore code gave (qore#9868)
/** Remembers the object, which the public class PromiseAction holds, for the registration checks
*/
class DLLLOCAL ObjectPromiseAction : public PromiseAction, public QoreAsyncActionValues {
public:
    //! The base class takes a reference to both, which it releases with the last reference to the action
    DLLLOCAL ObjectPromiseAction(QorePromise* promise, QoreObject* object) : PromiseAction(promise, object),
            promise(promise), object(object) {
        assert(object);
    }

    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

private:
    QorePromise* const promise;
    QoreObject* const object;
};

//! The action of createPromiseWithNotifierAction(): the promise is resolved, then the notifier is signaled (qore#9868)
class DLLLOCAL ObjectPromiseNotifierAction : public CompositeAction, public QoreAsyncActionValues {
public:
    //! Adds both actions, which it references; no other action is added
    DLLLOCAL ObjectPromiseNotifierAction(ObjectPromiseAction* promise_action, AbstractAsyncAction* notifier_action)
            : promise_action(promise_action) {
        add(promise_action);
        add(notifier_action);
    }

    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

private:
    //! held by the base class until the last reference to this action is released
    ObjectPromiseAction* const promise_action;
};

//! Pushes the result to a QoreChannel (non-blocking trySend for I/O thread)
/** Used for streaming responses (SSE, gRPC, WebSocket, A2A). The I/O thread
    pushes each chunk/frame/event via trySend(); the user reads via recv()
    on their own thread.

    If trySend() returns false (channel full — backpressure), the value is
    discarded and a warning is logged. The I/O thread must never block.

    @since %Qore 3.0
*/
class DLLLOCAL ChannelAction : public AbstractAsyncAction, public QoreAsyncActionValues {
public:
    //! Gives the values of the channel, of the queue of an installed frame state or parser, and the notifier's object
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    DLLLOCAL ChannelAction(QoreChannel* channel, QoreEventNotifier* notifier = nullptr,
            QoreObject* notifier_obj = nullptr) : channel(channel), notifier(notifier), notifier_obj(notifier_obj) {
        assert(channel);
        channel->ref();
        if (notifier) {
            notifier->ref();
        }
        if (notifier_obj) {
            notifier_obj->ref();
        }
    }

    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override {
        // reports data that the channel's consumer will not take to the consume hook after the lock is released
        QoreConsumeNotifier cn;
        AsyncActionLocker lg(mtx);
        // nothing is delivered after the end of the stream (complete() or executeError()) to an action whose stream
        // has a single dispatch owner: its consumer has read the end, so it would never read the value (qore#8527)
        assert(!completed || !dbg_nothing_after_end);
        if (sse_state) {
            // the events parsed from the data are taken from a Queue of their own, which reports the data of each
            // event as it is taken (see installSseState())
            sse_state->execute(output, xsink);
            return;
        }
        if (frame_state) {
            // After installFrameState(): body bytes flow into the frame
            // decoder instead of the channel.  Serialized with the install
            // via mtx, so no earlier dispatch can leak into the channel
            // after the install returns, and no later dispatch can be
            // ordered before the residual drain.
            // the messages decoded from the data are taken from a Queue of their own, which reports the data of
            // each message as it is taken (see installFrameState())
            feedHashBodyLocked(output, frame_state.get());
            output.discard(xsink);
            return;
        }
        if (qore_http_stream_value_body_size(output) > 0) {
            last_data_us.store(q_get_monotonic_us(), std::memory_order_relaxed);
        }
        if (!channel->trySend(output)) {
            // Backpressure: channel full — discard and log; the discarded data counts as consumed
            if (consume_hook) {
                cn.set(consume_hook, consume_hook->measure(output));
            }
            output.discard(xsink);
            printd(5, "ChannelAction::execute(): channel full, discarding value\n");
        } else {
            notify();
        }
    }

    //! Sets the hook that grants the flow-control credit of the data that the channel's consumer takes
    /** Installed by the client poll operation that registers the action for a stream (issue #5820); the channel
        reports the values its consumer takes, and those dropped with it.
    */
    DLLLOCAL void setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
        AsyncActionLocker lg(mtx);
        consume_hook = hook;
        channel->setConsumeHook(std::move(hook));
    }

    DLLLOCAL bool isStreaming() const override { return true; }

    //! Returns the per-stream send/recv phase state owned by the underlying channel
    DLLLOCAL HttpClientRequestPhaseState* getPhaseState() const {
        return channel ? channel->getPhaseState() : nullptr;
    }

    //! Returns the record of the data of the request, which the underlying channel has
    DLLLOCAL std::shared_ptr<HttpClientProgress> getHttpProgress() const {
        return channel ? channel->getHttpProgress() : nullptr;
    }

    //! Returns the per-stream exact-once recv-warning flag owned by the underlying channel
    DLLLOCAL std::atomic<bool>* getRecvWarningFlag() const {
        return channel ? channel->getRecvWarningFlag() : nullptr;
    }

#ifdef DEBUG
    //! Makes execute() assert that nothing is delivered after the end of the stream
    /** Called by a client poll operation whose streams have a single dispatch owner, which delivers a cancellation
        that races a delivery after it: the HTTP/3 client (qore#8220), and the HTTP/1.1 and HTTP/2 clients (a
        cancellation that races a delivery is handed to the delivering thread, qore#8552).  (qore#8527)
    */
    DLLLOCAL void dbgAssertNothingAfterEnd() {
        AsyncActionLocker lg(mtx);
        dbg_nothing_after_end = true;
    }
#endif

    DLLLOCAL void complete(ExceptionSink* xsink) override {
        AsyncActionLocker lg(mtx);
        if (completed) {
            return;
        }
        completed = true;
        if (sse_state) {
            sse_state->complete(xsink);
            return;
        }
        if (frame_state) {
            frame_state->pushCloseSentinel();
            return;
        }
        if (channel) {
            channel->close();
            notify();
        }
    }

    DLLLOCAL void executeError(const char* err, const char* desc,
            ExceptionSink* xsink) override {
        executeErrorIntern(err, desc, QoreValue(), xsink);
    }

    //! Reports the error with its argument, which is given under the \c "arg" key of the error hash (qore#7485)
    /** @param arg the exception argument; the action takes ownership of the reference
    */
    DLLLOCAL void executeErrorArg(const char* err, const char* desc, QoreValue arg,
            ExceptionSink* xsink) override {
        executeErrorIntern(err, desc, arg, xsink);
    }

private:
    //! Reports the error; takes ownership of the reference of \a arg
    DLLLOCAL void executeErrorIntern(const char* err, const char* desc, QoreValue arg, ExceptionSink* xsink) {
        // the argument is released on every path that does not give it away
        ValueHolder arg_holder(arg, xsink);
        AsyncActionLocker lg(mtx);
        if (completed) {
            return;
        }
        completed = true;
        if (sse_state) {
            if (arg_holder->isNothing()) {
                sse_state->executeError(err, desc, xsink);
            } else {
                sse_state->executeErrorArg(err, desc, arg_holder.release(), xsink);
            }
            return;
        }
        if (frame_state) {
            pushFrameStateErrorLocked(err, desc, arg_holder.release(), xsink);
            return;
        }
        // the error is kept for a parser installed after the stream has ended (installSseState(),
        // installFrameState()), which reports it instead of the end of the stream (issue #8101)
        error_err = err;
        error_desc = desc;
        errored = true;
        // Push error as a hash so the receiver can distinguish errors from data
        ReferenceHolder<QoreHashNode> err_hash(new QoreHashNode(autoTypeInfo), xsink);
        err_hash->setKeyValue("err", new QoreStringNode(err), xsink);
        err_hash->setKeyValue("desc", new QoreStringNode(desc), xsink);
        if (!arg_holder->isNothing()) {
            err_hash->setKeyValue("arg", arg_holder.release(), xsink);
        }
        QoreHashNode* h = err_hash.release();
        // the error and the close are one step: a receiver that gets the error finds the channel closed
        // (qore#8675)
        if (!channel->trySendAndClose(h)) {
            h->deref(xsink);
            printd(5, "ChannelAction::executeError(): channel full, discarding error\n");
        }
#ifdef DEBUG
        // right after the delivery and with the action's lock: a receiver that got the error checks the channel before
        // this thread is released from here, so that a close in a later step would not have happened yet
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::ChannelErrorDelivered, channel);
#endif
        notify();
    }

    //! Pushes an error hash and then the NOTHING sentinel to the frame state's queue; called with mtx held
    /** @param arg the exception argument, given under the \c "arg" key if any; the reference is taken
    */
    DLLLOCAL void pushFrameStateErrorLocked(const char* err, const char* desc, QoreValue arg, ExceptionSink* xsink) {
        ValueHolder arg_holder(arg, xsink);
        assert(frame_state);
        Queue* q = frame_state->getMsgQueue();
        if (!q) {
            return;
        }
        ReferenceHolder<QoreHashNode> err_hash(new QoreHashNode(autoTypeInfo), xsink);
        err_hash->setKeyValue("err", new QoreStringNode(err), xsink);
        err_hash->setKeyValue("desc", new QoreStringNode(desc), xsink);
        if (!arg_holder->isNothing()) {
            err_hash->setKeyValue("arg", arg_holder.release(), xsink);
        }
        q->pushAndTakeRef(err_hash.release());
        q->pushAndTakeRef(QoreValue());  // NOTHING sentinel
    }

public:
    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        // the references are taken under the lock and released after it, in the same order: releasing them can run
        // user code (the destructor of a user EventNotifier object, also the one of the SSE state), which can block
        // on, or use, the action again
        AbstractAsyncAction* old_sse_state;
        std::unique_ptr<WebSocketStreamFrameState> old_frame_state;
        QoreObject* old_notifier_obj;
        QoreEventNotifier* old_notifier;
        QoreChannel* old_channel;
        {
            AsyncActionLocker lg(mtx);
            old_sse_state = sse_state;
            sse_state = nullptr;
            old_frame_state = std::move(frame_state);
            old_notifier_obj = notifier_obj;
            notifier_obj = nullptr;
            old_notifier = notifier;
            notifier = nullptr;
            old_channel = channel;
            channel = nullptr;
        }
        if (old_sse_state) {
            old_sse_state->deref(xsink);
        }
        old_frame_state.reset();  // drops any installed msg_queue ref
        if (old_notifier_obj) {
            old_notifier_obj->deref(xsink);
        }
        if (old_notifier) {
            old_notifier->deref(xsink);
        }
        if (old_channel) {
            old_channel->deref(xsink);
        }
    }

    //! Records on the stream's frame state, if one is installed, that the application sends its close frame itself
    /** The frame state then sends no second close frame when it fails the connection later with an error (RFC 6455
        section 5.5.1: an endpoint sends one close frame); see WebSocketStreamFrameState::markCloseSent().
        Serialized with the frame state's other uses by the action's mutex.

        @return 0 if no frame state is installed, 1 if the close is recorded (the caller sends its close frame), 2 if
        the frame state sent a close frame before (the caller sends none)
    */
    DLLLOCAL int markFrameStateCloseSent() {
        AsyncActionLocker lg(mtx);
        if (!frame_state) {
            return 0;
        }
        return frame_state->markCloseSent() ? 1 : 2;
    }

    //! Installs a WebSocket frame-state decoder on this ChannelAction
    /** Feeds @a initial (body bytes the caller already took off the channel)
        into the frame state, then drains any items still buffered in the
        channel into it, then publishes the frame state.  All three steps are
        serialized against execute(), complete() and executeError() via a
        per-action mutex, so in-flight dispatches that were targeting the old
        channel path cannot leak bytes past the install.

        @a initial exists because the stream handle's readData() splits a
        coalesced headers+body event: it returns the response hash without the
        body so the extended-CONNECT handshake can validate the status code,
        and holds the body back for the next read.  Those bytes precede
        everything still buffered here, so they must be fed first.

        @param fs the frame state (ownership transferred); holds one
               msg_queue ref that is dropped in cleanup()/destructor
        @param initial optional already-consumed response item to feed first
        @param xsink exception sink
    */
    DLLLOCAL void installFrameState(std::unique_ptr<WebSocketStreamFrameState> fs,
            QoreValue initial, ExceptionSink* xsink) {
        AsyncActionLocker lg(mtx);
        if (sse_state) {
            initial.discard(xsink);
            xsink->raiseException("HTTPCLIENT-STATE-ERROR",
                "cannot install frame state after a parser (SSE or AWS event-stream) has been installed");
            return;
        }
        // the frame state reports the data from now on (issue #5820): with the messages made from it as they are
        // taken from the queue (or at once without a queue); the data still in the channel is reported with the
        // messages made from it, not when it is moved out of the channel below
        if (consume_hook && fs->setConsumeHook(consume_hook) && channel) {
            channel->setConsumeHook(nullptr);
        }
        if (initial.getType() != NT_NOTHING) {
            feedHashBodyLocked(initial, fs.get());
            initial.discard(xsink);
        }
        // Drain anything the I/O thread already pushed before this call.
        // feedHashBodyLocked() extracts body bytes and hands them to the
        // decoder; non-body hashes (headers-only, metadata) are discarded.
        if (channel) {
            while (true) {
                bool has_value = false;
                QoreValue item = channel->tryRecv(has_value);
                if (!has_value) {
                    break;
                }
                feedHashBodyLocked(item, fs.get());
                item.discard(xsink);
            }
        }
        frame_state = std::move(fs);
        // The stream can already have ended before the install (complete() ran
        // while the channel path was still active, so it closed the channel
        // instead of pushing the decoder's sentinel).  Deliver the sentinel
        // now, or the consumer waits for a close that never arrives; a stream
        // that failed gets its error first, as it would have after the swap
        // (issue #8101)
        if (errored) {
            pushFrameStateErrorLocked(error_err.c_str(), error_desc.c_str(), QoreValue(), xsink);
        } else if (completed) {
            frame_state->pushCloseSentinel();
        }
    }

    //! Installs an SSE parser on this ChannelAction
    /** Drains any response items already buffered in the channel and feeds
        their body bytes through the SSE parser before publishing the parser
        for subsequent I/O-thread dispatches.

        @param queue parsed SSE event queue
        @param notifier optional EventNotifier signaled after parsed events
        @param notifier_obj optional EventNotifier object to keep the fd valid
        @param initial optional already-consumed response item to feed first
        @param xsink exception sink
        @param aws_event_stream installs the decoder of the AWS binary event stream (EventStreamAction) instead of
        the SSE parser (qore#7247)
        @param max_event_size the maximum size of a server-sent event in bytes; <= 0 means
        SseAction::DefaultMaxEventSize; not used by the AWS decoder, whose protocol limits the frames
    */
    DLLLOCAL void installSseState(Queue* queue, QoreEventNotifier* notifier,
        QoreObject* notifier_obj, QoreValue initial, ExceptionSink* xsink, bool aws_event_stream = false,
        int64 max_event_size = 0);

    //! Installs a queue parser (SseAction or EventStreamAction): called with mtx held (installSseState())
    template <typename T>
    DLLLOCAL void installQueueStateIntern(T* new_action, QoreValue initial, ExceptionSink* xsink);

    //! Marks this action as eligible for delayed installSseState() after
    //! end_stream — callers must opt in to retention because every retained
    //! ChannelAction stays alive for the lifetime of the connection until
    //! installSseState() / cancelStream() / cleanup() releases it.
    DLLLOCAL void setSseInstallEligible() {
        sse_install_eligible = true;
    }

    //! @return true if this action should be retained after end_stream so
    //! that a later installSseState() call can drain buffered body bytes
    DLLLOCAL bool isSseInstallEligible() const {
        return sse_install_eligible;
    }

    //! Returns the monotonic timestamp (microseconds) of the last data received on this stream, or 0 if none
    DLLLOCAL int64_t getLastDataUs() const;

    //! Marks this action as delivering a byte stream: the data of a chunked HTTP/1.1 body is delivered as it is
    //! received instead of one chunk at a time; must be called before the action is submitted
    DLLLOCAL void setByteStream() {
        byte_stream = true;
    }

    //! @return true if the data of a chunked HTTP/1.1 body is delivered as it is received
    DLLLOCAL bool isByteStream() const {
        return byte_stream;
    }

private:
    mutable std::mutex mtx;
    QoreChannel* channel;
    std::unique_ptr<WebSocketStreamFrameState> frame_state;
    AbstractAsyncAction* sse_state = nullptr;
    QoreEventNotifier* notifier = nullptr;
    QoreObject* notifier_obj = nullptr;
    //! grants the flow-control credit of the data delivered through the channel; see setConsumeHook()
    std::shared_ptr<QoreConsumeHook> consume_hook;
    //! monotonic timestamp (microseconds) of the last non-empty body data received directly on this channel
    std::atomic<int64_t> last_data_us{0};
    bool completed = false;
#ifdef DEBUG
    //! true if execute() asserts that nothing is delivered after the end of the stream; see dbgAssertNothingAfterEnd()
    bool dbg_nothing_after_end = false;
#endif
    //! true if the stream failed before a parser was installed; its error is kept in error_err and error_desc
    bool errored = false;
    //! the error code and description of a stream that failed before a parser was installed (see errored)
    std::string error_err, error_desc;
    bool sse_install_eligible = false;
    bool byte_stream = false;

    DLLLOCAL void notify() {
        if (notifier) {
            notifier->notify();
        }
    }

    //! Extracts the \c body binary from a response hash and feeds it into
    //! the decoder; called with \c mtx held.
    DLLLOCAL static void feedHashBodyLocked(QoreValue v,
            WebSocketStreamFrameState* fs) {
        if (!fs || v.getType() != NT_HASH) {
            return;
        }
        QoreValue body_val = v.get<const QoreHashNode>()->getKeyValue("body");
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* data = body_val.get<const BinaryNode>();
            if (data && data->size() > 0) {
                fs->feedData(data->getPtr(), data->size());
            }
        }
    }
};

//! Notifies an EventNotifier (signal only, no data)
/** Used for ping operations and poll-based integrations where the caller
    just needs to know the operation completed, not the result data.

    @since %Qore 3.0
*/
class EventNotifierAction : public AbstractAsyncAction {
public:
    DLLLOCAL EventNotifierAction(QoreEventNotifier* notifier) : notifier(notifier) {
        assert(notifier);
        notifier->ref();
    }

    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override {
        output.discard(xsink);  // signal only — discard data
        notifier->notify();
    }

    DLLLOCAL void executeError(const char* err, const char* desc,
            ExceptionSink* xsink) override {
        notifier->notify();  // notify even on error
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        if (notifier) {
            notifier->deref(xsink);
            notifier = nullptr;
        }
    }

private:
    QoreEventNotifier* notifier;
};

//! Resolves a Promise AND signals an EventNotifier on completion
/** Combines data delivery (via Promise/Future) with pollable fd signaling
    (via EventNotifier).  Used by poll-based APIs (startPollSendRecv) that
    delegate to the conn_mgr: the I/O thread resolves the promise with the
    response data and simultaneously signals the notifier so the caller's
    poll loop wakes up.

    @since %Qore 3.0
*/
class PromiseNotifierAction : public AbstractAsyncAction {
public:
    //! References the promise, private notifier, and its descriptor-owning Qore object
    /** @param promise result destination (referenced)
        @param notifier notifier private data (referenced)
        @param notifier_obj EventNotifier object retaining the open descriptor (referenced)
    */
    DLLLOCAL PromiseNotifierAction(QorePromise* promise, QoreEventNotifier* notifier,
            QoreObject* notifier_obj)
        : promise(promise), notifier(notifier), notifier_obj(notifier_obj) {
        assert(promise);
        assert(notifier);
        assert(notifier_obj);
        promise->ref();
        notifier->ref();
        notifier_obj->ref();
    }

    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override {
        promise->set(output, xsink);
        notifier->notify();
    }

    DLLLOCAL void executeError(const char* err, const char* desc,
            ExceptionSink* xsink) override {
        promise->setError(err, desc, QoreValue(), xsink);
        notifier->notify();
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        if (promise) {
            promise->deref(xsink);
            promise = nullptr;
        }
        if (notifier_obj) {
            notifier_obj->deref(xsink);
            notifier_obj = nullptr;
        }
        if (notifier) {
            notifier->deref(xsink);
            notifier = nullptr;
        }
    }

private:
    QorePromise* promise;
    QoreEventNotifier* notifier;
    QoreObject* notifier_obj;
};

//! Resolves a Promise on streaming response headers and signals an EventNotifier
/** Used by header-only streaming poll APIs such as SSE connect checks.  The
    action advertises streaming mode so protocol poll operations dispatch
    response headers before reading the long-lived body, then resolves the
    promise exactly once from that header hash.
*/
class StreamingHeadersPromiseNotifierAction : public AbstractAsyncAction {
public:
    //! References the promise, private notifier, and its descriptor-owning Qore object
    /** @param promise response-header result destination (referenced)
        @param notifier notifier private data (referenced)
        @param notifier_obj EventNotifier object retaining the open descriptor (referenced)
    */
    DLLLOCAL StreamingHeadersPromiseNotifierAction(QorePromise* promise, QoreEventNotifier* notifier,
            QoreObject* notifier_obj)
        : promise(promise), notifier(notifier), notifier_obj(notifier_obj) {
        assert(promise);
        assert(notifier);
        assert(notifier_obj);
        promise->ref();
        notifier->ref();
        notifier_obj->ref();
    }

    DLLLOCAL bool isStreaming() const override { return true; }

    //! Resolves the promise with a redirect response only once the response has been read to its end
    /** For a request whose redirect is sent on the same HTTP/1.x connection, which cannot carry it before
        (qore#9677); called before the request is submitted

        @param redirect returns true for the status codes of the responses to read to their end
        @param max_size the most body data that is read; the promise is resolved at once if there is more
        @param ended set to true before the promise is resolved if the response was read to its end
    */
    DLLLOCAL void readRedirectToEnd(bool (*redirect)(int), int64 max_size,
            const std::shared_ptr<std::atomic<bool>>& ended) {
        redirect_code = redirect;
        redirect_max_size = max_size;
        redirect_ended = ended;
    }

    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override {
        // the body data that reaches this action is discarded (or handed over with the headers) at once, so it
        // counts as consumed now (issue #5820)
        if (consume_hook) {
            size_t n = consume_hook->measure(output);
            if (n) {
                consume_hook->consumed(n);
            }
        }
        if (!done && redirect_code && output.getType() == NT_HASH && !readRedirect(output.get<QoreHashNode>())) {
            output.discard(xsink);
            return;
        }
        if (!done && output.getType() == NT_HASH
                && output.get<QoreHashNode>()->getKeyValue("status_code").getType()) {
            done = true;
            promise->set(output, xsink);
            notifier->notify();
            return;
        }
        output.discard(xsink);
    }

    //! Sets the hook that grants the flow-control credit of the data that the action receives
    DLLLOCAL void setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
        consume_hook = std::move(hook);
    }

    DLLLOCAL void executeError(const char* err, const char* desc,
            ExceptionSink* xsink) override {
        if (!done && !resolveRedirect(xsink)) {
            done = true;
            promise->setError(err, desc, QoreValue(), xsink);
            notifier->notify();
        }
    }

    DLLLOCAL void complete(ExceptionSink* xsink) override {
        if (!done && !resolveRedirect(xsink)) {
            done = true;
            promise->setError("HTTPCLIENT-STREAM-CLOSED",
                "stream closed before response headers were received", QoreValue(), xsink);
            notifier->notify();
        }
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        if (redirect_headers) {
            redirect_headers->deref(xsink);
            redirect_headers = nullptr;
        }
        if (promise) {
            promise->deref(xsink);
            promise = nullptr;
        }
        if (notifier_obj) {
            notifier_obj->deref(xsink);
            notifier_obj = nullptr;
        }
        if (notifier) {
            notifier->deref(xsink);
            notifier = nullptr;
        }
    }

private:
    QorePromise* promise;
    QoreEventNotifier* notifier;
    QoreObject* notifier_obj;
    //! grants the flow-control credit of the data that the action receives; see setConsumeHook()
    std::shared_ptr<QoreConsumeHook> consume_hook;
    bool done = false;
    //! see readRedirectToEnd(); nullptr if every response resolves the promise with its headers
    bool (*redirect_code)(int) = nullptr;
    int64 redirect_max_size = 0;
    //! the size of the body data of the redirect response received so far
    int64 redirect_size = 0;
    std::shared_ptr<std::atomic<bool>> redirect_ended;
    //! the headers of the redirect response that is being read to its end (referenced), or nullptr
    QoreHashNode* redirect_headers = nullptr;

    //! Processes a part of a response of a request for which readRedirectToEnd() was called
    /** @return true if the part is processed as any other one: it is not one of a redirect response, or it is the
        header of one that has ended with it; false if it is to be discarded: the response is still being read, or
        the promise has been resolved here
    */
    DLLLOCAL bool readRedirect(QoreHashNode* h) {
        QoreValue code = h->getKeyValue("status_code");
        const bool is_header = !redirect_headers && code.getType();
        if (!redirect_headers && (!is_header || !redirect_code((int)code.getAsBigInt()))) {
            return true;
        }
        const bool end = h->getKeyValue("end_stream").getAsBool();
        if (is_header) {
            if (end) {
                redirect_ended->store(true, std::memory_order_release);
                return true;
            }
            redirect_headers = h->hashRefSelf();
        }
        QoreValue body = h->getKeyValue("body");
        if (body.getType() == NT_BINARY) {
            redirect_size += body.get<const BinaryNode>()->size();
        }
        const bool failed = !h->getKeyValue("err").isNullOrNothing();
        if (end && !failed) {
            redirect_ended->store(true, std::memory_order_release);
        } else if (!failed && redirect_size <= redirect_max_size) {
            return false;
        }
        ExceptionSink xsink;
        resolveRedirect(&xsink);
        xsink.clear();
        return false;
    }

    //! Resolves the promise with the redirect response that is being read, if any; returns false if there is none
    DLLLOCAL bool resolveRedirect(ExceptionSink* xsink) {
        if (!redirect_headers) {
            return false;
        }
        done = true;
        QoreHashNode* h = redirect_headers;
        redirect_headers = nullptr;
        promise->set(h, xsink);
        notifier->notify();
        return true;
    }
};

//! Parses a single SSE message from a text buffer into an SseMessageInfo hash
/** Standalone version of qore_socket_private::parseServerSentEvent().
    @param xsink exception sink
    @param buf the SSE message text (one event, terminated before the double newline)
    @return a new QoreHashNode with SseMessageInfo fields (event, data, id, retry, comment)
*/
DLLLOCAL QoreHashNode* parseSseEvent(ExceptionSink* xsink, const QoreString& buf);

//! Pushes parsed SSE events to a Queue — runs on the I/O thread
/** Intercepts body data from HTTP streaming responses (H1 chunked, H2 DATA,
    H3 DATA), accumulates text, splits at double-newline boundaries, parses
    each event via parseSseEvent(), and pushes SseMessageInfo hashes to a Queue.

    Zero thread hops — parsing happens in the I/O thread's continuePoll() cycle.
    The Queue consumer (Qore SseObservable) runs on the I/O controller's worker pool.

    @since %Qore 3.0
*/
class SseAction : public AbstractAsyncAction, public QoreAsyncActionValues {
public:
    //! Gives the contents of the queue and the notifier's object
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    //! Creates an SSE action that pushes parsed events to a Queue
    /** @param queue the target Queue (will be ref'd)
    */
    DLLLOCAL SseAction(Queue* queue) : SseAction(queue, nullptr, nullptr) {
    }

    //! Creates an SSE action that pushes parsed events to a Queue and signals a notifier
    /** @param queue the target Queue (will be ref'd)
        @param notifier optional EventNotifier to signal after queue updates (will be ref'd)
        @param notifier_obj optional EventNotifier object to keep the notifier fd valid (will be ref'd)
        @param max_event_size the maximum size of an event in bytes; <= 0 means DefaultMaxEventSize
    */
    DLLLOCAL SseAction(Queue* queue, QoreEventNotifier* notifier, QoreObject* notifier_obj, int64 max_event_size = 0)
        : queue(queue), notifier(notifier), notifier_obj(notifier_obj),
        max_event_size(max_event_size > 0 ? max_event_size : DefaultMaxEventSize) {
        assert(queue);
        queue->ref();
        if (notifier) {
            notifier->ref();
        }
        if (notifier_obj) {
            notifier_obj->ref();
        }
    }

    //! Receives a body data chunk, accumulates and parses SSE events
    /** An event that grows beyond the maximum event size before it ends is reported as an
        \c SSE-EVENT-TOO-LARGE error, and the rest of the stream is discarded
    */
    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override;

    DLLLOCAL bool isStreaming() const override { return true; }

    //! Returns the monotonic timestamp (microseconds) of the last non-empty data received, or 0 if none
    DLLLOCAL int64_t getLastDataUs() const {
        return last_data_us.load(std::memory_order_relaxed);
    }

#ifdef DEBUG
    //! Makes execute() assert that nothing is delivered after the end of the stream (see
    //! ChannelAction::dbgAssertNothingAfterEnd(); qore#8527)
    DLLLOCAL void dbgAssertNothingAfterEnd() {
        AsyncActionLocker lg(mtx);
        dbg_nothing_after_end = true;
    }
#endif

    //! The maximum size of an event in bytes if no other is given (128 MiB)
    static constexpr int64 DefaultMaxEventSize = 128 * 1024 * 1024;

    //! Pushes NOTHING sentinel to the Queue (stream complete), unless the stream has already ended with an error
    DLLLOCAL void complete(ExceptionSink* xsink) override {
        AsyncActionLocker lg(mtx);
#ifdef DEBUG
        dbg_stream_ended = true;
#endif
        // the data of an event that the stream did not end makes no item
        creditPendingLocked();
        // the stream ends once: an error ended it with its own sentinel, as EventStreamAction does
        if (ended) {
            return;
        }
        ended = true;
        if (queue) {
            queue->pushAndTakeRef(QoreValue());
            notify();
        }
    }

    //! Has the stream credit of the data granted as the events made from it are taken from the queue (issue #5820)
    /** @param stream_hook the hook of the stream; the events of the queue, and data that makes no event (or every
        event without a queue), are reported to it

        @return true: the action always reports the data
    */
    DLLLOCAL bool setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
        AsyncActionLocker lg(mtx);
        // the queue's hook serves every stream whose events it receives; without a queue, no event is kept, and the
        // data is credited as it is parsed
        if (queue) {
            item_hook = qore_queue_ops(queue).getItemConsumeHook();
        }
        stream_hook = std::move(hook);
        return true;
    }

    //! Pushes an error hash and the NOTHING sentinel to the Queue, unless the stream has already ended
    DLLLOCAL void executeError(const char* err, const char* desc,
            ExceptionSink* xsink) override {
        AsyncActionLocker lg(mtx);
#ifdef DEBUG
        dbg_stream_ended = true;
#endif
        creditPendingLocked();
        if (ended) {
            return;
        }
        ended = true;
        if (queue) {
            ReferenceHolder<QoreHashNode> err_hash(new QoreHashNode(autoTypeInfo), xsink);
            err_hash->setKeyValue("err", new QoreStringNode(err), xsink);
            err_hash->setKeyValue("desc", new QoreStringNode(desc), xsink);
            queue->pushAndTakeRef(err_hash.release());
            queue->pushAndTakeRef(QoreValue());  // sentinel
            notify();
        }
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        // the references are taken under the lock and released after it, in the same order: releasing the notifier's
        // object can run user code (the destructor of a user EventNotifier class), which can block on, or use, the
        // action again
        QoreObject* old_notifier_obj;
        QoreEventNotifier* old_notifier;
        Queue* old_queue;
        {
            AsyncActionLocker lg(mtx);
            old_notifier_obj = notifier_obj;
            notifier_obj = nullptr;
            old_notifier = notifier;
            notifier = nullptr;
            old_queue = queue;
            queue = nullptr;
        }
        if (old_notifier_obj) {
            old_notifier_obj->deref(xsink);
        }
        if (old_notifier) {
            old_notifier->deref(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

private:
    DLLLOCAL void notify() {
        if (notifier) {
            notifier->notify();
        }
    }

    Queue* queue;           //!< ref'd Queue for event delivery
    QoreEventNotifier* notifier = nullptr; //!< optional notifier for event wakeups
    QoreObject* notifier_obj = nullptr; //!< ref'd EventNotifier object keeping fd valid
    mutable std::mutex mtx;         //!< serializes buffered replay with I/O-thread delivery
    //! splits the stream into events: line endings are normalized and a leading byte order mark is dropped
    SseEventFramer framer;
    //! monotonic timestamp (microseconds) of the last non-empty data chunk received
    std::atomic<int64_t> last_data_us{0};
    const int64 max_event_size; //!< the maximum size of an event in bytes, always positive (qore#10305)
    bool too_large = false; //!< true once an event exceeded max_event_size; the rest of the stream is discarded
    //! true once the sentinel has been pushed (by complete(), executeError(), or an event that is too large): the
    //! stream ends once, so a consumer reads nothing after the sentinel
    bool ended = false;
#ifdef DEBUG
    //! true once the stream has ended with complete() or executeError() (not with an event that is too large, whose
    //! stream's data is discarded until its end): nothing is delivered after it (qore#8527)
    bool dbg_stream_ended = false;
    //! true if execute() asserts that nothing is delivered after the end of the stream; see
    //! dbgAssertNothingAfterEnd()
    bool dbg_nothing_after_end = false;
#endif
    //! reports the data that the events were made from, if the stream's credit is granted as they are taken
    std::shared_ptr<QueueItemConsumeHook> item_hook;
    //! the hook of the stream, which the data is reported to
    std::shared_ptr<QoreConsumeHook> stream_hook;

    //! Reports data that makes no event at once
    DLLLOCAL void creditNow(size_t bytes) {
        if (stream_hook && bytes) {
            stream_hook->consumed(bytes);
        }
    }
    //! the data of the event read so far, which no event has been made from yet
    size_t pending_bytes = 0;
    //! the part of pending_bytes reported to the stream hook as the data of an event in progress
    size_t progress_bytes = 0;

    //! Ends the event in progress for the stream hook: its data is reported with the event, or at once
    DLLLOCAL void closeItemLocked() {
        if (stream_hook && progress_bytes) {
            stream_hook->closeItem();
        }
        progress_bytes = 0;
    }

    //! Reports the data of the event in progress that was not reported yet (it can exceed the stream's window)
    DLLLOCAL void reportProgressLocked() {
        if (stream_hook && pending_bytes > progress_bytes) {
            stream_hook->progress(pending_bytes - progress_bytes);
            progress_bytes = pending_bytes;
        }
    }

    //! Reports the data of the event read so far at once; called with the lock held
    DLLLOCAL void creditPendingLocked() {
        closeItemLocked();
        creditNow(pending_bytes);
        pending_bytes = 0;
    }

    //! Adds received stream data to the event read so far, and pushes each complete event to the queue
    /** @return true if an event was pushed
    */
    DLLLOCAL bool addData(const char* data, size_t len, ExceptionSink* xsink);
};

#ifdef DEBUG
//! Makes a streaming response action assert that nothing is delivered to it after the end of its stream (qore#8527)
/** Called by a client poll operation whose streams have a single dispatch owner, before the action can receive
    anything; the other kinds of action have no such assertion.
*/
DLLLOCAL inline void dbgAssertNothingAfterEnd(AbstractAsyncAction* action) {
    if (ChannelAction* ca = dynamic_cast<ChannelAction*>(action)) {
        ca->dbgAssertNothingAfterEnd();
    } else if (SseAction* sa = dynamic_cast<SseAction*>(action)) {
        sa->dbgAssertNothingAfterEnd();
    }
}
#endif


//! Decodes the AWS binary event stream (\c application/vnd.amazon.eventstream) of a response on the I/O thread
/** Each frame is a 12-byte prelude (the total length, the length of the headers and the CRC-32 of the first 8 bytes,
    big-endian), the headers, the payload and the CRC-32 of the frame; the action checks both CRCs and the limits of the
    protocol, and pushes each frame to a Queue as an untyped hash with the keys of AwsEventStream::AwsEventStreamFrame:
    \c headers (the decoded header values by name) and \c payload (binary), as
    AwsEventStream::AwsEventStreamDecoder::nextFrame() decodes them, then signals the notifier.
    A malformed frame, or a CRC mismatch, pushes a hash with \c err and \c desc and the \c NOTHING sentinel, and the rest
    of the stream is discarded; the end of the stream pushes the sentinel, after an error if it ended inside a frame
    (qore#7247).
*/
class EventStreamAction : public AbstractAsyncAction, public QoreAsyncActionValues {
public:
    //! Gives the contents of the queue and the notifier's object
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    //! The size of the prelude of a frame
    static constexpr size_t PreludeSize = 12;
    //! The size of the CRC-32 at the end of a frame
    static constexpr size_t MessageCrcSize = 4;
    //! The maximum size of the headers of a frame (AwsEventStream::EventStreamMaxHeaders)
    static constexpr size_t MaxHeaders = 128 * 1024;
    //! The maximum size of the payload of a frame (AwsEventStream::EventStreamMaxPayload)
    static constexpr size_t MaxPayload = 24 * 1024 * 1024;

    //! Creates the action, which pushes the frames to a Queue and signals a notifier
    /** @param queue the target Queue (will be ref'd)
        @param notifier optional EventNotifier to signal after queue updates (will be ref'd)
        @param notifier_obj optional EventNotifier object to keep the notifier fd valid (will be ref'd)
    */
    DLLLOCAL EventStreamAction(Queue* queue, QoreEventNotifier* notifier, QoreObject* notifier_obj)
        : queue(queue), notifier(notifier), notifier_obj(notifier_obj) {
        assert(queue);
        queue->ref();
        if (notifier) {
            notifier->ref();
        }
        if (notifier_obj) {
            notifier_obj->ref();
        }
    }

    //! Receives a chunk of the body and pushes each frame that it completes
    DLLLOCAL void execute(QoreValue output, ExceptionSink* xsink) override;

    DLLLOCAL bool isStreaming() const override { return true; }

    //! Pushes the NOTHING sentinel (the stream is complete), after an error if the stream ended inside a frame
    DLLLOCAL void complete(ExceptionSink* xsink) override;

    //! Has the stream credit of the data granted as the frames made from it are taken from the queue (issue #5820)
    /** @return true: the action always reports the data
    */
    DLLLOCAL bool setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
        AsyncActionLocker lg(mtx);
        if (queue) {
            item_hook = qore_queue_ops(queue).getItemConsumeHook();
        }
        stream_hook = std::move(hook);
        return true;
    }

    //! Pushes an error hash and the sentinel to the Queue
    DLLLOCAL void executeError(const char* err, const char* desc, ExceptionSink* xsink) override {
        AsyncActionLocker lg(mtx);
        creditPendingLocked();
        if (queue && !failed) {
            pushErrorLocked(err, new QoreStringNode(desc), xsink);
            notify();
        }
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        // released after the lock, in the same order as SseAction::cleanup(), as releasing the notifier's object can
        // run user code
        QoreObject* old_notifier_obj;
        QoreEventNotifier* old_notifier;
        Queue* old_queue;
        {
            AsyncActionLocker lg(mtx);
            old_notifier_obj = notifier_obj;
            notifier_obj = nullptr;
            old_notifier = notifier;
            notifier = nullptr;
            old_queue = queue;
            queue = nullptr;
        }
        if (old_notifier_obj) {
            old_notifier_obj->deref(xsink);
        }
        if (old_notifier) {
            old_notifier->deref(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

private:
    Queue* queue;           //!< ref'd Queue for frame delivery
    QoreEventNotifier* notifier = nullptr; //!< optional notifier for wakeups
    QoreObject* notifier_obj = nullptr; //!< ref'd EventNotifier object keeping fd valid
    mutable std::mutex mtx;         //!< serializes buffered replay with I/O-thread delivery
    //! the bytes received that no frame was made from yet
    std::string buf;
    //! true once an error was pushed: the rest of the stream is discarded
    bool failed = false;
    //! reports the data that the frames were made from, if the stream's credit is granted as they are taken
    std::shared_ptr<QueueItemConsumeHook> item_hook;
    //! the hook of the stream, which the data is reported to
    std::shared_ptr<QoreConsumeHook> stream_hook;
    //! the part of the bytes in buf reported to the stream hook as the data of the frame in progress
    size_t progress_bytes = 0;

    DLLLOCAL void notify() {
        if (notifier) {
            notifier->notify();
        }
    }

    //! Reports data that makes no frame at once
    DLLLOCAL void creditNow(size_t bytes) {
        if (stream_hook && bytes) {
            stream_hook->consumed(bytes);
        }
    }

    //! Ends the frame in progress for the stream hook
    DLLLOCAL void closeItemLocked() {
        if (stream_hook && progress_bytes) {
            stream_hook->closeItem();
        }
        progress_bytes = 0;
    }

    //! Reports the data of the frame in progress that was not reported yet (it can exceed the stream's window)
    DLLLOCAL void reportProgressLocked() {
        if (stream_hook && buf.size() > progress_bytes) {
            stream_hook->progress(buf.size() - progress_bytes);
            progress_bytes = buf.size();
        }
    }

    //! Reports the bytes received that no frame was made from at once, and discards them
    DLLLOCAL void creditPendingLocked() {
        closeItemLocked();
        creditNow(buf.size());
        buf.clear();
    }

    //! Pushes an error and the sentinel, and discards the rest of the stream; called with the lock held
    DLLLOCAL void pushErrorLocked(const char* err, QoreStringNode* desc, ExceptionSink* xsink);

    //! Fails the stream with a format or CRC error: the data is credited, the error and the sentinel pushed
    DLLLOCAL void failLocked(const char* err, QoreStringNode* desc, ExceptionSink* xsink);

    //! Decodes the frame at offset \a off of buf, and advances \a off past it
    /** @return 1 if a frame was made (and pushed or credited), 0 if more data is needed, -1 if the stream failed
    */
    DLLLOCAL int nextFrameLocked(size_t& off, bool& pushed, ExceptionSink* xsink);

    //! Fails the stream at a frame at offset \a off of buf: the frames before it were reported with them
    DLLLOCAL void failAtLocked(size_t off, const char* err, QoreStringNode* desc, ExceptionSink* xsink);
};

inline void ChannelAction::installSseState(Queue* queue, QoreEventNotifier* notifier,
        QoreObject* notifier_obj, QoreValue initial, ExceptionSink* xsink, bool aws_event_stream,
        int64 max_event_size) {
    AsyncActionLocker lg(mtx);
    const char* kind = aws_event_stream ? "AWS event-stream" : "SSE";
    if (frame_state) {
        initial.discard(xsink);
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot install %s state after frame state has been installed", kind);
        return;
    }
    if (sse_state) {
        initial.discard(xsink);
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "a parser (SSE or AWS event-stream) has already been installed");
        return;
    }

    // the parser of the stream: server-sent events, or the AWS binary event stream (qore#7247); both push to the
    // queue and signal the notifier from the I/O thread
    if (aws_event_stream) {
        installQueueStateIntern(new EventStreamAction(queue, notifier, notifier_obj), initial, xsink);
        return;
    }
    installQueueStateIntern(new SseAction(queue, notifier, notifier_obj, max_event_size), initial, xsink);
}

template <typename T>
inline void ChannelAction::installQueueStateIntern(T* new_action, QoreValue initial, ExceptionSink* xsink) {
    ReferenceHolder<T> action(new_action, xsink);
    // the action reports the data from now on (issue #5820): with the events made from it as they are taken from the
    // queue (or at once without a queue); the data still in the channel is reported with the events made from it,
    // not when it is moved out of the channel below
    if (consume_hook && action->setConsumeHook(consume_hook) && channel) {
        channel->setConsumeHook(nullptr);
    }
    if (initial.getType() != NT_NOTHING) {
        action->execute(initial, xsink);
        if (*xsink) {
            return;
        }
    }
    if (channel) {
        while (true) {
            bool has_value = false;
            QoreValue item = channel->tryRecv(has_value);
            if (!has_value) {
                break;
            }
            action->execute(item, xsink);
            if (*xsink) {
                return;
            }
        }
    }
    sse_state = action.release();
    // a stream that failed before the parser was installed ends with its error, not as a complete stream (issue
    // #8101): the error hash taken from the channel above has no body, so it gave the parser nothing
    if (errored) {
        sse_state->executeError(error_err.c_str(), error_desc.c_str(), xsink);
    } else if (completed) {
        sse_state->complete(xsink);
    }
}

//! The end of a request (a cancel, or a failure of its connection) handed to the thread that delivers a part of the
//! request's response outside the lock that protects the request's action (qore#8552)
/** A client poll operation's I/O thread delivers a part of a response that does not end it (the response header or a
    part of its body) after it released its lock.  A cancel or a failure of the connection that ends the request
    while the delivery is made does not deliver its error at once, which would put the error before the part, so that
    the part reached the action after its end: it hands the action, with the reference that the action's registration
    held, and the error to the delivering thread, which delivers the error after the part (see deliver()), as an
    HTTP/3 client poll operation does (qore#8220).

    The values are protected by the lock of the operation that holds this object.
*/
class DLLLOCAL QoreHandedOffEnd {
public:
    //! the action of the request; holds the reference of its registration; nullptr if no end was handed off
    AbstractAsyncAction* action = nullptr;
    //! the error code
    std::string err;
    //! the error description
    std::string desc;
    //! the argument of the error; holds its reference
    QoreValue arg;
    //! if the end is a failure of the connection, whose stream listener is notified after the error is delivered
    bool connection_failed = false;

    DLLLOCAL QoreHandedOffEnd() = default;

    DLLLOCAL QoreHandedOffEnd(const QoreHandedOffEnd&) = delete;
    DLLLOCAL QoreHandedOffEnd& operator=(const QoreHandedOffEnd&) = delete;

    //! the end is delivered or taken before the object is destroyed
    DLLLOCAL ~QoreHandedOffEnd() {
        assert(!action);
        assert(arg.isNothing());
    }

    //! Sets the end handed off; the strings are copied first, so that a std::bad_alloc changes nothing
    /** @param action the request's action, whose registration reference is taken over
        @param err the error code
        @param desc the error description
        @param arg the argument of the error, whose reference is taken over
    */
    DLLLOCAL void set(AbstractAsyncAction* action, const char* err, const char* desc,
            QoreValue arg = QoreValue()) {
        assert(!this->action);
        assert(action);
        std::string new_err(err);
        std::string new_desc(desc);
        this->err.swap(new_err);
        this->desc.swap(new_desc);
        this->action = action;
        this->arg = arg;
    }

    //! Takes the end handed off in another object, which is left empty
    DLLLOCAL void take(QoreHandedOffEnd& other) {
        assert(!action);
        assert(arg.isNothing());
        action = other.action;
        other.action = nullptr;
        err.swap(other.err);
        desc.swap(other.desc);
        arg = other.arg;
        other.arg = QoreValue();
        connection_failed = other.connection_failed;
        other.connection_failed = false;
    }

    //! Delivers the error to the action and releases the action's reference; does nothing if no end was handed off
    /** The error is delivered also when the delivery before it raised an exception: it is the request's only result,
        which the thread that ended the request left to this one.  The exceptions raised by the delivery of the error
        and by the release of the action are added to \a xsink.

        Must be called without the lock of the operation, as completing or releasing an action can run code that uses
        the operation again.

        @param xsink for the exceptions
        @param errors what the caller does with the exceptions in \a xsink; the same is done with those of a later
        release of the action (see qore_poll_step_release())
    */
    DLLLOCAL void deliver(ExceptionSink* xsink,
            QorePollStepReleaseErrors errors = QorePollStepReleaseErrors::Raise) {
        if (!action) {
            assert(arg.isNothing());
            return;
        }
        ExceptionSink end_xsink;
        {
            // the release of the action can run a destructor of the program
            AbstractAsyncAction* a = action;
            action = nullptr;
            auto release_action = MakeGuard([a, &end_xsink, errors]() {
                qore_poll_step_release(a, &end_xsink, errors);
            });
            if (arg.isNothing()) {
                a->executeError(err.c_str(), desc.c_str(), &end_xsink);
            } else {
                // the action takes the reference of the argument
                QoreValue err_arg = arg;
                arg = QoreValue();
                a->executeErrorArg(err.c_str(), desc.c_str(), err_arg, &end_xsink);
            }
        }
        xsink->assimilate(end_xsink);
    }
};

//! Internal PromiseAction subclass carrying per-request send/recv phase state and exact-once warning gates
/** Shared between the I/O thread completing the request and the caller thread awaiting the Future
    so that concurrent completion and timeout classify send vs recv phases accurately and never
    emit duplicate SOCKET-OPERATION-WARNING events.
*/
class DLLLOCAL HttpClientPromiseAction : public PromiseAction {
public:
    DLLLOCAL HttpClientPromiseAction(QorePromise* promise, QoreObject* promise_obj = nullptr,
            const void* future_key = nullptr)
        : PromiseAction(promise, promise_obj),
          phase_state(std::make_shared<HttpClientRequestPhaseState>()),
          http_progress(std::make_shared<HttpClientProgress>()),
          future_key(future_key) {
        phase_state->markSendStart(q_get_monotonic_us());
        // the thread that waits for the future looks at the same record
        qore_future_private::getFromPromise(promise)->setHttpProgress(http_progress);
    }

    DLLLOCAL const std::shared_ptr<HttpClientProgress>& getHttpProgress() const {
        return http_progress;
    }

    DLLLOCAL const std::shared_ptr<HttpClientRequestPhaseState>& getPhaseStateShared() const {
        return phase_state;
    }

    DLLLOCAL HttpClientRequestPhaseState* getPhaseState() const {
        return phase_state.get();
    }

    DLLLOCAL std::atomic<bool>* getSendWarningFlag() const {
        return phase_state ? &phase_state->send_warn_emitted : nullptr;
    }

    DLLLOCAL std::atomic<bool>* getRecvWarningFlag() const {
        return phase_state ? &phase_state->recv_warn_emitted : nullptr;
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) override {
        if (future_key) {
            if (HttpClientEventSink* sink = getEventSink()) {
                sink->eraseRequestPhaseState(future_key, phase_state);
            }
            future_key = nullptr;
        }
        PromiseAction::cleanup(xsink);
    }

private:
    std::shared_ptr<HttpClientRequestPhaseState> phase_state;
    std::shared_ptr<HttpClientProgress> http_progress;
    const void* future_key = nullptr;
};

inline int64_t ChannelAction::getLastDataUs() const {
    AsyncActionLocker lg(mtx);
    int64_t rv = last_data_us.load(std::memory_order_relaxed);
    if (sse_state) {
        if (const SseAction* sa = dynamic_cast<const SseAction*>(sse_state)) {
            int64_t t = sa->getLastDataUs();
            if (t > rv) {
                rv = t;
            }
        }
    }
    if (frame_state) {
        int64_t t = frame_state->getLastDataUs();
        if (t > rv) {
            rv = t;
        }
    }
    return rv;
}

//! Returns the monotonic timestamp (microseconds) of the last non-empty data received on a streaming action, or 0
DLLLOCAL inline int64_t qore_async_action_get_last_data_us(const AbstractAsyncAction* action) {
    if (!action) {
        return 0;
    }
    if (const SseAction* sa = dynamic_cast<const SseAction*>(action)) {
        return sa->getLastDataUs();
    }
    if (const ChannelAction* ca = dynamic_cast<const ChannelAction*>(action)) {
        return ca->getLastDataUs();
    }
    return 0;
}

//! Returns the per-request phase state for an HTTP client completion action, if any
DLLLOCAL inline HttpClientRequestPhaseState* qore_async_action_phase_state(const AbstractAsyncAction* action) {
    if (!action) {
        return nullptr;
    }
    if (const auto* pa = dynamic_cast<const HttpClientPromiseAction*>(action)) {
        return pa->getPhaseState();
    }
    if (const auto* ca = dynamic_cast<const ChannelAction*>(action)) {
        return ca->getPhaseState();
    }
    return nullptr;
}

//! Returns the record of the data of the request of an HTTP client completion action, if any
DLLLOCAL inline std::shared_ptr<HttpClientProgress> qore_async_action_http_progress(const AbstractAsyncAction* action) {
    if (const auto* pa = dynamic_cast<const HttpClientPromiseAction*>(action)) {
        return pa->getHttpProgress();
    }
    if (const auto* ca = dynamic_cast<const ChannelAction*>(action)) {
        return ca->getHttpProgress();
    }
    return nullptr;
}

//! Returns the per-request exact-once send-warning flag for an HTTP client completion action, if any
DLLLOCAL inline std::atomic<bool>* qore_async_action_send_warning_flag(const AbstractAsyncAction* action) {
    HttpClientRequestPhaseState* phase = qore_async_action_phase_state(action);
    return phase ? &phase->send_warn_emitted : nullptr;
}

//! Returns the per-request exact-once recv-warning flag for an HTTP client completion action, if any
DLLLOCAL inline std::atomic<bool>* qore_async_action_recv_warning_flag(const AbstractAsyncAction* action) {
    HttpClientRequestPhaseState* phase = qore_async_action_phase_state(action);
    return phase ? &phase->recv_warn_emitted : nullptr;
}

#endif // _QORE_INTERN_ASYNCCOMPLETIONACTION_H
