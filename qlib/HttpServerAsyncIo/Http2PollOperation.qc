# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http2PollOperation.qc Poll operation for HTTP/2 server connections

/* Http2PollOperation.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Main namespace
public namespace HttpServerAsyncIo {

#! Poll operation for HTTP/2 server connection handling
/** This poll operation manages an HTTP/2 connection lifecycle:

    1. Exchange connection preface (SETTINGS frames)
    2. Read HTTP/2 frames until a complete request is available
    3. Provide the request data to the handler
    4. Support sending responses via startSendResponse()

    The core state machine (continuePoll) runs in pure C++ via the
    Http2PollOperationBase parent class for I/O thread efficiency.

    This Qore wrapper adds:
    - Stream queue registration for CONNECT handlers (registerStreamQueue delegates to C++ base)
    - Push promise support (pushResource, getPushResourceCallback)
    - Completion context (setCompletionContext, onComplete via HttpConnectionPollOperationBase)

    @note Stream queue drain logic runs in pure C++ on the I/O thread — no Qore interpreter
    calls.  The C++ base class (Http2PollOperationBase) handles drainStreamQueues() and
    clearStreamQueues() automatically.
*/
public class Http2PollOperation inherits Http2PollOperationBase, HttpConnectionPollOperationBase {
    public {
        #! State constants (match C++ Http2PollOperationPriv::H2ServerState)
        const STATE_INIT = "init";
        const STATE_READING = "reading";
        const STATE_WAIT_READ = "wait_read";
        const STATE_REQUEST_READY = "request_ready";
        const STATE_SENDING = "sending";
        const STATE_SENT = "sent";
        const STATE_CLOSED = "closed";

        #! Maximum consecutive empty reads (goalReached with no request) before closing
        const MAX_EMPTY_READS = 100;
    }

    # Stream queue management is now handled entirely in C++ by the
    # Http2PollOperationBase parent class (registerStreamQueue, drainStreamQueues,
    # clearStreamQueues).

    private {
        #! Stream data listeners: stream_id string → listener object
        /** The listener's notifyIo() method is called from the controller's
            worker pool when the I/O thread drains data to the stream's Queue.
        */
        hash<string, object> stream_listeners;

        #! Lock protecting stream listener registration and dispatch
        Mutex stream_listener_mutex();

        #! Callbacks waiting for the transmission results of watched responses: stream_id string → callback
        /** Protected by @ref stream_listener_mutex; see @ref watchResponseSend()
        */
        hash<string, code> response_send_callbacks;

        #! True once the connection is closed; no further responses can be watched
        bool response_send_closed = False;
    }

    #! Watches the response on a stream so that the result of its transmission is reported to a callback
    /** Must be called before the response is submitted.  The callback is then called once, on a controller worker
        thread, with @ref True "True" once the frame carrying the response's \c END_STREAM flag has been written to
        the socket, or @ref False "False" if the stream is closed first (for example reset by the peer), if it is
        already closed, or if the connection closes first (see @ref failResponseSendWatches()).

        @param stream_id the HTTP/2 stream ID
        @param callback called with the transmission result; it must not block

        @return @ref True "True" if the response is watched, @ref False "False" if the connection is closed, in
        which case the callback is not called

        @throw HTTP2-ERROR no HTTP/2 session is active on the socket; the callback is not called
        @throw PERMISSION-DENIED \a callback was created by code that may not control threads, as it runs on another
        thread (see @ref sandbox_thread_callables)

        @note The HTTP server gives this operation to no request handler; a handler uses the \c watch_response_send
        closure in \c header_info (see @ref HttpConnectionInfo) instead.
    */
    bool watchResponseSend(int stream_id, code<nothing(bool)> callback) {
        # the callback runs on a controller worker
        check_thread_callable(callback, "Http2PollOperation::watchResponseSend()");
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        # a callback that is replaced is released after the lock, as its release can run code that uses this operation
        *code<nothing(bool)> old;
        {
            AutoLock al(stream_listener_mutex);
            if (response_send_closed) {
                return False;
            }
            # a copy: a store that is refused (in an operation that a process-wide registration accepted) keeps it
            old = response_send_callbacks{stream_id};
            response_send_callbacks{stream_id} = callback;
        }
        # released after the lock, too
        *code<nothing(bool)> failed;
        try {
            registerResponseSendWatch(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            AutoLock al(stream_listener_mutex);
            failed = remove response_send_callbacks{stream_id};
            rethrow;
        }
        return True;
    }

    #! Called on a worker thread with the transmission result of a response watched with @ref watchResponseSend()
    /** @param stream_key the stream ID as a string
        @param sent @ref True "True" if the response has been written to the socket, @ref False "False" if not
    */
    nothing onStreamSendResult(string stream_key, bool sent) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        *code callback;
        {
            AutoLock al(stream_listener_mutex);
            callback = remove response_send_callbacks{stream_key};
        }
        # without a callback, the code that handles the end of the connection has taken it and reads the record itself
        if (callback) {
            # the result is delivered here: its record is not needed any more
            takeResponseSent(stream_key.toInt());
            callback(sent);
        }
    }

