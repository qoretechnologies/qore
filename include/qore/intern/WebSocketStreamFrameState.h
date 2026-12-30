/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    WebSocketStreamFrameState.h

    Qore Programming Language

    Copyright 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_WEBSOCKETSTREAMFRAMESTATE_H
#define _QORE_WEBSOCKETSTREAMFRAMESTATE_H

#include <qore/WebSocketFrameCodec.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

class Queue;
class QoreConsumeHook;
class QoreQueueRoomListener;
class QueueItemConsumeHook;

//! Per-stream WebSocket frame decode/reassemble/dispatch state machine
/** Designed to be driven from the I/O thread of a multiplexed transport
    (HTTP/2 over TCP, HTTP/3 over QUIC) that delivers raw tunnel bytes for
    one extended-CONNECT WebSocket stream.  The caller feeds bytes in via
    feedData() and:

    - Decoded data frames (text/binary) are reassembled from fragments and
      pushed to the caller-supplied `msg_queue` as Qore `BinaryNode`s,
      one Queue entry per **complete** WebSocket message.
    - Control frames (ping/pong/close) are handled automatically:
      - ping  -> pong response encoded and handed to the caller via the
        send callback, then a "ping" notification is pushed to msg_queue
        so the handler can observe pings if it cares.
      - pong  -> pushed to msg_queue as a "pong" notification.
      - close -> close notification pushed to msg_queue; the caller is
        responsible for initiating the close echo on the transport.
        Data that follows the close frame is ignored (RFC 6455 section
        5.5.1): it counts as consumed, and nothing is made of it.
    - All frame-size limits, protocol-violation checks and UTF-8 validation
      happen in pure C++.
    - No Qore interpreter reentry from feedData(): the msg_queue push is
      the only Qore call (Queue is thread-safe) and all encoding is
      pre-computed BinaryNode bytes.

    The send callback exists so control-frame responses (pong/close-echo)
    can be shipped in the same I/O-thread cycle as the recv that triggered
    them, avoiding a round-trip through the worker pool.

    Back-pressure: msg_queue is ordinarily **unbounded**; the caller is
    expected to police memory via `setMaxMessageSize()` (frame-size limit,
    enforced during reassembly) and by applying transport-level flow
    control (e.g. skipping `ngtcp2_conn_extend_max_stream_offset()` when
    the Queue is full) outside this class.

    Thread safety:
    - feedData(), processPending(), and all state accessors are intended
      to run on the I/O thread only.  They are NOT re-entrant.  A caller
      that feeds the last data of a stream on another thread excludes the
      I/O thread with the lock of its registration; debug builds assert
      that no call of feedData() starts before the last one has ended.
    - msg_queue is a thread-safe Qore Queue; the consumer drains it from
      any thread.
    - The send callback is invoked synchronously from feedData()/
      processPending() on the I/O thread; the caller must be prepared
      to send (or enqueue for later send) without blocking.

    @since %Qore 3.0
*/
class WebSocketStreamFrameState {
public:
    //! Callback type for outgoing encoded frame bytes
    /** The callback takes ownership of the BinaryNode reference and must
        deref it after shipping the bytes (or queuing them for later send).
    */
    using SendCallback = std::function<void(BinaryNode* /* frame_bytes */)>;

    //! Callback type for the end of the connection by the peer
    using PeerEndCallback = std::function<void()>;

    //! Message kinds pushed to msg_queue as type tag
    enum class MessageKind {
        Text,        //!< complete text message (BinaryNode payload, UTF-8)
        Binary,      //!< complete binary message (BinaryNode payload)
        Ping,        //!< ping received (BinaryNode payload, may be empty)
        Pong,        //!< pong received (BinaryNode payload, may be empty)
        Close,       //!< close frame received (code in close_code, reason in close_reason)
        Error,       //!< protocol violation; stream should be closed
    };

    //! Creates a new frame state
    /** @param msg_queue the Queue to push completed messages to (ref
            not taken here — caller owns and ensures lifetime).
        @param send_cb  callback invoked for pong / close-echo outgoing frames.
        @param is_server true for server-side (we receive masked frames from
            client, send unmasked to client); false for client-side.
    */
    DLLLOCAL WebSocketStreamFrameState(Queue* msg_queue, SendCallback send_cb, bool is_server);
    DLLLOCAL ~WebSocketStreamFrameState();

    //! Sets the code called when the peer has ended the connection
    /** Called after the message about it was pushed to the queue: for the peer's close frame, for an error in its
        frames, and for the end of its stream (see pushCloseSentinel() and notifyPeerEnd()); it can be
        called more than once.  Called on the thread that feeds the data, which can hold locks of the transport, so it
        must not take them or block.

        Must be set before any data is fed.
    */
    DLLLOCAL void setPeerEndCallback(PeerEndCallback cb) {
        peer_end_cb = std::move(cb);
    }

