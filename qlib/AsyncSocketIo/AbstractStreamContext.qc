# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractStreamContext.qc Protocol-agnostic stream I/O interface

/*  AbstractStreamContext.qc Copyright 2026 Qore Technologies, s.r.o.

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
*/

#! The AsyncSocketIo namespace
/** All public declarations in the %AsyncSocketIo module are defined in this namespace
*/
public namespace AsyncSocketIo {

#! Protocol-agnostic stream I/O interface for extended CONNECT tunnels
/** Abstract base class for stream contexts used by WebSocket over HTTP/2 (RFC 8441)
    and HTTP/3 (RFC 9220). Provides a unified API for bidirectional stream I/O,
    enabling protocol-independent WebSocket frame handling.

    Subclasses:
    - @ref Http2StreamContext — HTTP/2 stream I/O via nghttp2
    - @ref Http3StreamContext — HTTP/3 stream I/O via ngtcp2/nghttp3
*/
public class AbstractStreamContext {
    private:internal {
        #! the errors of a send that mean that the stream has ended (see @ref isStreamEndError())
        const StreamEndErrors = {
            "HTTP2-STREAM-CLOSED": True,
            "HTTP2-STREAM-RESET": True,
            "HTTP2-STREAM-REFUSED": True,
            "QUIC-STREAM-CLOSED": True,
            "QUIC-STREAM-RESET": True,
        };
    }

    private {
        #! the minimum rate of the sends on the stream in bytes per second (see @ref setSendMinRate())
        int send_min_rate = 0;
        #! the window of the minimum rate in milliseconds
        int send_min_rate_window_ms = 0;
        #! the longest time between two checks of the minimum rate while a send waits, in milliseconds
        int send_rate_check_ms = 0;
        #! True once @ref setSendMinRate() was called; a rate of 0 set explicitly exempts the stream from the check
        bool send_min_rate_set = False;
    }

    private {
        #! True once this context sent the close frame of a WebSocket connection (@ref sendWebSocketClose())
        bool ws_close_sent = False;

        #! The record of the close frame of the stream's WebSocket connection, set by transports whose streams have
        #! a WebSocket frame state (HTTP/2 and HTTP/3); it outlives the stream and the session
        /** Held here and read inline by @ref isWebSocketCloseSent() and the data-frame check of every send, so that
            the check calls no method that a subclass overrides: such a self call is dispatched by name at run time
            on every send.
        */
        *WebSocketCloseRecord ws_close_record;
    }

    private:internal {
        #! True once @ref refuseWebSocketData() was called; never cleared
        bool ws_data_refused = False;

        #! protects @ref send_waits and @ref send_waits_ended; never held while a send waits
        Mutex send_wait_lock();
        #! the number of sends that wait for room in the stream's send buffer
        int send_waits = 0;
        #! True once @ref endSendWaits() was called; never cleared
        bool send_waits_ended = False;
    }

    public {
        #! The opcode of a WebSocket close frame; frames with a lower opcode are data frames (RFC 6455 section 5.2)
        const WsOpcodeClose = 8;
    }

    #! Returns the protocol identifier
    /** @return \c "http2" or \c "http3"
    */
    abstract string getProtocol();

    #! Returns the stream ID
    /** @return the protocol-specific stream identifier
    */
    abstract int getStreamId();

    #! Returns the underlying socket
    /** @return the socket used for stream I/O
    */
    abstract Socket getSocket();

    #! Returns whether the stream is still open
    /** @return @ref True if the underlying socket is open
    */
    abstract bool isOpen();

    #! Send data on the stream
    /** @param data the binary payload to send
        @param end_stream if @ref True, signals end of stream after this data

        @throw WEBSOCKET-CLOSING-ERROR \a data is a WebSocket data frame and a close frame was sent on the stream
        before (see @ref sendWebSocketClose()); also raised by @ref sendDataWithTimeout() and @ref trySendData()
    */
    abstract sendData(binary data, bool end_stream = False);

