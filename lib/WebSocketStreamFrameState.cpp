/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    WebSocketStreamFrameState.cpp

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

#include <qore/Qore.h>

#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/WebSocketStreamFrameState.h"
#include "qore/intern/QC_Queue.h"
#include "qore/intern/ql_websocket.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QorePollStepRelease.h"

#include <cassert>

WebSocketStreamFrameState::WebSocketStreamFrameState(Queue* msg_queue_, SendCallback send_cb_,
        bool is_server_)
    : msg_queue(msg_queue_),
      send_cb(std::move(send_cb_)),
      is_server(is_server_) {
}

WebSocketStreamFrameState::~WebSocketStreamFrameState() {
    // a message in progress is never completed: what its stream's hook advanced for it is given back (the messages
    // in the queue repay theirs when they are taken or dropped)
    if (stream_hook) {
        stream_hook->endStream();
    }
    if (resume_listener && msg_queue) {
        qore_queue_ops(msg_queue).removeRoomListener(resume_listener.get());
    }
    // Caller transfers one Queue reference to us at construction; drop it
    // here so the Queue is released when the last shared_ptr to this state
    // dies (typically when the stream is torn down).  decoder and
    // reassembler clean up their own state.
    if (msg_queue) {
        ExceptionSink xs;
        qore_poll_step_release(msg_queue, &xs, QorePollStepReleaseErrors::Drop);
        xs.clear();
    }
}

bool WebSocketStreamFrameState::setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
    // the queue's hook serves every stream whose messages it receives; without a queue, no message is kept, and the
    // data is credited as it is fed (creditUnusedData())
    if (msg_queue) {
        item_hook = qore_queue_ops(msg_queue).getItemConsumeHook();
    }
    stream_hook = std::move(hook);
    // the data fed so far was credited when it arrived
    pending_bytes = 0;
    progress_bytes = 0;
    return true;
}

void WebSocketStreamFrameState::setMessageBound(size_t max, std::shared_ptr<QoreQueueRoomListener> listener) {
    if (!msg_queue || !max) {
        return;
    }
    max_waiting = max;
    resume_listener = std::move(listener);
    if (resume_listener) {
        qore_queue_ops(msg_queue).addRoomListener(resume_listener);
    }
}

void WebSocketStreamFrameState::closeItem() {
    if (stream_hook && progress_bytes) {
        stream_hook->closeItem();
    }
    progress_bytes = 0;
}

void WebSocketStreamFrameState::reportProgress() {
    if (stream_hook && pending_bytes > progress_bytes) {
        stream_hook->progress(pending_bytes - progress_bytes);
        progress_bytes = pending_bytes;
    }
}

void WebSocketStreamFrameState::creditUnusedData() {
    // data that made no message is reported at once, unless it is part of a message still being read: a frame still
    // being decoded, or the fragments of a message that the queue gets when it is complete (their credit is
    // advanced by reportProgress(), so a fragmented message does not have the client buffer without bound)
    if (stream_hook && pending_bytes && !decoder.bufferedBytes()
            && !(item_hook && reassembler.isFragmenting())) {
        closeItem();
        stream_hook->consumed(pending_bytes);
        pending_bytes = 0;
    }
}