    //! Feeds raw stream bytes (decoded H2/H3 DATA payload) into the state machine
    /** Pushes any newly-completed messages to msg_queue and invokes the send
        callback for any control-frame responses that must be sent.

        @param data pointer to received bytes (not retained)
        @param len  number of bytes
        @return number of messages pushed to msg_queue during this call
                (useful for dispatch-notification counters)
    */
    DLLLOCAL int feedData(const void* data, size_t len);

    //! Ends the sending: control frames received from now on are not answered
    /** Called before the data left of a stream whose connection has ended is decoded: the messages are still pushed to
        msg_queue.  Subject to the same exclusion as feedData().
    */
    DLLLOCAL void endSending() {
        send_cb = nullptr;
    }

    //! Returns and clears the messages-pushed counter
    /** For integration with AsyncIoController's `getAndClearItemsPushed()`
        dispatch path (mirrors HttpWebSocketPollOperationPriv).
    */
    DLLLOCAL int getAndClearMessagesPushed();

    //! Returns true if the remote peer has sent a CLOSE frame
    DLLLOCAL bool peerClosed() const { return peer_closed; }

    //! Close code from the peer's CLOSE frame (only valid after peerClosed())
    DLLLOCAL uint16_t getCloseCode() const { return close_code; }

    //! Close reason from the peer's CLOSE frame
    DLLLOCAL const std::string& getCloseReason() const { return close_reason; }

    //! Returns true if an unrecoverable protocol error has been observed
    DLLLOCAL bool hasError() const { return error_state; }

    //! Error message (only valid after hasError())
    DLLLOCAL const std::string& getErrorMessage() const { return error_msg; }

    //! Sets the maximum per-message (post-reassembly) payload size in bytes
    /** Defaults to @ref WS_DEFAULT_MAX_FRAME_SIZE.  When exceeded, the
        state machine transitions to error and sends a close with code 1009.
    */
    DLLLOCAL void setMaxMessageSize(size_t size) {
        message_limit.store(size ? size : WS_DEFAULT_MAX_FRAME_SIZE, std::memory_order_relaxed);
    }

    //! Encodes and enqueues (via send callback) a text message from the caller
    /** Thread-safe: uses the send callback which the caller must make
        thread-safe on their side.
    */
    DLLLOCAL void sendText(const char* text, size_t len);

    //! Encodes and enqueues a binary message from the caller
    DLLLOCAL void sendBinary(const void* data, size_t len);

    //! Encodes and enqueues a ping from the caller
    DLLLOCAL void sendPing(const void* data, size_t len);

    //! Encodes and enqueues a close handshake initiation from the caller
    /** After calling this, further sends are suppressed and incoming
        frames will be processed until the peer's CLOSE is received.
    */
    DLLLOCAL void sendClose(uint16_t code, const char* reason);

    //! Records that the application sent its close frame on the stream itself
    /** The frame state then sends no close frame of its own when it fails the connection later with an error (an
        endpoint sends one close frame, RFC 6455 section 5.5.1).

        @return true if the close is recorded now (the caller sends its close frame), false if the frame state sent
        a close frame before (the caller sends none)
    */
    DLLLOCAL bool markCloseSent() {
        if (close_sent) {
            return false;
        }
        close_sent = true;
        return true;
    }

    //! Pushes a NOTHING sentinel to msg_queue to signal transport close
    /** Called from the transport layer (e.g. QuicSession::streamCloseCallback)
        when the underlying stream is torn down before a proper WebSocket
        close handshake completed.  The handler uses the sentinel to detect
        stream termination alongside the normal "close" message kind.

        @param after_data true if the peer ended the stream itself (END_STREAM or FIN): while decoding waits for the
        handler to take a message (see setMessageBound()), the end is only noted, the frames that wait are decoded as
        the handler takes messages (resume()), with the bound on their number, and the end follows the last of them;
        false if the stream was reset or its connection ended: the frames that wait are dropped, and their data counts
        as consumed

        @return true if the end was pushed (now or before), false if it waits for the frames before it; the transport
        keeps the frame state registered then, resumes it, and releases it once isEnded() is true
    */
    DLLLOCAL bool pushCloseSentinel(bool after_data = false);

    //! Records, for the tests, that the peer ended the stream while decoding waits for the handler to take a message
    /** For a transport that keeps the frame state registered without pushCloseSentinel() then, and ends the stream
        once decoding goes on (HTTP/2); counted once per stream, as by pushCloseSentinel() with \a after_data
    */
    DLLLOCAL void noteEndWhileWaiting() {
#ifdef DEBUG
        countEndNoted();
#endif
    }