    #! Sets the minimum average rate at which the peer must take data while a send waits for it
    /** The rate applies to the connection of the stream (since AsyncSocketIo 3.2, qore#7280): it is measured across
        all the streams of the connection while one of them waits for the peer, so that many streams that share a
        fast connection are not ended because each of them takes only a share of it, and a peer that takes too little
        of the connection as a whole has all its waiting streams ended at once (see
        @ref Qore::Socket::checkHttp2StreamSendRate() "Socket::checkHttp2StreamSendRate()" and
        @ref Qore::Socket::checkQuicStreamSendRate() "Socket::checkQuicStreamSendRate()").  A send that waits for a
        peer below the rate raises \c STREAM-SEND-TIMEOUT.

        Which rate applies (an HTTP server sets the connection's rate from the \c stream_send_min_rate and
        \c stream_send_min_rate_window options of its listener when it accepts the connection):
        - a listener rate that is not set or is 0 means that the connection has no rate: the rate of the stream
          applies, so that a listener without a rate never disables the rate of a stream; the first stream of the
          connection that brings a rate sets it for the streams that bring one
        - when both exist, the connection's rate governs, and the arguments are ignored: the listener's rate is a
          floor, which a lower rate, or a rate of 0, set with this method does not lower (qore#7280)
        - a rate of 0 set explicitly with this method exempts the stream only on a connection without a rate; a
          stream whose rate was never set is covered by the rate of the connection's listener, if it has one

        @param min_rate the minimum rate in bytes per second; 0 exempts the sends on this stream from the check on a
        connection without a rate
        @param window the length of the sliding window

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate

        @since AsyncSocketIo 1.0
    */
    setSendMinRate(int min_rate, timeout window) {
        # 0 while the rate is disabled, as the member that keeps it
        int check_ms = 0;
        if (min_rate) {
            # validates the arguments, and gives the check interval that the connection's measurement uses
            SendRateMonitor rate(min_rate, window);
            check_ms = rate.getCheckInterval();
        }
        send_min_rate = min_rate;
        send_min_rate_window_ms = min_rate ? window : 0;
        send_rate_check_ms = check_ms;
        send_min_rate_set = True;
    }

    #! Returns the minimum rate set with @ref setSendMinRate() in bytes per second, or 0 if none
    /** @since AsyncSocketIo 3.2
    */
    int getSendMinRate() {
        return send_min_rate;
    }

    #! Returns @ref True if @ref setSendMinRate() was called, also with a rate of 0 (which exempts the stream)
    /** @since AsyncSocketIo 3.2
    */
    bool hasSendMinRate() {
        return send_min_rate_set;
    }

    #! Returns the longest time in milliseconds between two checks of the minimum rate while a send waits, or -1 if
    #! the sends of the stream are not checked
    /** A stream is checked at the check interval of its connection's rate, which governs, if the connection has one,
        also a stream exempted with a rate of 0 set explicitly: the listener's rate is a floor (qore#7280); otherwise
        a stream with a rate of its own is checked at the check interval of its rate, which its first check sets for
        the connection, and one whose rate was never set or is 0 is not checked (qore#7280)

        @since AsyncSocketIo 3.2
    */
    private int getSendRateCheckMs() {
        int conn_ms;
        try {
            conn_ms = getConnectionSendRateCheckInterval();
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone: the send reports the state of the stream
            conn_ms = -1;
        }
        if (conn_ms > 0) {
            return conn_ms;
        }
        return send_min_rate ? send_rate_check_ms : -1;
    }

    #! Returns the check interval of the minimum rate of the stream's connection in milliseconds, or -1 if none
    /** The transports whose streams share a connection (HTTP/2 and HTTP/3) override it; the default implementation
        returns -1

        @since AsyncSocketIo 3.2
    */
    private int getConnectionSendRateCheckInterval() {
        return -1;
    }

    #! Returns the minimum rate of the stream's connection in bytes per second, or 0 if it has none
    /** The transports whose streams share a connection (HTTP/2 and HTTP/3) override it; the default implementation
        returns 0

        @since AsyncSocketIo 3.2
    */
    private int getConnectionSendMinRate() {
        return 0;
    }