int WebSocketStreamFrameState::feedData(const void* data, size_t len) {
#ifdef DEBUG
    // the decoder and the reassembler have no lock: the callers exclude each other
    struct FeedCheck {
        std::atomic<bool>& feeding;
        FeedCheck(std::atomic<bool>& f) : feeding(f) {
            [[maybe_unused]] bool busy = feeding.exchange(true, std::memory_order_acq_rel);
            assert(!busy);
        }
        ~FeedCheck() {
            feeding.store(false, std::memory_order_release);
        }
    } feed_check(dbg_feeding);
#endif
    if (error_state || peer_closed) {
        // Ignore further data once the stream is done — control-frame
        // responses have already been dispatched (or never will be).
        // The ignored data counts as consumed (issue #5820).
        if (stream_hook && len) {
            closeItem();
            stream_hook->consumed(len + pending_bytes);
            pending_bytes = 0;
        }
        return 0;
    }
    if (data && len) {
        last_data_us.store(q_get_monotonic_us(), std::memory_order_relaxed);
        decoder.appendData(data, len);
        pending_bytes += len;
#ifdef DEBUG
        qore_dbg_ws_frame_state_buffered(decoder.bufferedBytes());
#endif
    }
    int rv = processFrames();
    creditUnusedData();
    // a message in progress can be larger than the stream's window (issue #5820); while decoding waits, the data
    // belongs to frames that are complete, and is not advanced
    if (!paused) {
        reportProgress();
    }
    return rv;
}

int WebSocketStreamFrameState::processFrames() {
    int pushed_before = messages_pushed;
    while (!error_state) {
        // The handler sets the stream's limit before accepting CONNECT. Use one snapshot for this frame.
        size_t max_message_size = message_limit.load(std::memory_order_relaxed);
        // a data frame whose declared length is over the limit is rejected on its header, before its payload is
        // buffered; the error state discards the rest of the stream's data as it arrives (issue #5878)
        WsFrameHeader h;
        if (decoder.peekHeader(h)) {
            bool data = h.opcode == WSOP_TEXT || h.opcode == WSOP_BINARY || h.opcode == WSOP_CONTINUATION;
            bool control = h.opcode == WSOP_CLOSE || h.opcode == WSOP_PING || h.opcode == WSOP_PONG;
            // an invalid length, a control frame over 125 bytes (RFC 6455 section 5.5) or a reserved opcode is a
            // protocol error, rejected on the header before anything is buffered
            if (h.invalid_length || (!data && !control) || (control && h.payload_len > 125)) {
                decoder.clear();
                fragment_bytes = 0;
                setError(h.invalid_length ? "Invalid WebSocket frame length"
                    : (control ? "WebSocket control frame too big" : "Reserved WebSocket opcode"),
                    WSCC_ProtocolError);
                break;
            }
            // the size of the message so far plus the frame's, without overflow
            uint64_t so_far = h.opcode == WSOP_CONTINUATION ? fragment_bytes : 0;
            if (data && (h.payload_len > max_message_size || so_far > max_message_size - h.payload_len)) {
                decoder.clear();
                fragment_bytes = 0;
                setError("WebSocket message exceeds the maximum message size of " + std::to_string(max_message_size)
                    + " bytes", WSCC_MessageTooBig);
                break;
            }
        }
        if (!decoder.hasCompleteFrame()) {
            break;
        }
        // the number of messages that wait for the handler is bounded: the frame waits in the decoder until the
        // handler takes a message, and the queue tells the resume listener (setMessageBound()); once decoding has
        // stopped, it goes on when fewer than half of the bound wait, so that the I/O thread is not woken for each
        // message taken
        if (max_waiting) {
            const size_t resume_below = std::max<size_t>(1, max_waiting / 2);
            if (!qore_queue_ops(msg_queue).armRoomBelow(paused ? resume_below : max_waiting)
                    && (paused || !qore_queue_ops(msg_queue).armRoomBelow(resume_below))) {
#ifdef DEBUG
                if (!paused) {
                    qore_dbg_ws_frame_state_paused();
                }
#endif
                paused = true;
                break;
            }
        }
        paused = false;
        ExceptionSink xs;
        const size_t buffered_before = decoder.bufferedBytes();
        WsFrame frame = decoder.nextFrame(&xs);
        frame_bytes = buffered_before - std::min(buffered_before, decoder.bufferedBytes());
        if (xs) {
            // Protocol-level decode error (reserved opcode, bad header, etc.)
            QoreStringValueHelper desc(xs.getExceptionDesc());
            std::string m = *desc ? desc->c_str() : "WebSocket decode error";
            xs.clear();
            if (frame.payload) {
                ExceptionSink dx;
                frame.payload->deref(&dx);
                dx.clear();
            }
            setError(m, WSCC_ProtocolError);
            break;
        }

        // Enforce the per-message size limit against the decoded frame size before handing it to the reassembler;
        // the fragments of a message are checked as they arrive (handleFrame())
        if (frame.opcode < WSOP_CLOSE && frame.payload && frame.payload->size() > max_message_size) {
            ExceptionSink dx;
            frame.payload->deref(&dx);
            dx.clear();
            setError("WebSocket frame exceeds the maximum message size of " + std::to_string(max_message_size)
                + " bytes", WSCC_MessageTooBig);
            break;
        }

        handleFrame(frame, max_message_size);

        if (frame.payload) {
            ExceptionSink dx;
            frame.payload->deref(&dx);
            dx.clear();
        }
    }
    return messages_pushed - pushed_before;
}

