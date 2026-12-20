# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientPollOperation.qc Abstract base for HTTP client poll operations

/** HttpClientPollOperation.qc Copyright 2026 Qore Technologies, s.r.o.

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
public namespace HttpClientIo {

#! Abstract base class for HTTP client poll operations
/** This class provides the common interface and shared concrete methods for
    HTTP/1.1, HTTP/2, and HTTP/3 client poll operations.

    The poll operation manages the lifecycle of a client connection:
    connecting, reading frames/packets, and dispatching responses via
    Promises (request/response) or Channels (streaming).

    @note The inherited AbstractPollOperation methods (continuePoll, abort, getGoal,
    goalReached, getState) are implemented by concrete subclasses directly.
*/
public class HttpClientPollOperation inherits AbstractPollOperation<auto> {
    public {
        #! Connecting state
        const STATE_CONNECTING = "connecting";
        #! Reading frames/packets state
        const STATE_READING = "reading";
        #! Waiting for socket readability
        const STATE_WAIT_READ = "wait_read";
        #! Connection closed
        const STATE_CLOSED = "closed";

        #! Maximum consecutive empty reads before closing
        const MAX_EMPTY_READS = 100;
    }

    private {
        #! Current state
        string state = STATE_CONNECTING;

        #! Current poll operation (connect, ssl, or multiplex)
        AbstractPollOperation current_op;

        #! Number of active streams
        int active_stream_count = 0;

        #! Lock for stream state access
        Mutex stream_lock();

        #! Error info if an error occurred
        *hash<auto> error_info;

        #! Counter for consecutive empty reads
        int empty_read_count = 0;

        #! Flag set when a response is dispatched during continuePoll()
        bool response_dispatched = False;

        #! Target URL info
        hash<auto> url_info;

        #! Connect timeout
        timeout connect_timeout;

        #! Logger
        *LoggerInterface logger;

        #! Reference to the owning connection (for ready/completion dispatch)
        *HttpClientConnection connection_ref;
    }

    #! Sets the owning connection reference
    /** @param conn the connection that owns this poll operation
        @note Must be called during construction, before any continuePoll(); only the subclass that implements the
        connection's protocol sets it (qore#7544)
    */
    private setConnection(HttpClientConnection conn) {
        connection_ref = conn;
    }

    #! Releases the reference to the owning connection, once the connection is closed (#6286)
    /** The connection holds this operation and the operation holds the connection; the cycle is broken here, so that
        neither outlives the connection's close and keeps the Program of the module alive.  A completion delivered
        after the close finds no connection, which a closed connection does not need.

        @param token the module's token: only the connection clears it, when it is closed, so that other code that
        holds the operation cannot cut the connection's requests off from it (qore#7544)
        @param conn the connection that is closed: the reference is released only if it is this operation's

        @throw PERMISSION-DENIED \a token is not the module's token

        @since HttpClientIo 1.0
    */
    final clearConnection(object token, HttpClientConnection conn) {
        HttpClientIoSocketAccess::check(token);
        # only the connection of this operation releases it, not another connection that returns this operation as
        # its own (qore#7544)
        if (connection_ref !== conn) {
            return;
        }
        # an assignment, not "remove": the assignment invalidates the recursive-reference set that the connection and
        # this operation form, while a removal of the member leaves it stale, so that the operation, which the
        # connection still references, is collected as if the cycle still stood
        connection_ref = NOTHING;
    }

    #! Called when the poll operation completes
    /** Dispatches to the connection's handleCompletion() for deterministic
        result delivery (no closures on the worker thread).
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            conn.handleCompletion(result);
        }
    }

    #! Returns True if the connection is closed
    bool isClosed() {
        string s = state;
        return s == STATE_CLOSED;
    }

    #! Returns True if the connection is ready for requests
    /** Subclasses can override isReadyImpl() to add additional readiness checks
        (e.g., h2c protocol confirmation for plain HTTP).
    */
    bool isReady() {
        string s = state;
        if (s != STATE_READING && s != STATE_WAIT_READ) {
            return False;
        }
        return isReadyImpl();
    }

    #! Hook for subclass-specific readiness checks
    /** Default returns True (no additional checks). Override to add protocol-specific
        readiness conditions (e.g., h2c confirmation for plain HTTP).
    */
    private bool isReadyImpl() {
        return True;
    }


    #! Returns True if an error occurred
    bool hasError() {
        return exists error_info;
    }

    #! Returns error information if an error occurred
    *hash<auto> getError() {
        return error_info;
    }

    #! Returns the socket
    /** Implemented by the C++ base class of each protocol-specific poll operation, which keeps the socket (qore#6772)
    */
    abstract Socket getSocket();

    #! Returns the socket of the connection for the code of this module (qore#7544)
    /** @param access the token of the module's code (not exported)

        @throw PERMISSION-DENIED \a access is not the module's token

        @since HttpClientIo 1.0
    */
    abstract Socket getSocketFor(object access);

    #! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Implemented by the protocol-specific poll operations

        @since HttpClientIo 1.0
    */
    int getIdleTime() {
        return -1;
    }

    #! Returns the number of active streams
    int getActiveStreamCount() {
        AutoLock al(stream_lock);
        return active_stream_count;
    }

    #! Continues reading without creating a new poll operation
    continueReading() {
        # consult the authoritative C++ state via getState(); the local
        # `state` field is initialized but never advanced for protocols
        # whose state machines live entirely in the C++ peer.
        string actual = getState();
        if (actual != STATE_WAIT_READ) {
            throw "HTTPCLIENT-STATE-ERROR", sprintf("cannot continue reading in state: %y", actual);
        }
        empty_read_count = 0;
        state = STATE_READING;
    }

    #! Cancels a pending request (subclasses must implement)
    abstract cancelRequest(int stream_id);

    #! Internal: sets error state and notifies pending streams
    private setError(string err, string desc) {
        error_info = {
            "err": err,
            "desc": desc,
        };
        state = STATE_CLOSED;
        # the description of the error of a connection can carry a credential: it is logged masked (qore#9272)
        log(LoggerLevel::ERROR, "connection error: %s: %s", err, log_mask_data(desc));
        notifyPendingStreams(error_info);
    }

    #! Internal: notifies all pending streams of an error
    /** Subclasses override to reject Promises and close Channels.
        Default is a no-op (for H3 which uses C++ actions).
    */
    private notifyPendingStreams(hash<auto> err) {
    }

    #! Internal: notifies the connection that the poll operation is ready
    /** Calls connection_ref.onConnectionReady() directly — deterministic
        virtual dispatch, no closures.
    */
    private fireReadyCallback() {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            try {
                conn.onConnectionReady();
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "onConnectionReady exception: %s: %s", ex.err,
                    log_get_masked_exception_desc(ex));
            }
        }
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (logger) {
            call_function_args(\logger.log(), (level, "HttpClientPollOperation: " + fmt) + argv);
        }
    }
}

} # namespace HttpClientIo