    #! Returns the rate that a verdict of the connection was reached with: the connection's, else the stream's
    private int getDecidingSendMinRate() {
        try {
            int rate = getConnectionSendMinRate();
            if (rate > 0) {
                return rate;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone
        }
        return send_min_rate;
    }

    #! Checks the minimum rate of the stream's connection for a send; returns @ref True if the send must end for it
    /** The transports whose streams share a connection (HTTP/2 and HTTP/3) override it; the default implementation
        returns @ref False

        @param waiting @ref True while the send waits for the peer, @ref False once it is done

        @since AsyncSocketIo 3.2
    */
    private bool checkConnectionSendRate(bool waiting) {
        return False;
    }

    #! Ends the wait of a send that waited; a wait that used up the connection's credit between two checks is decided
    #! here
    /** @param end_stream @ref True if the send ended the stream, which leaves nothing more to bound
        @param stream_desc the description of the stream for the error

        @throw STREAM-SEND-TIMEOUT the peer took less than the minimum rate
    */
    private endRateWait(bool end_stream, string stream_desc) {
        bool below;
        try {
            below = checkConnectionSendRate(False);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone: nothing more is measured
        }
        if (below && !end_stream) {
            throw "STREAM-SEND-TIMEOUT", sprintf("%s: the peer took less than the minimum rate of %d bytes/s on its "
                "connection", stream_desc, getDecidingSendMinRate());
        }
    }

    #! Ends the wait of a send that failed, without a verdict
    private abandonRateWait() {
        try {
            checkConnectionSendRate(False);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone, which ends the wait
        }
    }

    #! Sends data on the stream, waiting at most the given time for a full stream send buffer to drain
    /** Transports with a bounded stream send buffer (HTTP/2 and HTTP/3) override this to wait for the buffer to
        drain when it is full, which happens when the peer does not read as fast as data is sent, instead of
        failing; the default implementation calls @ref sendData().

        @param data the binary payload to send
        @param timeout_ms the maximum time that the stream send buffer may make no progress (the peer takes none of
        the stream's data); a value less than or equal to zero waits without a limit
        @param end_stream if @ref True, signals end of stream after this data

        @throw STREAM-SEND-TIMEOUT the peer took none of the data for this time, or the stream ended with its send
        buffer full; the data was not sent
        @throw STREAM-SEND-ENDED the send buffer is full, and the connection is ending (see @ref endSendWaits()); the
        data was not sent (since AsyncSocketIo 3.5)

        @since AsyncSocketIo 1.0
    */
    sendDataWithTimeout(binary data, timeout timeout_ms, bool end_stream = False) {
        sendData(data, end_stream);
    }

    #! Sends data, waiting for a full send buffer at most until the given time
    /** Unlike with @ref sendDataWithTimeout(), the wait is not extended when the peer takes some of the data, so that
        a caller that sends to several peers (a broadcast) can give all of them the same end of the wait.  The send is
        tried at least once, also after this time.

        The default implementation calls @ref sendDataWithTimeout() with the time left

        @param data the binary payload to send
        @param deadline_us the end of the wait as a time of the monotonic clock in microseconds (see
        @ref Qore::clock_get_monotonic_us())
        @param end_stream if @ref True, signals end of stream after this data

        @throw STREAM-SEND-TIMEOUT the send buffer had no room before this time; the data was not sent
        @throw STREAM-SEND-ENDED as for @ref sendDataWithTimeout() (since AsyncSocketIo 3.5)

        @since AsyncSocketIo 3.3
    */
    sendDataUntil(binary data, int deadline_us, bool end_stream = False) {
        sendDataWithTimeout(data, max(1, (deadline_us - clock_get_monotonic_us() + 999) / 1000), end_stream);
    }

    #! Returns @ref True if the error of a send means that nothing more can be sent on an HTTP/2 or HTTP/3 stream
    /** The stream or its connection has ended, usually because the peer is gone; this is a normal end of a stream and
        not an error of the sender.  All users of streams share this rule:
        - \c HTTP2-STREAM-CLOSED, \c QUIC-STREAM-CLOSED: the stream or its connection is closed
        - \c HTTP2-STREAM-RESET, \c HTTP2-STREAM-REFUSED, \c QUIC-STREAM-RESET: the peer reset the stream

        @param ex the exception raised by a send on a stream context, or by a send on a stream of a
        @ref Qore::Socket "Socket"

        @since AsyncSocketIo 3.3
    */
    static bool isStreamEndError(hash<ExceptionInfo> ex) {
        return StreamEndErrors{ex.err} ?? False;
    }

    #! Attempts to send data without blocking on outbound backpressure
    /** Transports that can detect a full stream send buffer without blocking (HTTP/2 and HTTP/3) override this to
        return @ref False when the buffer is full instead of blocking or waiting for it to drain.  This lets a
        caller (e.g. a WebSocket broadcast loop) drop a slow or non-reading client immediately rather than stalling.

        Dropping individual frames on a live connection is never safe for an ordered protocol like WebSocket, so on
        backpressure the caller must close the whole connection — the un-sent frame is intentionally discarded
        because the peer receives a connection close rather than a gap in the stream.

        The default implementation performs a normal (possibly blocking) @ref sendData() and returns @ref True.

        @param data the binary payload to send
        @param end_stream if @ref True, signals end of stream after this data

        @return @ref True if the data was accepted for sending; @ref False if the stream send buffer is full
        (backpressure) and the caller should drop the connection

        @since AsyncSocketIo 1.0
    */
    bool trySendData(binary data, bool end_stream = False) {
        sendData(data, end_stream);
        return True;
    }

    #! Sends the close frame of a WebSocket connection on the stream, unless one was sent on it before
    /** A WebSocket connection has one close frame, after which no data frame is sent (RFC 6455 section 5.5.1).
        Transports whose streams have a WebSocket frame state that can send a close frame itself (HTTP/2 and HTTP/3)
        override this to record the close frame with the frame state's: if a close frame was sent before, this one is
        not sent, and data sent after it is refused with \c WEBSOCKET-CLOSING-ERROR; the close frame is never
        refused for a full stream send buffer.  The default implementation calls @ref sendData() and returns
        @ref True.

        @param frame the encoded close frame
        @param end_stream if @ref True, ends the stream after the frame (also if the frame is not sent)

        @return @ref True if the frame was sent; @ref False if a close frame was sent on the stream before

        @since AsyncSocketIo 1.0
    */
    bool sendWebSocketClose(binary frame, bool end_stream = False) {
        if (isWebSocketCloseSent()) {
            return False;
        }
        sendData(frame, end_stream);
        ws_close_sent = True;
        return True;
    }

    #! Returns @ref True if the close frame of a WebSocket connection was sent on the stream
    /** A WebSocket connection has one close frame, after which no data frame is sent (RFC 6455 section 5.5.1).  The
        connection's record of its close frame decides before any state of the stream or of its session: it holds
        also after the stream or the session has ended.  The result is @ref True once this context has sent a close
        frame (@ref sendWebSocketClose()), or, on transports whose streams have a WebSocket frame state that can send
        a close frame itself (HTTP/2 and HTTP/3), once the stream's record says that a close frame was sent (see
        @ref Qore::WebSocketCloseRecord "WebSocketCloseRecord"), which includes the frame state's close frame.

        @return @ref True if a close frame was sent on the stream

        @note this method is final: the transports set the record (@ref ws_close_record) instead of overriding it, so
        that the check of each send is not dispatched by name

        @since AsyncSocketIo 1.0
    */
    final bool isWebSocketCloseSent() {
        # with a record, the session records this context's close frame in it too (every close frame of the stream is
        # recorded there), so one member is read
        return ws_close_record ? ws_close_record.isCloseSent() : ws_close_sent;
    }

    #! Returns @ref True if the peer has ended the WebSocket connection of the stream
    /** With its close frame, with an error in its frames, or by ending the stream (see
        @ref Qore::WebSocketCloseRecord::isPeerEnded() "WebSocketCloseRecord::isPeerEnded()"); always @ref False on a
        transport whose streams have no WebSocket frame state

        @since AsyncSocketIo 3.5
    */
    final bool isWebSocketPeerEnded() {
        return ws_close_record ? ws_close_record.isPeerEnded() : False;
    }

    #! Returns the number of bytes of the stream's data that the peer has taken so far
    /** On HTTP/2, the data that the connection has sent for the stream, which needs the peer's flow-control credit; on
        HTTP/3, the data that the peer has acknowledged.  While the send buffer is full, a count that grows shows that
        the peer still reads.

        @return the number of bytes; -1 if the stream has ended, and on a transport that does not count them

        @throw SOCKET-SYNC-ON-IO-THREAD-ERROR called on the async I/O controller's I/O thread

        @since AsyncSocketIo 3.5
    */
    int getPeerTakenBytes() {
        return -1;
    }

    #! Returns if the stream had no data to read for a time
    /** A WebSocket stream over HTTP/2 or HTTP/3 also has data if it waits unread in the connection's socket, as the
        connection's I/O thread is late.  If that thread must read again before the answer is known, the call wakes it
        and returns @ref nothing; the caller asks again a little later.

        @param since_us a time of the monotonic clock in microseconds (@ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()") from which the
        caller knows of no data; data that the transport received later counts from its arrival
        @param idle_us the idle time in microseconds, which has passed since \a since_us

        @return @ref True if the stream was idle for that time, also if it has ended, and always on a transport that
        does not know when its data arrives; @ref False if it was not; @ref nothing if this is not known yet

        @since AsyncSocketIo 3.10
    */
    *bool isIdle(int since_us, int idle_us) {
        return True;
    }

    #! Returns the number of bytes of the stream's data that wait for the peer
    /** On HTTP/2, the data in the stream's send buffer, which waits there until the peer grants flow-control credit
        (@ref Qore::Socket::getHttp2StreamBufferedBytes() "Socket::getHttp2StreamBufferedBytes()"); on HTTP/3, the data
        that the peer has not acknowledged (@ref Qore::Socket::getQuicStreamBufferedBytes()
        "Socket::getQuicStreamBufferedBytes()"), where the call waits for the I/O thread.  The data of a send that waits
        for room in the buffer is not included.

        @return the number of bytes; 0 if the stream has ended, and on a transport that does not count them

        @throw SOCKET-SYNC-ON-IO-THREAD-ERROR called on the async I/O controller's I/O thread

        @since AsyncSocketIo 3.6
    */
    int getBufferedBytes() {
        return 0;
    }

    #! Refuses every further WebSocket data frame on the stream with \c WEBSOCKET-CLOSING-ERROR
    /** Control frames, such as a close frame, are still sent.  The call cannot be undone.

        @since AsyncSocketIo 3.3
    */
    final refuseWebSocketData() {
        ws_data_refused = True;
    }

    #! Returns @ref True if every further WebSocket data frame on the stream is refused
    /** After @ref refuseWebSocketData(), and after a send that raised \c STREAM-SEND-ENDED, whose message was lost

        @since AsyncSocketIo 3.5
    */
    final bool isWebSocketDataRefused() {
        return ws_data_refused;
    }

    #! Raises @c WEBSOCKET-CLOSING-ERROR if \a data is a WebSocket data frame and a close frame was sent on the stream
    #! or @ref refuseWebSocketData() was called
    /** Called by the transports before they hand data to the socket, so that the connection's record decides before
        any state of the stream or of its session.
    */
    final private checkWebSocketDataFrame(binary data) {
        # the same test as isWebSocketCloseSent(), inline: this runs for every data frame sent
        if (ws_data_refused && data && (data[0] & 0x0f) < WsOpcodeClose) {
            throw "WEBSOCKET-CLOSING-ERROR", sprintf("cannot send data on %s stream %d: no more messages are exchanged "
                "on its WebSocket connection", getProtocol(), getStreamId());
        }
        if (data && (data[0] & 0x0f) < WsOpcodeClose
                && (ws_close_record ? ws_close_record.isCloseSent() : ws_close_sent)) {
            throw "WEBSOCKET-CLOSING-ERROR", sprintf("cannot send data on %s stream %d: its WebSocket connection sent "
                "a close frame; no data frame may follow a close frame (RFC 6455 section 5.5.1)", getProtocol(),
                getStreamId());
        }
    }

    #! Ends the waits of the sends for room in the stream's send buffer: from now on no send waits for the peer
    /** For the end of a connection, which must not wait for a peer that does not read: a send that waits, or whose
        data finds the send buffer full, raises \c STREAM-SEND-ENDED instead.  The stream stays open, and the data
        that it has buffered is still sent; no other WebSocket message is sent after one that was not sent (see
        @ref refuseWebSocketData()).  The call does not wait for the send to end and cannot be undone.

        @par Example:
        @code{.py}
if (ctx.endSendWaits() && drop) {
    # another thread waited for the client in a send: the client is not reading
    ctx.abort();
}
        @endcode

        @return @ref True if a send waited for the peer

        @since AsyncSocketIo 3.5
    */
    final bool endSendWaits() {
        {
            AutoLock al(send_wait_lock);
            send_waits_ended = True;
            if (!send_waits) {
                return False;
            }
            # the message of the send that ends is lost: none follows it
            ws_data_refused = True;
        }
        wakeSendWaits();
        return True;
    }

    #! Ends the waits of the transport in progress (see @ref waitForDrain()), for @ref endSendWaits()
    /** @since AsyncSocketIo 3.5
    */
    private wakeSendWaits() {
    }

    #! Counts a send as one that waits for the peer, from the first time that the send buffer refused its data
    /** The send counts until it calls @ref endSendWait(), also between two waits, so that @ref endSendWaits() finds it
        whatever it does at that time.

        @throw STREAM-SEND-ENDED see @ref waitForRoom(); the send is not counted then

        @since AsyncSocketIo 3.5
    */
    final private beginSendWait() {
        AutoLock al(send_wait_lock);
        checkSendWaitEndedLocked();
        ++send_waits;
    }

    #! Ends the count of @ref beginSendWait(); called when the send returns or raises an exception
    /** @since AsyncSocketIo 3.5
    */
    final private endSendWait() {
        # a cancelled thread gets no lock, so without the deferral the send would be counted for good
        defer_thread_cancel(sub () {
            AutoLock al(send_wait_lock);
            --send_waits;
        });
    }

    #! Waits for room in the stream's send buffer, unless no send waits for the peer any more
    /** @param wait_ms the time to wait in milliseconds; a negative value waits without a limit

        @return the return value of @ref waitForDrain()

        @throw STREAM-SEND-ENDED @ref endSendWaits() was called, or the client of the stream's WebSocket
        connection has ended it, before the wait or during it

        @note called between @ref beginSendWait() and @ref endSendWait()
    */
    final private int waitForRoom(int wait_ms) {
        {
            AutoLock al(send_wait_lock);
            checkSendWaitEndedLocked();
        }
        int rc = waitForDrain(wait_ms);
        # if the client has ended the connection meanwhile, the send is made again: a stream that the client reset
        # gives its own error then, whether or not the end was already recorded when the wait ended
        checkSendWaitsEnded();
        return rc;
    }

    #! Raises an exception if @ref endSendWaits() was called; for a send that waited
    /** A send that fails after that call gets the error of the end that the call belongs to, and not the one of the
        stream that was reset then

        @param err the code of the error of the send, if it failed: \c WEBSOCKET-CLOSING-ERROR means that a close
        frame was sent on the stream while the send waited, for example for an error in the peer's frames

        @throw STREAM-SEND-ENDED @ref endSendWaits() was called, or a close frame was sent during the wait

        @since AsyncSocketIo 3.5
    */
    final private checkSendWaitsEnded(*string err) {
        AutoLock al(send_wait_lock);
        if (send_waits_ended || err == "WEBSOCKET-CLOSING-ERROR") {
            throwSendWaitEnded();
        }
    }

    #! Raises an exception if no send waits for the peer any more; @ref send_wait_lock must be held
    private:internal checkSendWaitEndedLocked() {
        if (send_waits_ended || (ws_close_record && ws_close_record.isPeerEnded())) {
            throwSendWaitEnded();
        }
    }

    #! Raises the exception of a send that waited for the peer when the connection ended; @ref send_wait_lock must be
    #! held
    private:internal throwSendWaitEnded() {
        # the message is lost: none follows it
        ws_data_refused = True;
        throw "STREAM-SEND-ENDED", sprintf("cannot send data on %s stream %d: its send buffer is full, and "
            "the connection is ending", getProtocol(), getStreamId());
    }

    #! Waits until the stream's send buffer has room; the transports with a bounded send buffer override it
    /** @param wait_ms the time to wait in milliseconds; a negative value waits without a limit

        @return 0 if the buffer has room, 1 if the wait timed out, -1 if the stream has no data buffered any more or
        has ended; the default implementation returns 0

        @since AsyncSocketIo 3.5
    */
    private int waitForDrain(int wait_ms) {
        return 0;
    }

    #! Flushes pending transport data if the protocol has an explicit flush path
    /** Default implementation is a no-op. HTTP/3 overrides this to force a
        QUIC write cycle after startup data is enqueued from a handler thread.
    */
    flushPendingData() {
    }

    #! Read data from the stream
    /** @return binary data if available, or @ref nothing if no data is buffered
    */
    abstract *binary readData(int max_bytes = 0);

    #! Returns True when the transport feeds pre-decoded WebSocket frames
    /** Subclasses that support WebSocket frame-level delivery (HTTP/3 with
        C++ <tt>WebSocketStreamFrameState</tt> in the loop) override this.  Default
        is False, meaning @ref readData() returns raw bytes.
    */
    bool usesFrameState() {
        return False;
    }

    #! Returns True if decoded WebSocket frames wait for the handler to read them (only with usesFrameState())
    /** The transport takes a stream's data only as fast as the handler takes its messages: while frames wait, the
        client can send nothing more on the stream, also no answer to a heartbeat PING.  The default is False.
    */
    bool hasUnreadFrames() {
        return False;
    }

    #! Drains one pre-decoded WebSocket frame hash (only valid when usesFrameState())
    /** Default implementation throws — concrete classes that return True from
        @ref usesFrameState() must override.
    */
    *hash<auto> readFrame() {
        throw "STREAM-CONTEXT-ERROR",
            "readFrame() not supported on this stream context";
    }

    #! Close the stream
    /** Default implementation is a no-op. HTTP/2 streams die with the TCP connection;
        HTTP/3 streams require explicit END_STREAM signaling.
    */
    close() {
        # no-op by default; Http3StreamContext overrides
    }

    #! Aborts the stream: the data not yet sent is discarded and the peer is told that the stream was cancelled
    /** For a connection that is dropped without delivering what it has not sent yet, for example a client that took
        none of the data for the send timeout (qore#7325): unlike @ref close(), which ends the stream after the data
        already queued, so that a peer that grants no flow-control credit is never told, and the stream and its send
        buffer stay until the session ends, the stream is reset at once (HTTP/2 \c RST_STREAM, HTTP/3
        \c RESET_STREAM and \c STOP_SENDING) and its state and buffered data are released: an HTTP/2 stream's when
        this method returns, an HTTP/3 stream's when the QUIC stream closes, once the peer has answered the reset, as
        the HTTP/3 layer may refer to the data until then.  Errors are ignored, as the peer or the session may have
        ended the stream already.

        The default implementation calls @ref close()

        @since AsyncSocketIo 1.0
    */
    abort() {
        close();
    }
}

} # namespace AsyncSocketIo
