/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_HttpWebSocketPollOperationBase.h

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

#ifndef _QORE_CLASS_HTTPWEBSOCKETPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTPWEBSOCKETPOLLOPERATIONBASE_H

#include <qore/Qore.h>
#include "qore/SocketPollOperationBase.h"
#include "qore/SocketPollOperation.h"
#include "qore/QoreSocketObject.h"
#include "qore/QoreQueue.h"
#include "qore/QoreThreadLock.h"
#include "qore/WebSocketFrameCodec.h"
#include "qore/intern/SendRateWindow.h"
#include "qore/intern/QorePollOperationValues.h"

#include <atomic>

//! Abstract callback for processing WebSocket frames on the I/O thread
/** Implementations handle frames entirely in C++ with zero context switches.
    The I/O thread calls handleTextFrame/handleBinaryFrame when a complete
    message arrives; the handler returns pre-encoded response data (or nullptr
    for no response). Control frames (ping/pong/close) are handled automatically
    by the poll operation and are NOT dispatched to this callback.

    Built-in implementations:
    - WsEchoFrameHandler: echoes text/binary frames back to the sender

    @since %Qore 3.0
*/
class WsIoThreadFrameHandler : public AbstractPrivateData {
public:
    //! Called on the I/O thread when a complete text message is received
    /** @param text the message text (ref'd by caller, do not deref)
        @param xsink exception sink
        @return pre-encoded response frame(s) to send, or nullptr for no response.
                Caller takes ownership (must deref).
    */
    virtual BinaryNode* handleTextFrame(const QoreStringNode* text,
        ExceptionSink* xsink) = 0;

    //! Called on the I/O thread when a complete binary message is received
    /** @param data the message data (ref'd by caller, do not deref)
        @param xsink exception sink
        @return pre-encoded response frame(s) to send, or nullptr for no response.
                Caller takes ownership (must deref).
    */
    virtual BinaryNode* handleBinaryFrame(const BinaryNode* data,
        ExceptionSink* xsink) = 0;

    //! Raw-bytes entry point — called before handleTextFrame/handleBinaryFrame
    /** Implementations that can process raw frame bytes without needing a
        QoreStringNode / BinaryNode wrapper (e.g., echo) should override this
        to avoid the wrapper allocation and copy.

        Default implementation wraps the bytes and calls
        handleTextFrame / handleBinaryFrame for backward compatibility.

        @param opcode WSOP_TEXT or WSOP_BINARY
        @param data pointer to the (already-reassembled) message payload
        @param len length of the payload in bytes
        @param rsv the RSV bits of the message's first frame (RSV1 = 4: the payload is compressed by permessage-deflate,
        and is given as received)
        @param xsink exception sink
        @return pre-encoded response frame(s) to send, or nullptr for no response.
                Caller takes ownership (must deref).

        @since %Qore 3.0
    */
    DLLLOCAL virtual BinaryNode* handleFrameRaw(WsOpcode opcode,
            const void* data, size_t len, uint8_t rsv, ExceptionSink* xsink) {
        if (opcode == WSOP_TEXT) {
            SimpleRefHolder<QoreStringNode> text(new QoreStringNode(
                reinterpret_cast<const char*>(data), len, QCS_UTF8));
            return handleTextFrame(*text, xsink);
        } else if (opcode == WSOP_BINARY) {
            SimpleRefHolder<BinaryNode> bin(new BinaryNode());
            if (data && len) {
                bin->append(data, len);
            }
            return handleBinaryFrame(*bin, xsink);
        }
        return nullptr;
    }
};

//! Built-in echo handler: reflects text/binary frames back to the sender
/** Pure C++, zero allocation overhead — reuses the raw frame bytes where
    possible. Runs entirely on the I/O thread.

    @since %Qore 3.0
*/
class WsEchoFrameHandler : public WsIoThreadFrameHandler {
public:
    DLLLOCAL BinaryNode* handleTextFrame(const QoreStringNode* text,
            ExceptionSink* xsink) override;

    DLLLOCAL BinaryNode* handleBinaryFrame(const BinaryNode* data,
            ExceptionSink* xsink) override;

    //! Fast-path echo: encode raw bytes directly — no wrapper allocation
    /** A compressed message (RSV1, permessage-deflate) is echoed compressed, with the RSV bits as received
        (qore#6774): the client's inflater sees the compressed messages that its own deflater made, in the same order
    */
    DLLLOCAL BinaryNode* handleFrameRaw(WsOpcode opcode, const void* data,
            size_t len, uint8_t rsv, ExceptionSink* xsink) override;
};

