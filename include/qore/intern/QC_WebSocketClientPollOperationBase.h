/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_WebSocketClientPollOperationBase.h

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

#ifndef _QORE_CLASS_WEBSOCKETCLIENTPOLLOPERATIONBASE_H

#define _QORE_CLASS_WEBSOCKETCLIENTPOLLOPERATIONBASE_H

#include <qore/Qore.h>
#include "qore/SocketPollOperationBase.h"
#include "qore/SocketPollOperation.h"
#include "qore/QoreSocketObject.h"
#include "qore/QoreCounter.h"
#include "qore/QoreQueue.h"
#include "qore/QoreThreadLock.h"
#include "qore/WebSocketFrameCodec.h"
#include "qore/intern/QorePollOperationValues.h"

#include <atomic>

//! C++ private data for WebSocketClientPollOperationBase
/** Core WebSocket CLIENT frame I/O state machine in pure C++, enabling the
    AsyncIoController I/O thread to drive the poll without Qore interpreter
    overhead.

    Key differences from the server-side HttpWebSocketPollOperationBase:
    - ALL outgoing frames use client masking (RFC 6455 Section 5.3)
    - RSV bits are included in recv_queue frame hashes for extension processing
    - The RSV bits of every data frame are checked against those of the negotiated extensions
      (setExtensionRsvMask()); the extensions see the RSV bits of the first frame of a message only (qore#6810)

    The C++ base handles the HTTP/1.1 hot path:
    - Read from socket -> decode frames via WebSocketFrameDecoder/Reassembler
    - Push decoded frames to recv_queue as QoreHashNode entries (with RSV bits)
    - Dequeue pre-encoded frame data from send_queue -> send via inner op
    - Auto ping/pong (pong sent automatically on ping, WITH client masking)
    - Close handshake (echo close frame if not initiated, WITH client masking)

    State machine: CONNECTED -> CLOSING -> CLOSED / ERROR

    Thread safety:
    - continuePoll() runs on the I/O thread only
    - queueSend* methods push to send_queue (thread-safe Queue)
    - getReceivedFrame/hasReceivedFrames read from recv_queue (thread-safe Queue)

    The Qore wrapper (WebSocketClientPollOperation) adds:
    - Extension transforms (incoming/outgoing)
    - H2/H3 transport (bypasses C++ continuePoll for non-H1 transports)
    - Raw frame callback
    - on_poll_complete callback via worker dispatch

    @since %Qore 3.0
*/
class WebSocketClientPollOperationPriv : public SocketPollOperationBase, public QorePollOperationValues {
public:
    //! WebSocket connection states
    enum class WsState {
        CONNECTED,  //!< WebSocket connection is active
        CLOSING,    //!< Close handshake in progress
        CLOSED,     //!< Connection cleanly closed
        ERROR       //!< Fatal error occurred
    };

    //! How long a close started by the client waits for the server's close frame by default (milliseconds)
    static constexpr int64 DefaultCloseTimeoutMs = 15000;