void WebSocketStreamFrameState::handleFrame(WsFrame& frame, size_t max_message_size) {
    // an RSV bit on a control frame, or RSV1 on a continuation frame, fails the connection whatever extensions are
    // negotiated (RFC 6455 section 5.2, RFC 7692 section 6.1; qore#6781)
    if (const char* rsv_error = q_ws_rsv_position_error(frame.opcode, frame.rsv)) {
        setError(rsv_error, WSCC_ProtocolError);
        return;
    }

    // Control frames (never fragmented per RFC 6455 §5.5)
    if (frame.opcode >= WSOP_CLOSE) {
        switch (frame.opcode) {
            case WSOP_PING: {
                // Auto-pong: encode a pong carrying the ping payload and
                // hand it to the transport.  Server-side sends unmasked;
                // client-side would mask (is_server == false).
                SimpleRefHolder<BinaryNode> pong(
                    WebSocketFrameEncoder::encodePong(
                        frame.payload ? frame.payload->getPtr() : nullptr,
                        frame.payload ? frame.payload->size() : 0,
                        !is_server  /* mask = client-side only */
                    )
                );
                if (send_cb && *pong) {
                    BinaryNode* bn = pong.release();
                    send_cb(bn);
                }
                // Notify the handler that a ping arrived; payload ref'd
                pushMessage(MessageKind::Ping,
                    frame.payload
                        ? static_cast<BinaryNode*>(frame.payload->refSelf())
                        : nullptr);
                break;
            }

            case WSOP_PONG: {
                pushMessage(MessageKind::Pong,
                    frame.payload
                        ? static_cast<BinaryNode*>(frame.payload->refSelf())
                        : nullptr);
                break;
            }

            case WSOP_CLOSE: {
                // data that follows a close frame is ignored (RFC 6455 section 5.5.1), as is a message in progress:
                // what was received is discarded here, and what arrives later in feedData().  The stream credit of
                // the discarded data is granted with that of the item that its data is recorded with, or by
                // creditUnusedData() without a queue
                decoder.clear();
                fragment_bytes = 0;
                {
                    ExceptionSink xs;
                    reassembler.clear(&xs);
                    xs.clear();
                }
                // the close code and reason, checked (qore#6755, qore#6604): a close frame that is not valid fails
                // the connection (RFC 6455 section 7.1.7) with 1002 or 1007
                uint16_t code;
                std::string reason;
                const char* error = nullptr;
                uint16_t fail = q_ws_parse_close_payload(frame.payload ? frame.payload->getPtr() : nullptr,
                    frame.payload ? frame.payload->size() : 0, code, reason, error);
                if (fail) {
                    setError(error, fail);
                    break;
                }
                close_code = code;
                close_reason = reason;
                peer_closed = true;
                pushMessage(MessageKind::Close, nullptr, /* rsv */ 0, code, reason.c_str());
                notifyPeerEnd();
                break;
            }

            default:
                // Reserved control opcode — protocol violation
                setError("reserved WebSocket control opcode", WSCC_ProtocolError);
                break;
        }
        return;
    }

    // the RSV bits of every frame of the message, which the connection's code checks against the negotiated
    // extensions (qore#6810): a continuation frame belongs to the message being received, and a frame that starts a
    // message starts the record
    message_rsv = (frame.opcode == WSOP_CONTINUATION ? message_rsv : 0) | frame.rsv;

    // a fragmented message is checked as its fragments arrive, not once it is complete (issue #5861)
    if (frame.opcode == WSOP_CONTINUATION || !frame.fin) {
        size_t total = (frame.opcode == WSOP_CONTINUATION ? fragment_bytes : 0)
            + (frame.payload ? frame.payload->size() : 0);
        if (total > max_message_size) {
            fragment_bytes = 0;
            setError("WebSocket message exceeds the maximum message size of " + std::to_string(max_message_size)
                + " bytes", WSCC_MessageTooBig);
            return;
        }
        fragment_bytes = frame.fin ? 0 : total;
    }

    // Data frames — feed to reassembler for fragmentation support
    ExceptionSink xs;
    bool complete = reassembler.processFrame(frame, &xs);
    if (xs) {
        QoreStringValueHelper desc(xs.getExceptionDesc());
        std::string m = *desc ? desc->c_str() : "WebSocket fragmentation error";
        xs.clear();
        setError(m, WSCC_ProtocolError);
        return;
    }

    if (!complete) {
        return;  // waiting for more fragments
    }

    WsOpcode msg_opcode = frame.opcode;
    uint8_t msg_rsv = frame.rsv;
    SimpleRefHolder<BinaryNode> payload;
    if (reassembler.isFragmenting() || frame.opcode == WSOP_CONTINUATION) {
        payload = reassembler.getCompleteMessage(msg_opcode, msg_rsv);
    } else if (frame.payload) {
        // Single-frame message: copy the payload so the reassembler's
        // ownership model (caller derefs in processFrames) stays clean.
        payload = new BinaryNode();
        if (frame.payload->size()) {
            payload->append(frame.payload->getPtr(), frame.payload->size());
        }
    } else {
        // Empty single-frame message
        payload = new BinaryNode();
    }

    if (payload && payload->size() > max_message_size) {
        setError("WebSocket message exceeds the maximum message size of " + std::to_string(max_message_size)
            + " bytes", WSCC_MessageTooBig);
        return;
    }

    // a text message that is not valid UTF-8 fails the connection with 1007 before the connection's code sees it (RFC
    // 6455 section 8.1, qore#6604); a compressed message (RSV1 set, permessage-deflate) is checked once it is
    // decompressed
    if (msg_opcode == WSOP_TEXT && !(msg_rsv & 4) && payload && !q_ws_utf8_valid(payload->getPtr(), payload->size())) {
        setError("a text message of " + std::to_string(payload->size()) + " bytes is not valid UTF-8",
            WSCC_InvalidPayload);
        return;
    }

    MessageKind kind = (msg_opcode == WSOP_TEXT) ? MessageKind::Text : MessageKind::Binary;
    uint8_t all_rsv = message_rsv;
    message_rsv = 0;
    pushMessage(kind, payload.release(), msg_rsv, 0, nullptr, all_rsv);
}