//! C++ private data for HttpWebSocketPollOperationBase
/** Core WebSocket frame I/O state machine in pure C++, enabling the
    AsyncIoController I/O thread to drive the poll without Qore interpreter
    overhead.

    The C++ base handles the hot path:
    - Read from socket -> decode frames via WebSocketFrameDecoder/Reassembler
    - Push decoded frames to recv_queue as QoreHashNode entries
    - Dequeue pre-encoded frame data from send_queue -> send via inner op
    - Auto ping/pong (pong sent automatically on ping)
    - Close handshake (echo close frame if not initiated)

    State machine: CONNECTED -> CLOSING -> CLOSED / ERROR

    Thread safety:
    - continuePoll() runs on the I/O thread only
    - sendText/sendBinary/sendPing/sendClose push to send_queue (thread-safe Queue)
    - getReceivedFrame/hasReceivedFrames read from recv_queue (thread-safe Queue)

    The Qore wrapper (HttpWebSocketPollOperation) adds:
    - Channel-based API (sendText, sendBinary, sendPing, getReceivedFrame)
    - Completion context for HttpConnectionPollOperationBase

    @since %Qore 3.0
*/
class HttpWebSocketPollOperationPriv final : public SocketPollOperationBase, public QorePollOperationValues {
public:
    //! How long a close started by the server waits for the client's close frame by default (milliseconds)
    static constexpr int64 DefaultCloseTimeoutMs = 5000;

    //! The operation stops receiving when this much received data waits to be processed (bytes)
    static constexpr int64 ReceiveStopBytes = 256 * 1024;
    //! The operation goes on receiving when less than this waits (bytes)
    static constexpr int64 ReceiveResumeBytes = ReceiveStopBytes / 2;
    //! What each received frame that waits counts in addition to its data (bytes), so that empty messages are bounded
    //! too: its hash, with its keys and values, and its queue entry take about 1040 bytes (measured in a debug build on
    //! x86_64); the same as what a waiting message of an HTTP/2 or HTTP/3 stream counts with
    static constexpr int64 ReceiveFrameBytes = 1280;

    //! WebSocket connection states
    enum class WsState {
        CONNECTED,  //!< WebSocket connection is active
        CLOSING,    //!< Close handshake in progress
        CLOSED,     //!< Connection cleanly closed
        ERROR       //!< Fatal error occurred
    };