    #! Reports every response still watched; called when the connection is closed
    /** A response is reported as not sent, unless it has been written to the socket and only its result has not been
        delivered with @ref onStreamSendResult() yet: the client can have read it and closed the connection before a
        worker thread runs.

        Responses cannot be watched afterwards.  Idempotent.
    */
    failResponseSendWatches() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        # also in a thread that has been cancelled, which gets no lock
        *hash<string, code> callbacks = defer_thread_cancel(*hash<string, code> sub () {
            AutoLock al(stream_listener_mutex);
            response_send_closed = True;
            return remove response_send_callbacks;
        });
        if (!callbacks) {
            return;
        }
        foreach string stream_key in (keys callbacks) {
            try {
                code callback = callbacks{stream_key};
                callback(takeResponseSent(stream_key.toInt()));
            } catch (hash<ExceptionInfo> ex) {
                # the callbacks handle their own errors; the remaining callbacks must still be called
            }
        }
    }

    #! Returns the number of registrations of the connection's streams
    /** For diagnostics and tests, as Http3ServerPollOperation::getStreamRegistrationInfo() for HTTP/3.

        @return a hash with the keys \c listeners: the number of stream listeners (@ref registerStreamListener()), and
        \c peer_closed: the streams with a listener that the client has reset, or that were closed already when the
        listener was registered

        @since %HttpServerAsyncIo 1.4
    */
    hash<string, int> getStreamRegistrationInfo() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        AutoLock al(stream_listener_mutex);
        return {"listeners": stream_listeners.size(), "peer_closed": getPeerClosedStreamCount()};
    }

    #! Registers a listener to be notified when stream data arrives
    /** The listener's \c notifyIo() method is called when data arrives, when the client resets the stream and when the
        connection closes.  It is also called once by this method: the listener then finds what happened before it was
        registered (data that arrived, a stream that the client has reset, a connection that has closed), so no
        notification is lost and none is stored for a stream without a listener.  A listener must therefore accept a
        call when there is nothing to read, and a stream that is closed already when it is registered.

        This call runs on the thread that registers the listener, without the lock of the registrations.  If the client
        of a WebSocket has sent a message before, the \c gotMessage() method of the WebSocket connection can therefore
        run on that thread, before the connection's \c enableDirectSend() is called.  A message that it sends then is
        buffered and written when direct sends are enabled: the send lock of the connection covers both, so the order
        of the messages is kept.

        The listener is kept until @ref deregisterStreamListener() is called or the connection is released: the code
        that registers it removes it when the stream ends.

        @param stream_id the HTTP/2 stream ID
        @param listener an object with a notifyIo() method (e.g., WebSocketConnection); an exception that it raises in
        the call made by this method is raised to the caller, and the listener stays registered

        @throw PERMISSION-DENIED \a listener is an object of a class of code that may not control threads, as its
        \c notifyIo() method is called on other threads (see @ref sandbox_thread_callables); it is not registered
    */
    registerStreamListener(int stream_id, object listener) {
        # notifyIo() is called on a controller worker
        check_thread_callable(listener, "Http2PollOperation::registerStreamListener()");
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        # a listener that is replaced is released after the lock, as its destructor can run any code
        *object old;
        {
            AutoLock al(stream_listener_mutex);
            # a copy: see watchResponseSend()
            old = stream_listeners{stream_id};
            stream_listeners{stream_id} = listener;
            # with the lock, so that the operation watches the streams that have a listener
            watchStream(stream_id);
        }
        # The listener looks at the stream once by itself: onStreamData() drops a notification that comes before the
        # listener is registered, and a stream that the client has reset produces no other one.  The data is in the
        # stream's Queue, and the reset is recorded, before onStreamData() is called, so either the listener finds them
        # here or onStreamData() finds the listener.  Without the lock, as a listener can deregister itself in the call.
        listener.notifyIo();
    }

    #! Removes a listener registered with @ref registerStreamListener()
    /** Idempotent; safe to call from a listener's own \c notifyIo() (the
        registration lock is never held while listener code runs, including its
        destructor: the removed listener is released after the lock).

        Keeps the listener map bounded on a long-lived multiplexed connection:
        without this, one entry accumulates per completed stream.

        @param stream_id the HTTP/2 stream ID
    */
    deregisterStreamListener(int stream_id) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        *object old;
        {
            AutoLock al(stream_listener_mutex);
            old = remove stream_listeners{stream_id};
            unwatchStream(stream_id);
        }
    }

    #! Called on a worker thread when stream data has been drained to a Queue
    /** Dispatched by the async I/O controller after the C++ drain pushes data.
        Wakes the handler thread for the given stream.

        @note the registration lock is released before \c notifyIo() runs, so a
        listener may deregister itself (or register another stream) from inside
        the callback without hitting the non-recursive Mutex.

        @note a stream without a listener keeps no notification: a listener that is registered later looks at the
        stream by itself (see @ref registerStreamListener())

        @param stream_key stream identifier (string representation of stream_id)
    */
    nothing onStreamData(string stream_key) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        int stream_id = stream_key.toInt();
        *object listener;
        {
            AutoLock al(stream_listener_mutex);
            listener = stream_listeners{stream_id};
        }
        if (listener) {
            listener.notifyIo();
        }
    }

    #! Marks response-send watches closed if there are no stream listeners or watched responses to notify
    /** Allows the controller to skip spawning a background notification thread when an HTTP/2 connection ends with
        no registered stream listeners or watched response callbacks (qore#10250).

        @return @ref True if there are stream listeners or watched responses that still need notification via
        @ref notifyStreamListenersClosed(); @ref False if there were none (and response-send watches are now closed)

        @since %HttpServerAsyncIo 1.15
    */
    bool needsStreamCloseNotification() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        return defer_thread_cancel(bool sub () {
            AutoLock al(stream_listener_mutex);
            if (stream_listeners || response_send_callbacks) {
                return True;
            }
            response_send_closed = True;
            return False;
        });
    }

    #! Notifies all registered stream listeners that the connection is closed
    /** Called when the H2 connection dies (TCP reset, GOAWAY, error). Each
        listener's notifyIo() will detect the closed stream context and clean up,
        unblocking handler threads waiting on stream_done.waitForZero().

        @note the registration lock is released before any \c notifyIo() runs, so
        a listener may deregister itself from inside the callback.
    */
    notifyStreamListenersClosed() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex slm_pin = stream_listener_mutex;
        failResponseSendWatches();
        list<object> listeners;
        {
            AutoLock al(stream_listener_mutex);
            listeners = map $1, stream_listeners.iterator();
        }
        foreach object listener in (listeners) {
            try {
                listener.notifyIo();
            } catch () {
                # Ignore errors from already-destroyed listeners
            }
        }
    }

    #! Creates the poll operation
    /** @param sock the client socket with an established HTTP/2 connection
        @param headers_only if True, dispatch requests as soon as headers arrive
        (before END_STREAM), enabling bidirectional streaming; the handler reads
        the body via the server-owned streaming body queue (\c open_body_queue())
    */
    constructor(Socket sock, bool headers_only = False) :
            Http2PollOperationBase(sock,
                sock.startPollReadHttp2Request(headers_only ? {"headers_only": True} : NOTHING),
                headers_only) {
        @assert(sock, "socket cannot be null");
        @assert(sock.isOpen(), "socket must be open");
    }

    #! Explicit onComplete override for correct multiple inheritance resolution
    /** Without this, Qore resolves onComplete() to AbstractPollOperation::onComplete()
        along the Http2PollOperationBase -> SocketPollOperationBase -> AbstractPollOperation
        path, bypassing the HttpConnectionPollOperationBase override.
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        HttpConnectionPollOperationBase::onComplete(result);
    }

    #! Pushes a resource to the client using HTTP/2 Server Push (PUSH_PROMISE)
    /** @param path the path of the resource to push
        @param headers response headers for the pushed resource

        @return the promised stream ID on success, -1 if push failed or not supported

        @note This must be called after the request is ready (goalReached() returns True)
        and before or during response sending. The pushed resource is sent as a separate
        stream, allowing the client to receive it before or alongside the main response.

        @par Example:
        @code{.py}
# Push CSS and JS files when serving an HTML page
int css_stream = h2op.pushResource("/style.css", {"content-type": "text/css"}, css_data);
int js_stream = h2op.pushResource("/app.js", {"content-type": "application/javascript"}, js_data);

# Send the main HTML response
h2op.startSendResponse(200, {"content-type": "text/html"}, html_body);
        @endcode

        @throw HTTP2-ERROR no request stream ID is available for the push promise

        @throw HTTP2-STATE-ERROR the operation is outside the request-ready and sending states
    */
    int pushResource(string path, *hash<auto> headers) {
        string state = getH2State();
        if (state != STATE_REQUEST_READY && state != STATE_SENDING) {
            throw "HTTP2-STATE-ERROR", sprintf("cannot push resource in state: %y", state);
        }
        auto request = getOutput();
        if (!request || !request.stream_id) {
            throw "HTTP2-ERROR", "no stream_id available for push promise";
        }

        # Submit PUSH_PROMISE - returns the promised stream ID
        return getSocket().submitHttp2PushPromise(request.stream_id, path, headers ?? {});
    }

    #! Creates a poll operation to send a pushed response
    /** @param promised_stream_id the stream ID returned by pushResource()
        @param status_code the HTTP status code (typically 200)
        @param headers response headers for the pushed resource
        @param body the body of the pushed resource

        @return a poll operation for sending the pushed response

        @par Example:
        @code{.py}
# Push a CSS file
int css_stream = h2op.pushResource("/style.css", {"content-type": "text/css"});
if (css_stream > 0) {
    AbstractPollOperation push_op = h2op.startSendPushedResponse(css_stream, 200,
        {"content-type": "text/css"}, css_data);
    # Drive push_op alongside main response...
}
        @endcode
    */
    AbstractPollOperation startSendPushedResponse(int promised_stream_id, int status_code,
            *hash<auto> headers, *data body) {
        return getSocket().startPollSendHttp2Response(promised_stream_id, status_code, headers, body);
    }

    #! Returns a callback for pushing resources (for use in handler context)
    /** @return a closure that can be called to push resources

        The callback takes (string path, *hash&lt;auto&gt; headers) and returns the promised stream ID.
        Use startSendPushedResponse() to send the actual content on the returned stream ID.

        @par Example:
        @code{.py}
# In HttpServer handler context
*code<int(string, *hash<auto>)> push_resource = h2op.getPushResourceCallback();
if (push_resource) {
    int stream_id = push_resource("/style.css", {"content-type": "text/css"});
    if (stream_id > 0) {
        # Send the pushed content
        h2op.startSendPushedResponse(stream_id, 200, {"content-type": "text/css"}, css_data);
    }
}
        @endcode
    */
    *code<int(string, *hash<auto>)> getPushResourceCallback() {
        string state = getH2State();
        if (state != STATE_REQUEST_READY && state != STATE_SENDING) {
            return NOTHING;
        }
        return int sub (string path, *hash<auto> headers) {
            return pushResource(path, headers);
        };
    }

    #! Starts sending an HTTP/2 response
    /** @param status_code the HTTP status code
        @param headers response headers
        @param body response body (optional)

        @note This must be called after the request is ready (goalReached() returns True)

        @throw HTTP2-ERROR no request stream ID is available for the response
    */
    startSendResponse(int status_code, *hash<auto> headers, *data body) {
        auto request = getOutput();
        if (!request || !request.stream_id) {
            throw "HTTP2-ERROR", "no stream_id available for response";
        }

        # Create the send inner op via Qore Socket method, inject into C++ base
        auto send_op = getSocket().startPollSendHttp2Response(request.stream_id, status_code, headers, body);
        self.injectSendOp(send_op);
    }

    #! Starts sending an HTTP/2 streaming response from an InputStream
    /** @param status_code the HTTP status code
        @param headers response headers
        @param body the InputStream to read the response body from
        @param chunk_size the size of chunks to read from the stream (default: 16384)

        @note This must be called after the request is ready (goalReached() returns True).
        The InputStream body is read incrementally and sent as HTTP/2 DATA frames without
        buffering the entire body in memory.  While the bounds of the connection are set
        (@ref Qore::Socket::setHttp2InputStreamSendBound() "Socket::setHttp2InputStreamSendBound()"), the response is
        bounded by the connection's minimum rate while it waits for the client, as with
        @ref Qore::Socket::startPollSendHttp2StreamingResponse() "Socket::startPollSendHttp2StreamingResponse()",
        and its progress (the data that the client takes, or that is read from the InputStream) renews the timeout
        of this operation in an I/O controller while it sends the response, so that the timeout bounds the time
        without progress instead of the time of the whole response; without the bounds, the timeout covers the whole
        response.

        @throw HTTP2-ERROR no request stream ID is available for the response
    */
    startSendResponse(int status_code, *hash<auto> headers, InputStream body, *int chunk_size) {
        auto request = getOutput();
        if (!request || !request.stream_id) {
            throw "HTTP2-ERROR", "no stream_id available for response";
        }

        auto send_op = getSocket().startPollSendHttp2StreamingResponse(
            request.stream_id, status_code, headers, body, chunk_size);
        self.injectSendOp(send_op);
    }

    #! Starts reading the next HTTP/2 request on this connection
    /** After sending a response or when goalReached indicated a request was ready but
        getOutput() returned NOTHING (e.g., after processing HTTP/2 control frames),
        call this to wait for the next request on the persistent HTTP/2 connection.
    */
    startReadNextRequest() {
        # Create a new read inner op via Qore Socket method, inject into C++ base
        auto read_op = getSocket().startPollReadHttp2Request(
            isHeadersOnly() ? {"headers_only": True} : NOTHING);
        self.injectReadOp(read_op);
    }

    #! Aborts the operation
    /** Calls the C++ base abort, then cleans up stream queues.
    */
    abort() {
        # C++ abort() calls clearStreamQueues() which pushes NOTHING sentinels
        # to all registered queues and notifies all EventNotifiers
        Http2PollOperationBase::abort();
        try {
            getSocket().close();
        } catch () {}
    }

    #! Registers a Queue for delivering data to a CONNECT stream handler
    /** Called by the I/O controller when dispatching an extended CONNECT handler.
        A Queue with a maximum size is supported: the I/O thread never waits for room in it, and the stream's data
        that it has no room for stays in the stream (see Http2PollOperationBase::registerStreamQueue()).

        The optional EventNotifier is signaled on the I/O thread (pure C++) after data
        is pushed to the Queue, enabling efficient cross-thread wake-up without Qore
        interpreter calls.

        @param stream_id the HTTP/2 stream ID
        @param queue the Queue for data delivery
        @param notify optional callback for cross-thread wake-up after data is
        drained to the Queue

        @note Can be called on any thread; must be called before the handler starts reading.
    */
    registerStreamQueue(int stream_id, Queue queue, *code<nothing()> notify) {
        # Delegate to the C++ base class — the notify closure is not used;
        # the Queue's internal condition variable handles handler wake-up.
        # The C++ drain pushes data to the Queue which wakes blocking get() calls.
        Http2PollOperationBase::registerStreamQueue(stream_id, queue);
    }

    #! Registers a Queue backed by a C++ WebSocketStreamFrameState for a CONNECT stream
    /** Identical to @ref registerStreamQueue() except the I/O controller
        feeds incoming DATA bytes into a server-side WebSocket frame
        decoder that pushes one typed message hash per complete WebSocket
        message to @p queue.  Control frames (ping / close) are handled
        in C++ with no Qore round-trip.

        This eliminates the O(N²) binary concatenation overhead in
        WebSocketStreamProcessor for large H2 WebSocket messages and
        mirrors the H3 path (\c registerQuicConnectStreamFrameState).

        @param stream_id the HTTP/2 stream ID
        @param queue the unlimited Queue that will receive typed message
            hashes (\c {type, data, [code, reason]})

        @note Must be called before the handler starts reading; it can be
        called on any thread.
    */
    registerStreamFrameState(int stream_id, Queue queue) {
        Http2PollOperationBase::registerStreamFrameState(stream_id, queue);
    }

    # drainStreamQueues() is now implemented in pure C++ in the
    # Http2PollOperationBase parent class.  It is called automatically by
    # continueReadPoll() after each inner op continuePoll() cycle.
}

} # namespace HttpServerAsyncIo