QoreHashNode* WebSocketStreamFrameState::makeMessage(MessageKind kind, BinaryNode* payload, uint8_t rsv,
        uint16_t code, const char* reason, uint8_t all_rsv, ExceptionSink* xs) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xs);
    const char* type_str = nullptr;
    switch (kind) {
        case MessageKind::Text:   type_str = "text"; break;
        case MessageKind::Binary: type_str = "binary"; break;
        case MessageKind::Ping:   type_str = "ping"; break;
        case MessageKind::Pong:   type_str = "pong"; break;
        case MessageKind::Close:  type_str = "close"; break;
        case MessageKind::Error:  type_str = "error"; break;
    }
    h->setKeyValue("type", new QoreStringNode(type_str), xs);
    if (payload) {
        h->setKeyValue("data", payload, xs);  // transfers ref to hash
    }
    if (kind == MessageKind::Text || kind == MessageKind::Binary) {
        // frame.rsv is (b0 >> 4) & 0x07: bit 2 = RSV1, bit 1 = RSV2, bit 0 = RSV3
        h->setKeyValue("rsv1", (rsv & 0x04) != 0, xs);
        h->setKeyValue("rsv2", (rsv & 0x02) != 0, xs);
        h->setKeyValue("rsv3", (rsv & 0x01) != 0, xs);
        // the RSV bits of all the frames of the message, in the positions of the first byte of a frame (qore#6810)
        h->setKeyValue("rsv_bits", static_cast<int64_t>(all_rsv) << 4, xs);
    }
    if (kind == MessageKind::Close || kind == MessageKind::Error) {
        h->setKeyValue("code", static_cast<int64_t>(code), xs);
        // the reason of a close frame is UTF-8 (RFC 6455 section 5.5.1)
        h->setKeyValue("reason", new QoreStringNode(reason ? reason : "", QCS_UTF8), xs);
    }
    return *xs ? nullptr : h.release();
}