    //! Creates the WebSocket poll operation
    /** @param self the QoreObject wrapping this private data
        @param sock the WebSocket socket (ref'd, ownership transferred)
        @param recv_queue the Queue for pushing received frames (ref'd, ownership transferred)
        @param recv_queue_obj the QoreObject wrapping recv_queue (ref'd for DGC)
        @param send_queue the Queue for dequeuing frames to send (ref'd, ownership transferred)
        @param send_queue_obj the QoreObject wrapping send_queue (ref'd for DGC)
    */
    DLLLOCAL HttpWebSocketPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
        Queue* recv_queue, QoreObject* recv_queue_obj,
        Queue* send_queue, QoreObject* send_queue_obj);

    DLLLOCAL ~HttpWebSocketPollOperationPriv();

    //! Returns true when the connection is closed or in error
    DLLLOCAL bool goalReached() const override;

    //! WebSocket completion always means the connection is dead
    DLLLOCAL bool needsCloseOnComplete() const override {
        return goalReached();
    }

    //! Drives the WebSocket I/O state machine
    /** 1. Check state (CLOSED/ERROR -> return nullptr)
        2. If send_op active: drive it; when done, release it
        3. Try non-blocking recv via inner recv_op
        4. When recv data arrives: feed to decoder, process frames
        5. If send_queue has data and no send_op: create SocketSendPollOperation
        6. Return POLLIN | (POLLOUT if sending)
    */
    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Aborts the operation: transitions to CLOSED
    DLLLOCAL void abort(ExceptionSink* xsink) override;

    //! Returns the output of the operation
    DLLLOCAL QoreValue getOutput() const override;

    //! Returns true if the connection is closed
    DLLLOCAL bool isClosed() const {
        return ws_state == WsState::CLOSED || ws_state == WsState::ERROR;
    }

    //! Returns the WebSocket close code
    DLLLOCAL uint16_t getCloseCode() const {
        return close_code;
    }

    //! Returns the number of pre-encoded frames currently queued for sending
    /** used to enforce a per-connection outbound queue limit so a slow or non-reading client cannot grow server
        memory without bound
    */
    DLLLOCAL size_t getSendQueueSize() const {
        return send_queue ? send_queue->size() : 0;
    }

    //! Returns the size in bytes of the frames currently queued for sending, control frames included
    /** The data that was taken from the queue for the current write is not included, as in getSendQueueSize(), and
        neither are the automatic answer to a PING and those of an I/O-thread frame handler
    */
    DLLLOCAL int64 getSendQueueBytes() const {
        return send_queue_bytes.load(std::memory_order_relaxed);
    }

    //! Returns the WebSocket close reason; can be called from any thread (reads under @ref error_lock)
    DLLLOCAL std::string getCloseReason() const;

    //! Returns the current state as a string
    DLLLOCAL const char* getWsState() const {
        switch (ws_state) {
            case WsState::CONNECTED: return "connected";
            case WsState::CLOSING:   return "closing";
            case WsState::CLOSED:    return "closed";
            case WsState::ERROR:     return "error";
            default:                 return "unknown";
        }
    }

    //! Returns true if an error was recorded; can be called from any thread (reads @ref has_error, without a lock)
    DLLLOCAL bool hasError() const;

    //! Returns the recorded error with a new reference, or nullptr if none was recorded; can be called from any thread
    /** Read under @ref error_lock, which the writer holds while it stores the complete error hash, so the hash is
        returned complete and safely published to the calling thread
    */
    DLLLOCAL QoreHashNode* getErrorInfo() const;

    //! Queues a text frame for sending (thread-safe)
    /** @param text the UTF-8 text to send
        @param xsink exception sink
    */
    DLLLOCAL void queueSendText(const QoreStringNode* text, ExceptionSink* xsink);

    //! Queues a binary frame for sending (thread-safe)
    /** @param data the binary data to send
        @param xsink exception sink
    */
    DLLLOCAL void queueSendBinary(const BinaryNode* data, ExceptionSink* xsink);

    //! Queues a ping frame for sending (thread-safe)
    /** @param data optional ping payload
        @param xsink exception sink
    */
    DLLLOCAL void queueSendPing(const BinaryNode* data, ExceptionSink* xsink);

    //! Initiates the close handshake (thread-safe)
    /** @param code the close code
        @param reason the close reason string
        @param xsink exception sink
    */
    DLLLOCAL void queueSendClose(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Thread-safe entry point for queueSendClose() from another thread
    /** Acquires the poll-op lock @ref m before mutating ws_state/send_queue so a
        caller on a non-I/O thread (e.g. a listener stop) does not race with
        continuePoll() on the I/O thread.  The internal idle-timeout / message-too-big
        callers already hold @ref m and call queueSendClose() directly.
    */
    DLLLOCAL void queueSendCloseExternal(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Returns the next received frame from recv_queue (non-blocking)
    /** @param xsink exception sink
        @return the frame hash or QoreValue() if none available

        Wakes the I/O thread if the operation stopped receiving and can go on (see @ref recv_stopped)
    */
    DLLLOCAL QoreValue getReceivedFrame(ExceptionSink* xsink);

    //! Returns true if recv_queue has frames available
    DLLLOCAL bool hasReceivedFrames() const {
        return !recv_queue->empty();
    }

    //! Queues a pre-encoded raw frame for sending (thread-safe)
    /** @param data the pre-encoded frame bytes
        @param xsink exception sink
    */
    DLLLOCAL void queueSendRawFrame(const BinaryNode* data, ExceptionSink* xsink);

    //! Sets the frame callback, which is called from onPollComplete() on a worker thread
    /** @param cb the callback (its reference is taken over) or nullptr
        @param po the options of the code that sets it; it gets those of the callback replaced
        @param old gets the callback replaced
    */
    DLLLOCAL void setFrameCallback(ResolvedCallReferenceNode* cb, QoreThreadRuntimeParseOptions& po,
        ReferenceHolder<ResolvedCallReferenceNode>& old);

    //! Dispatches the frame callback after an I/O-thread poll cycle pushed frames
    DLLLOCAL void dispatchFrameCallback(ExceptionSink* xsink);

    //! Sets the I/O-thread frame handler for zero-context-switch processing
    /** When set, data frames (text/binary) are dispatched to this handler
        on the I/O thread instead of being pushed to recv_queue. Control
        frames (ping/pong/close) are still handled automatically.
        The handler's response data is appended to pending_send for immediate
        transmission in the same continuePoll cycle.

        @param handler the handler (ref'd, ownership transferred), or nullptr to clear
    */
    DLLLOCAL void setIoFrameHandler(WsIoThreadFrameHandler* handler) {
        {
            // a registration check reads the type of the handler under the lock in any thread (qore#9732)
            AutoLocker al(m);
            std::swap(io_frame_handler, handler);
        }
        if (handler) {
            ExceptionSink xsink;
            handler->deref(&xsink);
        }
    }

    //! Sets the RSV bits that the negotiated extensions define (bit 2 = RSV1, bit 1 = RSV2, bit 0 = RSV3)
    DLLLOCAL void setExtensionRsvMask(uint8_t mask) {
        extension_rsv_mask = mask & 0x07;
    }

    //! Sets the maximum frame/message size in bytes
    DLLLOCAL void setMaxFrameSize(size_t size) {
        max_frame_size = size;
    }

    //! Sets the heartbeat interval in milliseconds (0 = disabled)
    DLLLOCAL void setHeartbeat(int64 ms) {
        heartbeat_interval_ms = ms;
        if (ms > 0 && last_recv_activity_ms == 0) {
            last_recv_activity_ms = monotonicMs();
        }
    }

    //! Sets the idle timeout in milliseconds (0 = disabled)
    /** when set, the connection is closed if no inbound activity is seen for this interval; reclaims connection
        slots/resources held by idle clients
    */
    DLLLOCAL void setIdleTimeout(int64 ms) {
        idle_timeout_ms = ms;
        if (ms > 0 && last_recv_activity_ms == 0) {
            last_recv_activity_ms = monotonicMs();
        }
    }

    //! Returns the idle timeout in milliseconds (0 = disabled)
    DLLLOCAL int64 getIdleTimeout() const {
        return idle_timeout_ms;
    }

    //! Sets how long a close started by the server waits for the client's close frame (0 = no wait)
    /** The wait starts when the server's close frame has been written; when the client's close frame does not
        arrive in time, the operation ends closed with code 1006 and the reason \c "close handshake timed out".
    */
    DLLLOCAL void setCloseTimeout(int64 ms) {
        AutoLocker al(m);
        close_timeout_ms = ms > 0 ? ms : 0;
    }

    //! Returns how long a close started by the server waits for the client's close frame (0 = no wait)
    DLLLOCAL int64 getCloseTimeout() const {
        return close_timeout_ms;
    }

    //! Raises WEBSOCKET-CLOSING-ERROR once the server's close frame was queued or the operation has ended
    /** No data frame may be sent after a close frame (RFC 6455 section 5.5.1); can be called from any thread

        @return 0 if a data frame can be queued, -1 if an exception was raised
    */
    DLLLOCAL int checkDataSend(ExceptionSink* xsink) const;

    //! Sets the send timeout in milliseconds
    DLLLOCAL void setSendTimeout(int64 ms) {
        send_timeout_ms = ms;
    }

    //! Sets the minimum average rate at which the peer must take data while a send waits for it (qore#7280)
    /** @param min_rate the minimum rate in bytes per second; 0 disables the check
        @param window_ms the length of the sliding window in milliseconds
    */
    DLLLOCAL void setSendMinRate(int64 min_rate, int64 window_ms) {
        send_rate = SendRateWindow(min_rate, window_ms);
        // TCP shows a slow reader's progress only in steps of its receive window
        send_rate.enableProgressSteps();
        // the poll wakes at least every check interval: a longer time is the server's delay, not the peer's
        send_rate.setMaxWaitCharge(2 * send_rate.getCheckIntervalMs());
    }

    //! Sets whether the send timeout is a default that allows for a progress step at the minimum rate (qore#7280)
    DLLLOCAL void setSendTimeoutScaled(bool scaled) {
        send_timeout_scaled = scaled;
    }

    //! Returns the time without progress after which a send fails
    /** An explicitly set timeout is exact; a scaled one is at least a progress step at the minimum rate
    */
    DLLLOCAL int64 getEffectiveSendTimeout() const {
        int64 grace = send_rate.getStepGraceMs();
        return send_timeout_scaled && send_timeout_ms > 0 && grace > send_timeout_ms ? grace : send_timeout_ms;
    }

    //! Checks a send that is waiting for the peer against the send timeout and the minimum rate (qore#7280)
    /** @return 0 for OK, -1 if the connection failed (exception raised)
    */
    DLLLOCAL int checkSendProgress(ExceptionSink* xsink);

    //! Returns the bytes that the peer has taken, as the send-rate checks measure them
    /** In a debug build, the progress of a peer simulated with dbg_http_ws_simulate_send_progress() replaces the
        real one in every measurement, so that the real peer's progress (such as a message taken into the socket
        buffers) never mixes with the simulated one in the minimum rate window

        @param delivered the bytes that the real peer has acknowledged
    */
    DLLLOCAL int64 measureDelivered(int64 delivered) const;

    //! Returns the send timeout in milliseconds
    DLLLOCAL int64 getSendTimeout() const {
        return send_timeout_ms;
    }

    //! Returns and clears the number of items pushed during the last continuePoll() cycle
    /** Used by the async I/O controller to dispatch notifications when frames arrive.
    */
    DLLLOCAL int getAndClearItemsPushed() override {
        int result = frames_pushed_in_cycle;
        frames_pushed_in_cycle = 0;
        return result;
    }

    //! Releases all internal references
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

#ifdef DEBUG
    //! Returns the state of the receive limit for dbg_http_ws_receive_state(); can be called from any thread
    DLLLOCAL QoreHashNode* dbgGetReceiveState(ExceptionSink* xsink) const;

    //! Moves the time of the last receive activity back by the given time, for dbg_http_ws_age_activity()
    DLLLOCAL void dbgAgeActivity(int64 ms) {
        AutoLocker al(m);
        last_recv_activity_ms -= ms;
    }
#endif

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Serializes continuePoll() (I/O thread) against abort() / cleanup() (user threads).
    /** Without this, two threads can race the non-atomic check+deref+null
        pattern in releaseSendOp() / releaseRecvOp() and double-deref the
        inner operation, tripping a QoreReferenceCounter::ROdereference()
        assertion (refcount goes 0 -> -1).

        Held across the entire continuePoll() body and across abort(); the
        private releaseSendOp() / releaseRecvOp() helpers assume the caller
        holds it.  The destructor's cleanup() path runs at refcount=0 where
        no other thread can hold a reference, so locking is not required
        there.
    */
    mutable QoreThreadLock m;

    QoreSocketObject* sock;                 //!< ref'd WebSocket socket
    Queue* recv_queue;                      //!< ref'd, for pushing received frames
    QoreObject* recv_queue_obj;             //!< ref'd QoreObject wrapping recv_queue (for DGC)
    Queue* send_queue;                      //!< ref'd, for dequeuing frames to send
    QoreObject* send_queue_obj;             //!< ref'd QoreObject wrapping send_queue (for DGC)
    std::atomic<int64> send_queue_bytes{0}; //!< the size in bytes of the frames in send_queue
    //! what the frames in recv_queue count (see receivedFrameBytes())
    std::atomic<int64> recv_queue_bytes{0};
    //! True while the operation decodes no more frames, and reads no more data, as enough waits to be processed
    /** Only the thread that drives the operation sets and clears it.  It is set before the size of the waiting data
        is read again, and getReceivedFrame() reads it after it has subtracted the frame taken: either the driving
        thread sees that enough was taken, or the thread that took it sees that a wake is needed.  Both accesses are
        sequentially consistent for that.
    */
    std::atomic<bool> recv_stopped{false};
    //! True once the connection has ended: what was received is then decoded whatever waits
    bool recv_ended = false;
#ifdef DEBUG
    std::atomic<int64> dbg_recv_queue_max{0};   //!< the highest value of recv_queue_bytes
    std::atomic<int64> dbg_answers_max{0};      //!< the highest size of the waiting answers
    std::atomic<int64> dbg_recv_stops{0};       //!< how often the operation stopped receiving
    std::atomic<int64> dbg_recv_resumes{0};     //!< how often it went on
    std::atomic<int64> dbg_steps{0};            //!< the steps of the operation
#endif

    WebSocketFrameDecoder decoder;          //!< stateful frame decoder
    WebSocketFrameReassembler reassembler;  //!< fragment reassembler
    //! the size of the fragments received of the message being reassembled, checked against the maximum frame size
    //! as they arrive (issue #5861)
    size_t fragment_bytes = 0;

    //! the bytes still to discard of a frame rejected on its header (issue #5878); the maximum value discards all that
    //! arrives, after a protocol error or the client's close frame
    uint64_t skip_bytes = 0;

    //! set when the peer sent a frame that is a protocol error: once the close frame is written, the connection ends
    //! with 1002 without waiting for the peer's close, which cannot be read any more (issue #5878)
    bool protocol_failed = false;
    //! the reason of the protocol error
    std::string protocol_reason;

    //! Rejects the message being received: discards what was received of it, and starts closing with the code given
    /** Data frames are discarded from then on, whether or not the close frame could be queued (issue #5878)
    */
    DLLLOCAL void rejectMessage(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Fails the connection for a frame whose data is not valid: closes it with the code given, and tells the
    //! connection's code why with an \c "error" frame (qore#6604, qore#6755)
    /** @param code the close code: 1002 (protocol error) or 1007 (invalid payload data)
        @param reason the reason of the close frame
        @param desc the description of the error for the \c "error" frame
        @param xsink exception sink
    */
    DLLLOCAL void failConnection(uint16_t code, const char* reason, const char* desc, ExceptionSink* xsink);

    //! Sets the close reason; the caller holds @ref m
    /** @param reason the reason, which can contain NUL characters (from a close frame)
    */
    DLLLOCAL void setCloseReason(const std::string& reason);

    //! Ends the operation for a lost connection: with 1006, or with the protocol error that the server closed for
    /** After a protocol error of the client, the connection is reported closed with it, also when the client closes
        the connection before the server's close frame is written (issue #5878).  What was received and not decoded
        yet is delivered first; a close frame in it gives the close code and reason.
    */
    DLLLOCAL void setConnectionLost();

    //! Returns what a received frame counts while it waits in recv_queue
    DLLLOCAL static int64 receivedFrameBytes(const QoreHashNode& frame);

    //! Adds a received frame to recv_queue and its size to recv_queue_bytes; takes the reference
    DLLLOCAL void pushReceived(QoreHashNode* frame, ExceptionSink* xsink);

    //! Returns the size of the data received that waits: for the connection's code, or as answers for the peer
    /** The answers of an I/O-thread frame handler wait in pending_send while a send is active; without one, they
        are sent in the same step
    */
    DLLLOCAL int64 getWaitingBytes() const {
        return recv_queue_bytes.load() + (send_op && *pending_send ? static_cast<int64>(pending_send->size()) : 0);
    }

    //! Decides whether the operation goes on receiving, and sets @ref recv_stopped; the caller holds @ref m
    /** @return true if no more frames may be decoded now
    */
    DLLLOCAL bool checkReceiveStop();

    //! Decodes what is left in the decoder before the operation ends, if it had stopped receiving
    DLLLOCAL void decodeRest();

    //! Appends received data to the decoder, after discarding what @ref skip_bytes asks for
    DLLLOCAL void feedDecoder(const void* data, size_t len);

    //! Rejects the next frame on its header (issue #5878)
    /** A data frame whose declared length takes the message over the limit is rejected with 1009, and its payload
        is discarded as it arrives, so it is never buffered; an invalid length, a control frame over 125 bytes or a
        reserved opcode is a protocol error, rejected with 1002, after which everything received is discarded.

        @return true if a frame was rejected
    */
    DLLLOCAL bool rejectOversizedFrame(ExceptionSink* xsink);

    //! Current send inner operation (nullptr when not sending); guarded by @ref m
    SocketSendPollOperation* send_op = nullptr;

    //! Current recv inner operation (recreated each read cycle); guarded by @ref m
    SocketRecvDataPollOperation* recv_op = nullptr;

    std::atomic<WsState> ws_state {WsState::CONNECTED};
    //! True once the server's close frame was queued or the operation ended; read without a lock by
    //! checkDataSend()
    std::atomic<bool> closing{false};
    //! The close code: the client's once its close frame has arrived
    std::atomic<uint16_t> close_code {1000};
    //! The close reason: the client's once its close frame has arrived
    /** Written by threads that hold @ref m, with @ref error_lock held too (setCloseReason()); read with either lock
        held: other threads read it under @ref error_lock (getCloseReason(), getOutput())
    */
    std::string close_reason;
    bool close_sent = false;                //!< true once our close frame was queued
    bool close_received = false;            //!< true once the client's close frame arrived
    //! True once a close frame was put in the data to send; I/O thread only (see drainSendQueue())
    bool close_frame_queued = false;
    //! How long a close started by the server waits for the client's close frame (milliseconds, 0 = no wait)
    int64 close_timeout_ms = DefaultCloseTimeoutMs;
    //! When a close started by the server stops waiting for the client's close frame (monotonic us, 0 = not set)
    /** Set when the server's close frame has been written; in microseconds: a deadline in whole milliseconds, from a
        truncated clock reading, ended the wait up to a millisecond before the close timeout
    */
    int64 close_deadline_us = 0;
    size_t max_frame_size = WS_DEFAULT_MAX_FRAME_SIZE;

    //! Protects @ref error_info and @ref close_reason, which the thread driving the operation records and any thread
    //! reads
    /** A leaf lock: no other lock is taken and no Qore code runs while it is held
    */
    mutable QoreThreadLock error_lock;

    //! Error information (ref'd or nullptr); protected by @ref error_lock
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};

    //! Frame callback — invoked from onPollComplete() after frames are pushed to recv_queue
    ResolvedCallReferenceNode* frame_callback = nullptr;
    //! the run-time parse options of the code that set frame_callback, which it runs with (qore#6208); guarded by m
    /** A callback that is a call reference to builtin code sets no options of its own, and the callback worker that
        calls it has none
    */
    QoreThreadRuntimeParseOptions frame_callback_po;

    //! Optional I/O-thread frame handler — bypasses recv_queue entirely
    WsIoThreadFrameHandler* io_frame_handler = nullptr;

    //! The RSV bits that the negotiated extensions define, as in WsFrame::rsv; a data frame with another RSV bit set
    //! fails the connection with 1002 (RFC 6455 section 5.2)
    uint8_t extension_rsv_mask = 0;

    //! Send timeout in milliseconds (0 = no timeout)
    int64 send_timeout_ms = 0;

    //! Timestamp of the last progress of the current send operation (milliseconds, monotonic clock; see monotonicMs())
    /** The send timeout bounds the time without progress, not the time of the send (qore#7280, as qore#7252 on HTTP/2
        and HTTP/3): a peer that is taking a large message is not cut off.  0: no send operation.
    */
    int64 send_op_start_ms = 0;

    //! The bytes of the send operations that have ended
    int64 send_bytes_done = 0;

    //! The bytes that the peer has acknowledged, as last seen
    int64 send_delivered_last = 0;

    //! True if the send timeout is a default that allows for a progress step at the minimum rate
    bool send_timeout_scaled = false;

    //! The shortest time between samples of the peer's progress from sends that did not wait, in milliseconds
    static constexpr int64 SendRateSampleMs = 100;

    //! True if the current send has waited for the peer
    bool send_op_waited = false;

    //! The time of the last sample of the peer's progress
    int64 send_rate_sample_ms = 0;

    //! True if the wait of the send that just ended used up the peer's credit
    bool send_rate_below = false;

    //! The minimum rate of the peer while a send waits for it, over a window kept across the sends (qore#7280)
    SendRateWindow send_rate;

    //! Number of frames pushed during the current continuePoll() cycle
    int frames_pushed_in_cycle = 0;

    //! Heartbeat interval in milliseconds (0 = disabled)
    int64 heartbeat_interval_ms = 0;

    //! Idle timeout in milliseconds (0 = disabled); the connection is closed if no recv activity for this interval
    int64 idle_timeout_ms = 0;

    //! Returns the time of the monotonic clock in milliseconds, at least 1, for the heartbeat, idle and send timers
    /** The timers measure intervals, which a step of the system clock must not change: a step forward closed idle
        connections at once, and a step back suppressed the heartbeat and the idle close for the size of the step.
        Never 0, as 0 marks a timestamp that is not set.
    */
    DLLLOCAL static int64 monotonicMs() {
        int64 ms = q_clock_getmicros_monotonic() / 1000;
        return ms > 0 ? ms : 1;
    }

    //! Timestamp of last recv activity (milliseconds, monotonic clock; see monotonicMs())
    int64 last_recv_activity_ms = 0;

    //! Timestamp of last PING frame sent (milliseconds, monotonic clock; see monotonicMs())
    /** Tracked separately from last_recv_activity_ms so outgoing PINGs do
        not mask peer silence on the recv side.
    */
    int64 last_ping_sent_ms = 0;

    //! Pending send data — pre-encoded frame bytes ready to send
    /** Populated from send_queue when no send_op is active.
        Multiple queued frames are concatenated to reduce syscalls.
    */
    SimpleRefHolder<BinaryNode> pending_send;

    //! The encoded PONG frame for the last PING received while a write is active; guarded by @ref m
    /** Only the most recent of the PINGs received during a write is answered (RFC 6455 section 5.5.3); without an
        active write, each PING is answered in the step that received it
    */
    SimpleRefHolder<BinaryNode> pending_pong;

    //! Process the complete frames in the decoder buffer
    /** Decodes frames, handles control frames (ping/pong/close),
        pushes data frames to recv_queue.  Stops when enough data waits to be processed (see checkReceiveStop());
        the rest stays in the decoder.
        @param xsink exception sink
    */
    DLLLOCAL void processDecodedFrames(ExceptionSink* xsink);

    //! Handles a single decoded frame
    /** @param frame the decoded WebSocket frame
        @param xsink exception sink
    */
    DLLLOCAL void handleFrame(const WsFrame& frame, ExceptionSink* xsink);

    //! Sends or keeps the answer to a PING; takes the reference
    DLLLOCAL void answerPing(BinaryNode* pong);

    //! Pushes a frame info hash to recv_queue
    /** @param type frame type string ("text", "binary", "ping", "pong", "close")
        @param data the payload (ref transferred to hash)
        @param rsv the RSV bits from the frame header
        @param xsink exception sink
    */
    DLLLOCAL void pushRecvFrame(const char* type, AbstractQoreNode* data, uint8_t rsv, ExceptionSink* xsink);

    //! Pushes a close frame info hash to recv_queue
    /** @param code the close code
        @param reason the close reason
        @param xsink exception sink
    */
    DLLLOCAL void pushRecvCloseFrame(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Adds an encoded frame to send_queue and its size to send_queue_bytes; takes the reference
    DLLLOCAL void pushSendFrame(BinaryNode* frame, ExceptionSink* xsink);

    //! Drains send_queue and concatenates into pending_send
    /** @param xsink exception sink
    */
    DLLLOCAL void drainSendQueue(ExceptionSink* xsink);

    //! Releases the current send inner operation
    /** @param xsink exception sink
    */
    DLLLOCAL void releaseSendOp(ExceptionSink* xsink);

    //! Releases the current recv inner operation
    /** @param xsink exception sink
    */
    DLLLOCAL void releaseRecvOp(ExceptionSink* xsink);

    //! Creates a new recv inner operation for the next read cycle
    /** @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int startRecvOp(ExceptionSink* xsink);

    //! Creates a send inner operation from pending_send data
    /** @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int startSendOp(ExceptionSink* xsink);

    //! Sets error state and stores exception info
    /** @param xsink exception sink containing the error
    */
    DLLLOCAL void setError(ExceptionSink* xsink);

    //! Transitions to CLOSED state with the given code and reason
    /** @param code the close code
        @param reason the close reason, or nullptr to keep the stored one
    */
    DLLLOCAL void setClosed(uint16_t code, const char* reason);

    //! Sets the state of the operation; every change of the state is made with this method
    /** Data frames are refused once the operation has ended; a close frame received from the client does not refuse
        them, as the answers to the messages received before it are sent before the server's close frame
    */
    DLLLOCAL void setWsStateValue(WsState s) {
        ws_state = s;
        if (s == WsState::CLOSED || s == WsState::ERROR) {
            closing.store(true, std::memory_order_release);
        }
    }

    //! Ends the close handshake when it is complete, the connection is lost, or the close deadline has passed
    /** Starts the close deadline when the server's close frame has been written.

        @return -1 if the operation ended, 0 if not
    */
    DLLLOCAL int checkClosing(ExceptionSink* xsink);

    //! Returns true while a close started by the server waits for the client's close frame
    /** The close handshake ends when the client's close frame arrives (RFC 6455 section 5.5.1), when the connection
        is lost, or at the close deadline.
    */
    DLLLOCAL bool waitsForPeerClose() const {
        return ws_state == WsState::CLOSING && close_sent && !close_received;
    }
};

DLLLOCAL QoreClass* initHttpWebSocketPollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTPWEBSOCKETPOLLOPERATIONBASE_H