    //! Records, for the tests, that the transport pushed the end of the stream to the queue itself
    /** For a transport that ends the stream without pushCloseSentinel() (HTTP/2); counted once per stream, as by
        pushCloseSentinel()
    */
    DLLLOCAL void noteEndPushed() {
#ifdef DEBUG
        countEnded();
#endif
    }

    //! Makes the hash of a message as it is pushed to the queue
    /** @param payload its reference is taken, also on an error

        @return the hash, or nullptr with an exception in @p xs
    */
    DLLLOCAL static QoreHashNode* makeMessage(MessageKind kind, BinaryNode* payload, uint8_t rsv, uint16_t code,
        const char* reason, uint8_t all_rsv, ExceptionSink* xs);

    //! Returns true once the NOTHING sentinel was pushed (see pushCloseSentinel())
    DLLLOCAL bool isEnded() const {
        return ended;
    }

    //! Calls the code set with setPeerEndCallback(), if any
    /** For a transport that reports the end of the stream to the queue itself, after it has done so
    */
    DLLLOCAL void notifyPeerEnd() {
        if (peer_end_cb) {
            peer_end_cb();
        }
    }

    //! Returns the (non-owning) msg_queue pointer
    /** Callers may use the pointer to push auxiliary entries (e.g., error
        hashes from an AsyncCompletionAction::executeError() path) alongside
        the typed frame hashes produced by the state machine itself.  The
        queue stays alive as long as the frame state does.
    */
    DLLLOCAL Queue* getMsgQueue() const { return msg_queue; }

    //! Has the stream credit of the data granted as the messages made from it are taken from the queue (#5820)
    /** @param stream_hook the hook of the stream; the messages of the queue, and data that makes no message
        (control frames, or every message without a queue), are reported to it

        The data fed before the hook is installed is not reported to it: its stream credit was granted when it
        arrived (an HTTP/2 server stream's data buffered before its frame state was registered)

        @return true: the frame state always reports the data (an interface shared with the actions)
    */
    DLLLOCAL bool setConsumeHook(std::shared_ptr<QoreConsumeHook> stream_hook);

    //! Bounds the messages that wait in the queue for the handler (an HTTP/2 or HTTP/3 server stream)
    /** The stream's credit bounds the bytes that wait, but not the number of messages, each of which takes a queue
        entry and a value: a client could send its whole window as empty messages.  While @p max_waiting messages wait,
        no further frame is decoded (control frames neither): the data stays in the decoder, where the stream's window
        bounds it, and its credit is not granted.  When the handler takes a message, @p resume_listener is told (by the
        queue, without its lock), and the I/O thread feeds the frame state again (resume()).  Called with the stream
        hook (setConsumeHook()), before the data whose credit it defers is fed.

        Once decoding has stopped, it goes on when fewer than half of @p max_waiting messages wait, so that the I/O
        thread is not woken for each message taken.

        @param max_waiting the window of the stream divided by WaitingMessageCost, the cost that a waiting message
        counts with
        @param resume_listener told when the queue has room again; registered with the queue until the frame state
        is destroyed
    */
    DLLLOCAL void setMessageBound(size_t max_waiting, std::shared_ptr<QoreQueueRoomListener> resume_listener);

    //! What a message that waits in the queue costs besides its data, for setMessageBound() (bytes)
    /** Measured: the hash of a message (with its keys and values, an empty payload) and its queue entry take about
        1040 bytes in a debug build on x86_64 with glibc (dbg_ws_message_cost()); a test checks that this covers it
    */
    static constexpr size_t WaitingMessageCost = 1280;

    //! Returns true if no frame is decoded until the handler takes a message (see setMessageBound())
    DLLLOCAL bool isPaused() const {
        return paused;
    }

    //! Decodes the data that waits in the decoder, if the queue has room; called on the thread that feeds the data
    /** If the peer has ended the stream meanwhile (pushCloseSentinel() with after_data), the end is pushed after the
        last frame; isEnded() then tells the transport to release the frame state

        @return the number of messages pushed
    */
    DLLLOCAL int resume();