void WebSocketStreamFrameState::pushMessage(MessageKind kind, BinaryNode* payload,
        uint8_t rsv, uint16_t code, const char* reason, uint8_t all_rsv) {
    // the data counts for the creator of the queue, also if it arrived before (qore#10483)
    QoreSandboxReceivedData received;
    ExceptionSink xs;
    ReferenceHolder<QoreHashNode> h(makeMessage(kind, payload, rsv, code, reason, all_rsv, &xs), &xs);
    if (!xs && msg_queue) {
        // the data fed since the last message is reported with this message (issue #5820)
        if (item_hook) {
            size_t bytes;
            if (kind != MessageKind::Text && kind != MessageKind::Binary && kind != MessageKind::Error
                    && reassembler.isFragmenting()) {
                // a control frame between the fragments of a message is recorded with its own bytes only: the
                // fragments' stay with the message in progress, which is not ended, and are reported with it.  The
                // part of the frame that was advanced as the progress of that message stays with it as well
                bytes = std::min(frame_bytes, pending_bytes - std::min(pending_bytes, progress_bytes));
            } else {
                // the message is complete: the data up to its end is reported with it.  The frames after it that
                // wait in the decoder are reported with the messages made from them, so that their credit is not
                // granted while they still wait there
                closeItem();
                size_t rest = decoder.bufferedBytes();
                bytes = pending_bytes > rest ? pending_bytes - rest : 0;
            }
            item_hook->record(*h, stream_hook, bytes);
            pending_bytes -= bytes;
        }
        // a message that is not queued is forgotten by the queue's item hook: its data counts as consumed
        msg_queue->push(&xs, h.release());
        if (!xs) {
            ++messages_pushed;
#ifdef DEBUG
            qore_dbg_ws_frame_state_waiting(msg_queue->size());
#endif
        }
    }
    xs.clear();
}

int WebSocketStreamFrameState::getAndClearMessagesPushed() {
    int n = messages_pushed;
    messages_pushed = 0;
    return n;
}

void WebSocketStreamFrameState::setError(const std::string& msg, uint16_t wire_code) {
    if (error_state) {
        return;
    }
    error_state = true;
    error_msg = msg;
    // Attempt to send a close frame to the peer so they see a proper
    // termination rather than an abrupt stream reset.  Caller may also
    // tear down the transport.  The close is queued before the handler is
    // notified, so a handler that ends the connection when it is told of the
    // error finds the close frame queued (issue #5900).
    if (!close_sent && send_cb) {
        SimpleRefHolder<BinaryNode> close_frame(
            WebSocketFrameEncoder::encodeClose(wire_code, msg.c_str(),
                !is_server /* mask = client-side only */)
        );
        if (*close_frame) {
            BinaryNode* bn = close_frame.release();
            send_cb(bn);
            close_sent = true;
        }
    }
    // the stream's data makes no message from here on: what waits in the decoder or the reassembler is dropped, so
    // that the error message records it (pushMessage()) and no message in progress keeps a place in the connection's
    // budget, and decoding no longer waits, so that an end of the stream that was noted while it waited is pushed
    // after the error (resume())
    decoder.clear();
    {
        ExceptionSink xs;
        reassembler.clear(&xs);
        xs.clear();
    }
    fragment_bytes = 0;
    paused = false;
    // Notify the handler
    pushMessage(MessageKind::Error, nullptr, /* rsv */ 0, wire_code, msg.c_str());
    notifyPeerEnd();
}