    //! Creates the WebSocket client poll operation
    /** @param self the QoreObject wrapping this private data
        @param sock the WebSocket socket (ref'd, ownership transferred)
        @param recv_queue the Queue for pushing received frames (ref'd, ownership transferred)
        @param recv_queue_obj the QoreObject wrapping recv_queue (ref'd for DGC)
        @param send_queue the Queue for dequeuing frames to send (ref'd, ownership transferred)
        @param send_queue_obj the QoreObject wrapping send_queue (ref'd for DGC)
    */
    DLLLOCAL WebSocketClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
        Queue* recv_queue, QoreObject* recv_queue_obj,
        Queue* send_queue, QoreObject* send_queue_obj, size_t max_message_size);

    DLLLOCAL ~WebSocketClientPollOperationPriv();

    //! Returns true when the connection is closed or in error
    DLLLOCAL bool goalReached() const override;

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
        AutoLocker al(close_lock);
        return close_code;
    }

    //! Returns the close code and reason as one pair; any thread
    DLLLOCAL void getCloseInfo(uint16_t& code, std::string& reason) const {
        AutoLocker al(close_lock);
        code = close_code;
        reason = close_reason;
    }

    //! Returns a copy of the WebSocket close reason; any thread
    DLLLOCAL std::string getCloseReason() const {
        AutoLocker al(close_lock);
        return close_reason;
    }

    //! Returns the current state as a string
    /** A close requested with requestClose() is reported as \c "closing" from the call on, although the thread that
        drives the operation only starts it in the operation's next step.
    */
    DLLLOCAL const char* getWsState() const {
        if (ws_state == WsState::CONNECTED && close_requested.load(std::memory_order_acquire)) {
            return "closing";
        }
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

    //! Sets whether extensions are active
    /** With extensions active and no mask set with setExtensionRsvMask(), every RSV bit of a data frame is accepted
        in C++ (the Qore wrapper handles extension-specific RSV validation).
        RSV bits are always included in recv_queue frame hashes.
    */
    DLLLOCAL void setHasExtensions(bool val) {
        extension_rsv_mask = val ? 0x07 : 0;
    }

    //! Sets the RSV bits that the negotiated extensions define (qore#6810)
    /** A data frame with another RSV bit set, a continuation frame included, fails the connection with 1002 (RFC 6455
        section 5.2)

        @param mask the RSV bits as in WsFrame::rsv (bit 2 = RSV1, bit 1 = RSV2, bit 0 = RSV3)
    */
    DLLLOCAL void setExtensionRsvMask(uint8_t mask) {
        extension_rsv_mask = mask & 0x07;
    }

    //! Queues a text frame for sending with client masking (thread-safe)
    /** @param text the UTF-8 text to send
        @param xsink exception sink
    */
    DLLLOCAL void queueSendText(const QoreStringNode* text, ExceptionSink* xsink);

    //! Queues a binary frame for sending with client masking (thread-safe)
    /** @param data the binary data to send
        @param xsink exception sink
    */
    DLLLOCAL void queueSendBinary(const BinaryNode* data, ExceptionSink* xsink);

    //! Queues a ping frame for sending with client masking (thread-safe)
    /** @param data optional ping payload
        @param xsink exception sink
    */
    DLLLOCAL void queueSendPing(const BinaryNode* data, ExceptionSink* xsink);

    //! Queues a pre-encoded frame for sending (thread-safe)
    /** Used by the Qore wrapper for extension-transformed frames that
        are already encoded with masking.
        @param frame_data the pre-encoded frame bytes (ref taken)
        @param xsink exception sink
    */
    DLLLOCAL void queueSendRaw(BinaryNode* frame_data, ExceptionSink* xsink);

    //! Requests the close handshake from any thread (thread-safe)
    /** The request is queued with the frames to send: the thread that drives the operation starts the close
        handshake when it reaches the request in its next step, so the close frame follows the frames queued before
        it.  The close code and reason, the close frame and the \c CLOSING state are set by that thread only, as the
        operation's step reads and changes them without a lock.

        A request made when the operation is already closing or closed is ignored.

        @param code the close code
        @param reason the close reason string
        @param xsink exception sink
    */
    DLLLOCAL void requestClose(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Waits until the close frame of a close in progress has been written to the socket, or the operation has ended
    /** The frame is written by the I/O thread, so the wait needs no callback worker; not for the I/O thread.  The wait
        can be cancelled.

        @param timeout_ms the longest time to wait in milliseconds; 0 or less: does not wait
        @param xsink exception sink

        @return 0 if there is nothing (more) to wait for, 1 at the timeout, -1 if an exception was raised
    */
    DLLLOCAL int waitCloseSent(int timeout_ms, ExceptionSink* xsink);

    //! Raises WEBSOCKET-CLOSING-ERROR once the close handshake has started or the operation has ended
    /** No data frame may be sent after a close frame (RFC 6455 section 5.5.1); can be called from any thread

        @return 0 if a data frame can be queued, -1 if an exception was raised
    */
    DLLLOCAL int checkDataSend(ExceptionSink* xsink) const;

    //! Starts the close handshake with client masking from the thread that drives the operation
    /** Only called from the operation's step (continuePoll()); other threads use requestClose().

        @param code the close code
        @param reason the close reason string
        @param xsink exception sink
    */
    DLLLOCAL void queueSendClose(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Returns the next received frame from recv_queue (non-blocking)
    /** @param xsink exception sink
        @return the frame hash or QoreValue() if none available
    */
    DLLLOCAL QoreValue getReceivedFrame(ExceptionSink* xsink);

    //! Returns the next received frame from recv_queue (blocking with timeout)
    /** @param timeout_ms timeout in milliseconds (-1 = non-blocking, 0 = wait forever)
        @param xsink exception sink
        @return the frame hash or QoreValue() if timed out
    */
    DLLLOCAL QoreValue getReceivedFrameBlocking(int timeout_ms, ExceptionSink* xsink);

    //! Returns true if recv_queue has frames available
    DLLLOCAL bool hasReceivedFrames() const {
        return !recv_queue->empty();
    }

    //! Returns the number of frames in the recv queue
    DLLLOCAL int getRecvQueueSize() const {
        return recv_queue->size();
    }

    //! Returns the number of frames pushed during the last continuePoll cycle and resets the counter
    /** Called by the AsyncIoController after continuePoll via the generic
        getAndClearItemsPushed() virtual to determine whether an onPollComplete
        notification should be dispatched.
        @return the number of frames pushed since the last call
    */
    DLLLOCAL int getAndClearItemsPushed() override {
        return frames_pushed_in_cycle.exchange(0);
    }

    //! Sets the heartbeat interval in milliseconds (0 = disabled)
    /** When set, a PING frame is sent automatically when no data has been
        received for this many milliseconds.  The poll_timeout_ms field in
        the continuePoll result ensures the controller wakes at the deadline.
        @param ms heartbeat interval (0 = disabled)
    */
    DLLLOCAL void setHeartbeat(int64 ms) {
        heartbeat_interval_ms = ms;
        if (ms > 0 && last_recv_activity_ms == 0) {
            last_recv_activity_ms = monotonicMs();
        }
    }

    //! Sets the idle timeout in milliseconds (0 = disabled)
    /** When set and no data has been received for this many milliseconds,
        the client closes the connection with code WSCC_GoingAway and
        reason "idle-timeout".  Used in combination with setHeartbeat() to
        detect dead peers that silently stopped responding to PINGs.
        @param ms idle timeout (0 = disabled)
    */
    DLLLOCAL void setIdleTimeout(int64 ms) {
        idle_timeout_ms = ms;
        if (ms > 0 && last_recv_activity_ms == 0) {
            last_recv_activity_ms = monotonicMs();
        }
    }

    //! Sets how long a close started by the client waits for the server's close frame (0 = no bound)
    /** Applies to a close handshake started after the call.  When the server's close frame does not arrive in
        time, the operation ends closed with code 1006 and the reason \c "close handshake timed out".

        @param ms the time to wait in milliseconds (0 = wait until the server's close frame arrives or the
        connection is lost)
    */
    DLLLOCAL void setCloseTimeout(int64 ms) {
        close_timeout_ms = ms > 0 ? ms : 0;
    }

    //! Returns the cause tag if the client initiated the close (e.g. "idle-timeout")
    //! Returns the reason tag of a close that the client started, or an empty string; can be called from any thread
    DLLLOCAL const char* getCloseCause() const {
        return close_cause.load(std::memory_order_acquire);
    }

    //! Releases all internal references
    DLLLOCAL void cleanup(ExceptionSink* xsink);

    //! Gives the values that the operation holds to the registration checks (qore#9868)
    /** Can be called from any thread; it never waits for the I/O thread, which holds the locks taken here only to change
        what they protect
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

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

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    QoreSocketObject* sock;                 //!< ref'd WebSocket socket
    Queue* recv_queue;                      //!< ref'd, for pushing received frames
    QoreObject* recv_queue_obj;             //!< ref'd QoreObject wrapping recv_queue (for DGC)
    Queue* send_queue;                      //!< ref'd, for dequeuing frames to send
    QoreObject* send_queue_obj;             //!< ref'd QoreObject wrapping send_queue (for DGC)

    WebSocketFrameDecoder decoder;          //!< stateful frame decoder
    WebSocketFrameReassembler reassembler;  //!< fragment reassembler
    //! the size of the fragments received of the message being reassembled, checked against the maximum frame size
    //! as they arrive (issue #5861)
    size_t fragment_bytes = 0;

    //! the bytes still to discard of a frame rejected on its header (issue #5878); the maximum value discards all that
    //! arrives, after a protocol error or the server's close frame
    uint64_t skip_bytes = 0;

    //! set when the peer sent a frame that is a protocol error: once the close frame is written, the connection ends
    //! with 1002 without waiting for the peer's close, which cannot be read any more (issue #5878); also when the
    //! peer's close frame is not valid, with 1002 or 1007 (qore#6755)
    bool protocol_failed = false;
    //! the close code of the protocol error
    uint16_t protocol_code = WSCC_ProtocolError;
    //! the reason of the protocol error
    std::string protocol_reason;

    //! Rejects the message being received: discards what was received of it, and starts closing with the code given
    /** Data frames are discarded from then on, whether or not the close frame could be queued (issue #5878)
    */
    DLLLOCAL void rejectMessage(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Checks a received text message: returns true if it is valid UTF-8 or compressed, otherwise rejects it with
    //! 1007 (qore#6604)
    DLLLOCAL bool checkText(const void* data, size_t len, uint8_t rsv, ExceptionSink* xsink);

    //! Ends the operation for a lost connection: with 1006, or with the protocol error that the client closed for
    DLLLOCAL void endConnectionLost(const char* reason, ExceptionSink* xsink);

    //! Appends received data to the decoder, after discarding the rest of a frame rejected on its header
    DLLLOCAL void feedDecoder(const void* data, size_t len);

    //! Rejects the next frame on its header (issue #5878)
    /** A data frame whose declared length takes the message over the limit is rejected with 1009, and its payload
        is discarded as it arrives, so it is never buffered; an invalid length, a control frame over 125 bytes or a
        reserved opcode is a protocol error, rejected with 1002, after which everything received is discarded.

        @return true if a frame was rejected
    */
    DLLLOCAL bool rejectOversizedFrame(ExceptionSink* xsink);

    //! Current send inner operation (nullptr when not sending)
    SocketSendPollOperation* send_op = nullptr;

    //! Current recv inner operation (recreated each read cycle)
    SocketRecvDataPollOperation* recv_op = nullptr;

    std::atomic<WsState> ws_state {WsState::CONNECTED};
    //! True once the operation left the connected state; read without a lock by checkDataSend()
    std::atomic<bool> closing{false};
    //! True once a close frame was put in the data to send; I/O thread only (see drainSendQueue())
    bool close_frame_queued = false;
    //! Zero once the close frame was written or the operation ended; see waitCloseSent()
    QoreCounter close_sent_counter{1};
    //! True once @ref close_sent_counter was decremented: it is done once, by any thread
    std::atomic<bool> close_sent_marked{false};
    //! True once requestClose() has queued a close request; read without a lock by getWsState()
    std::atomic<bool> close_requested{false};
    //! The close code: the server's once its close frame has arrived
    std::atomic<uint16_t> close_code {1000};
    //! The close reason: the server's once its close frame has arrived
    std::string close_reason;

    //! Protects @ref close_reason (and makes the close code and reason one change) and @ref close_info_final
    /** abort() runs on any thread (the Qore-level abort() method, or a timeout's worker abort) and sets the close
        code and reason, as the I/O thread and the threads that request a close do; the reason is read by any thread
        (getCloseReason()).
    */
    mutable QoreThreadLock close_lock;

    //! Set by abort(): the close code and reason of the abort are kept (see setCloseInfo())
    bool close_info_final = false;

    //! Protects the @ref send_op and @ref recv_op pointers
    /** The I/O thread creates, runs and releases the operations, and reads them without the lock; abort() runs on
        any thread and aborts them with a reference taken under the lock, so the I/O thread writes the pointers with
        the lock held and nulls them before it releases them (see releaseSendOp()).  abort() does not release them:
        the I/O thread may be running them.
    */
    mutable QoreThreadLock op_lock;

    //! Sets the close code and the reason (@a reason nullptr keeps the reason), unless an abort() set them
    /** @param final true for abort(): its close code and reason are kept
    */
    DLLLOCAL void setCloseInfo(uint16_t code, const char* reason, bool final = false);
    bool close_initiated = false;           //!< true if we initiated the close handshake
    //! true if the operation started the close itself because of an error (for example a message that is too big),
    //! not because the application asked for it (issue #5861)
    bool close_for_error = false;
    //! How long a close started by the client waits for the server's close frame (milliseconds, 0 = no bound)
    int64 close_timeout_ms = DefaultCloseTimeoutMs;
    //! When a close started by the client stops waiting for the server's close frame (monotonic us, 0 = never)
    /** In microseconds: a deadline in whole milliseconds, from a truncated clock reading, ended the wait up to a
        millisecond before the close timeout
    */
    int64 close_deadline_us = 0;
    //! the RSV bits that the negotiated extensions define, as in WsFrame::rsv; another RSV bit on a data frame fails
    //! the connection
    uint8_t extension_rsv_mask = 0;
    const size_t max_frame_size;

    //! Number of frames pushed to recv_queue during the current continuePoll cycle
    /** Reset at the start of each continuePoll; incremented in pushRecvFrame.
        Read by the controller via getAndClearFramesPushed() to dispatch notifications.
    */
    //! atomic: abort() pushes a frame from any thread
    std::atomic<int> frames_pushed_in_cycle{0};

    //! Heartbeat ping interval (milliseconds, 0 = disabled)
    /** When positive and the connection is idle (no data received for this
        many milliseconds), a PING frame is sent automatically.  Mirrors the
        server-side HttpWebSocketPollOperationBase heartbeat timer.
    */
    int64 heartbeat_interval_ms = 0;

    //! Returns the time of the monotonic clock in milliseconds, at least 1, for the heartbeat, idle and send timers
    /** The timers measure intervals, which a step of the system clock must not change: a step forward closed idle
        connections at once, and a step back suppressed the heartbeat and the idle close for the size of the step.
        Never 0, as 0 marks a timestamp that is not set.
    */
    DLLLOCAL static int64 monotonicMs() {
        int64 ms = q_clock_getmicros_monotonic() / 1000;
        return ms > 0 ? ms : 1;
    }

    //! Timestamp of last received data (milliseconds, monotonic clock; see monotonicMs())
    int64 last_recv_activity_ms = 0;

    //! Timestamp of last PING frame sent (milliseconds, monotonic clock; see monotonicMs())
    /** Tracked separately from last_recv_activity_ms so outgoing PINGs do
        not mask peer silence — idle-timeout detection relies on
        last_recv_activity_ms reflecting real incoming traffic only.
    */
    int64 last_ping_sent_ms = 0;

    //! Idle timeout in milliseconds (0 = disabled)
    int64 idle_timeout_ms = 0;

    //! True once we have queued the close-on-idle frame (prevents re-entry)
    bool closed_on_idle = false;

    //! Reason tag for client-initiated close (e.g. "idle-timeout"), surfaced to observers
    /** A string literal: set by the thread that drives the operation and read by any thread (getCloseCause())
    */
    std::atomic<const char*> close_cause{""};

    //! Protects @ref error_info, which the thread driving the operation records and any thread reads
    /** A leaf lock: no other lock is taken and no Qore code runs while it is held
    */
    mutable QoreThreadLock error_lock;

    //! Error information (ref'd or nullptr); protected by @ref error_lock
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};

    //! Pending send data — pre-encoded frame bytes ready to send
    /** Populated from send_queue when no send_op is active.
        Multiple queued frames are concatenated to reduce syscalls.
    */
    SimpleRefHolder<BinaryNode> pending_send;

    //! Starts the close handshake requested by a close request taken from the send queue
    /** The request is ignored when the operation is already closing or closed.

        @param request the close request queued by requestClose()
        @param xsink exception sink
    */
    DLLLOCAL void applyCloseRequest(const QoreHashNode* request, ExceptionSink* xsink);

    //! Sets the state of the operation; every change of the state is made with this method
    /** WsState::CLOSED and WsState::ERROR are final: abort() runs on any thread (the Qore-level abort() method, or a
        worker dispatched by the I/O controller for a timeout) and sets WsState::CLOSED without a lock, while the I/O
        thread and the threads that request a close check the state and then set the next one.  A compare-exchange
        that never leaves a final state keeps an abort() made between the check and the store, after which the
        aborted operation would go on with a close handshake, or end again with an error or another close (e.g. when
        abort() closed the socket under a send or receive operation in progress).  The first final state is kept.

        @param s the new state
        @param site where the state is set, for the debug hook (see PollStateCloseHook), or nullptr

        @return true if the state was set, false if the operation had ended
    */
    DLLLOCAL bool setWsStateValue(WsState s, const char* site = nullptr);

    //! Wakes the threads in waitCloseSent(); any thread, any number of calls
    DLLLOCAL void markCloseSent() {
        if (!close_sent_marked.exchange(true, std::memory_order_acq_rel)) {
            ExceptionSink xsink;
            close_sent_counter.dec(&xsink);
            assert(!xsink);
        }
    }

    //! Returns true while a close started by the client waits for the server's close frame
    /** The close handshake ends when the server's close frame arrives (RFC 6455 section 5.5.1), when the
        connection is lost, or at the close deadline.
    */
    DLLLOCAL bool waitsForPeerClose() const {
        return ws_state == WsState::CLOSING && close_initiated;
    }

    //! Sets the close deadline of a close started by the client
    DLLLOCAL void startCloseWait() {
        close_deadline_us = close_timeout_ms ? q_clock_getmicros_monotonic() + close_timeout_ms * 1000 : 0;
    }

    //! Ends the operation closed without a close frame from the server, and reports it as a "closed" message
    /** @param code the close code reported (1006 when the server's close frame did not arrive)
        @param reason the close reason reported
        @param xsink exception sink
    */
    DLLLOCAL void endClosed(uint16_t code, const char* reason, ExceptionSink* xsink);

    //! Process all complete frames in the decoder buffer
    /** Decodes frames, handles control frames (ping/pong/close),
        pushes data frames to recv_queue.
        @param xsink exception sink
    */
    DLLLOCAL void processDecodedFrames(ExceptionSink* xsink);

    //! Handles a single decoded frame
    /** @param frame the decoded WebSocket frame
        @param xsink exception sink
    */
    DLLLOCAL void handleFrame(const WsFrame& frame, ExceptionSink* xsink);

    //! Pushes a frame info hash to recv_queue with RSV bits
    /** @param type frame type string ("text", "binary", "ping", "pong", "close")
        @param data the payload (ref transferred to hash)
        @param rsv the RSV bits from the frame
        @param xsink exception sink
    */
    DLLLOCAL void pushRecvFrame(const char* type, AbstractQoreNode* data, uint8_t rsv,
        ExceptionSink* xsink);

    //! Pushes a close frame info hash to recv_queue
    /** @param code the close code
        @param reason the close reason
        @param xsink exception sink
    */
    DLLLOCAL void pushRecvCloseFrame(uint16_t code, const char* reason, ExceptionSink* xsink);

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
    DLLLOCAL bool setClosed(uint16_t code, const char* reason);
};

DLLLOCAL QoreClass* initWebSocketClientPollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_WEBSOCKETCLIENTPOLLOPERATIONBASE_H