    //! Returns the monotonic timestamp (microseconds) of the last non-empty data fed to the decoder, or 0 if none
    DLLLOCAL int64_t getLastDataUs() const {
        return last_data_us.load(std::memory_order_relaxed);
    }

private:
    //! reports the data that the messages were made from, if the stream's credit is granted as they are taken
    std::shared_ptr<QueueItemConsumeHook> item_hook;
    //! the hook of the stream, which the data is reported to
    std::shared_ptr<QoreConsumeHook> stream_hook;
    //! the data fed since the last message, which no message has been made from yet
    size_t pending_bytes = 0;
    //! the part of pending_bytes reported to the stream hook as the data of a message in progress
    size_t progress_bytes = 0;
    //! the number of messages that may wait in the queue before decoding stops; 0 for no bound (setMessageBound())
    size_t max_waiting = 0;
    //! set while decoding waits for the handler to take a message
    bool paused = false;
#ifdef DEBUG
    //! counts the end noted while decoding waits, once per stream (dbg_ws_frame_state_stats())
    DLLLOCAL void countEndNoted();
    //! counts the end of the stream reported to the handler, once per stream (dbg_ws_frame_state_stats())
    DLLLOCAL void countEnded();
#endif
    //! set when the peer has ended the stream while decoding waited: the end is pushed after the frames that wait
    bool end_pending = false;
#ifdef DEBUG
    //! true once an end noted while decoding waits was counted for the tests
    bool end_noted = false;
    //! true once the end of the stream was counted for the tests
    bool end_counted = false;
#endif
    //! set when the NOTHING sentinel was pushed
    bool ended = false;
    //! the bytes of the frame being handled, as it was in the decoder (for pushMessage())
    size_t frame_bytes = 0;
    //! told by the queue when it has room again
    std::shared_ptr<QoreQueueRoomListener> resume_listener;

    //! Ends the message in progress for the stream hook: its data is reported with the message, or at once
    DLLLOCAL void closeItem();

    //! Reports the data of the message in progress that was not reported yet (it can exceed the stream's window)
    DLLLOCAL void reportProgress();

    //! Reports the data fed since the last message at once if the decoder holds no partial frame
    DLLLOCAL void creditUnusedData();

    Queue* msg_queue;
    SendCallback send_cb;
    //! called when the peer has ended the connection, if set
    PeerEndCallback peer_end_cb;
    bool is_server;

    WebSocketFrameDecoder decoder;
    WebSocketFrameReassembler reassembler;
    //! the size of the fragments received of the message being reassembled, checked against the maximum message
    //! size as they arrive (issue #5861)
    size_t fragment_bytes = 0;
    //! the RSV bits of all the data frames of the message being received (continuation frames included), which the
    //! connection's code checks against the negotiated extensions; the extensions see only those of the first frame
    //! (qore#6810)
    uint8_t message_rsv = 0;

    std::atomic<size_t> message_limit{WS_DEFAULT_MAX_FRAME_SIZE};
    std::atomic<int64_t> last_data_us{0};
    int messages_pushed = 0;

    bool peer_closed = false;
    uint16_t close_code = WSCC_NormalClosure;
    std::string close_reason;

    bool close_sent = false;      //!< true once sendClose() has been called
    bool error_state = false;
    std::string error_msg;

#ifdef DEBUG
    //! set while a thread is in feedData()
    std::atomic<bool> dbg_feeding{false};
#endif

    //! Drains any complete frames from the decoder and dispatches them
    DLLLOCAL int processFrames();

    //! Handles a single decoded frame (control frames handled here;
    //! data frames passed to reassembler)
    DLLLOCAL void handleFrame(WsFrame& frame, size_t max_message_size);

    //! Pushes a message hash {type, data, rsv1?, rsv2?, rsv3?, rsv_bits?, code?, reason?} to msg_queue
    /** For Text/Binary messages the rsv1/rsv2/rsv3 keys carry the RSV bits
        from the first frame of the (possibly fragmented) message — extension
        consumers (e.g. permessage-deflate) need them to decide whether to
        decompress the payload — and \c rsv_bits the RSV bits of all its frames, in the positions of the first byte
        of a frame (\c WebSocketUtil::WS_RSV1 etc.), which the connection's code checks against the negotiated
        extensions (RFC 6455 section 5.2, qore#6810).  For Close messages, code and reason are set.

        All keys are simple — the hash shape is compatible with the H1 async
        path for consistency with existing handler code.

        @param kind     message kind tag
        @param payload  completed message bytes (ref transferred); nullptr for close/error
        @param rsv      RSV bits byte from the first frame (bit 2 = RSV1,
                        bit 1 = RSV2, bit 0 = RSV3) — only used for data frames
        @param code     close status code (Close only)
        @param reason   close reason string (Close only)
        @param all_rsv  the RSV bits of all the frames of the message, as \a rsv — only used for data frames */
    DLLLOCAL void pushMessage(MessageKind kind, BinaryNode* payload /* ref transferred */,
        uint8_t rsv = 0, uint16_t code = 0, const char* reason = nullptr, uint8_t all_rsv = 0);

    //! Transitions to error state with the given message
    DLLLOCAL void setError(const std::string& msg, uint16_t wire_code = WSCC_ProtocolError);

    //! Non-copyable
    DLLLOCAL WebSocketStreamFrameState(const WebSocketStreamFrameState&) = delete;
    DLLLOCAL WebSocketStreamFrameState& operator=(const WebSocketStreamFrameState&) = delete;
};

#endif // _QORE_WEBSOCKETSTREAMFRAMESTATE_H