void WebSocketStreamFrameState::sendText(const char* text, size_t len) {
    if (close_sent || error_state || !send_cb) {
        return;
    }
    SimpleRefHolder<BinaryNode> f(
        WebSocketFrameEncoder::encode(WSOP_TEXT, text, len, true,
            !is_server /* mask = client-side only */)
    );
    if (*f) {
        send_cb(f.release());
    }
}

void WebSocketStreamFrameState::sendBinary(const void* data, size_t len) {
    if (close_sent || error_state || !send_cb) {
        return;
    }
    SimpleRefHolder<BinaryNode> f(
        WebSocketFrameEncoder::encode(WSOP_BINARY, data, len, true,
            !is_server)
    );
    if (*f) {
        send_cb(f.release());
    }
}

void WebSocketStreamFrameState::sendPing(const void* data, size_t len) {
    if (close_sent || error_state || !send_cb) {
        return;
    }
    SimpleRefHolder<BinaryNode> f(
        WebSocketFrameEncoder::encode(WSOP_PING, data, len, true, !is_server)
    );
    if (*f) {
        send_cb(f.release());
    }
}

void WebSocketStreamFrameState::sendClose(uint16_t code, const char* reason) {
    if (close_sent || !send_cb) {
        return;
    }
    SimpleRefHolder<BinaryNode> f(
        WebSocketFrameEncoder::encodeClose(code, reason, !is_server)
    );
    if (*f) {
        send_cb(f.release());
        close_sent = true;
    }
}

int WebSocketStreamFrameState::resume() {
    int rv = feedData(nullptr, 0);
    if (end_pending && !paused) {
        // the frames before the end are decoded: the end follows them
        end_pending = false;
        pushCloseSentinel();
    }
    return rv;
}

#ifdef DEBUG
void WebSocketStreamFrameState::countEndNoted() {
    if (is_server && !end_noted) {
        end_noted = true;
        qore_dbg_ws_frame_state_end_noted();
    }
}

void WebSocketStreamFrameState::countEnded() {
    if (is_server && !end_counted) {
        end_counted = true;
        qore_dbg_ws_frame_state_ended();
    }
}
#endif

bool WebSocketStreamFrameState::pushCloseSentinel(bool after_data) {
    if (ended) {
        return true;
    }
    if (paused) {
        if (after_data) {
            // the frames that wait for the handler to take a message are decoded as it takes them (resume()), with
            // the bound on their number, and the end follows them
            end_pending = true;
#ifdef DEBUG
            countEndNoted();
#endif
            return false;
        }
        // the stream was reset or its connection ended: the frames that wait are dropped, and their data counts as
        // consumed below
        decoder.clear();
        paused = false;
    }
    end_pending = false;
    // the data of a message that the stream did not end makes no message
    if (stream_hook && pending_bytes) {
        closeItem();
        stream_hook->consumed(pending_bytes);
        pending_bytes = 0;
    }
    ended = true;
#ifdef DEBUG
    countEnded();
#endif
    if (!msg_queue) {
        return true;
    }
    ExceptionSink xs;
    msg_queue->pushAndTakeRef(QoreValue());
    ++messages_pushed;
    xs.clear();
    notifyPeerEnd();
    return true;
}
