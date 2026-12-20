# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreReplWebSocketHandler class definition

/** QoreReplWebSocketHandler.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

public namespace QoreRepl {

#! WebSocket handler for REPL connections
/** This handler can be added to an HttpServer to provide WebSocket-based REPL access.

    @par Example: Basic Setup
    @code{.py}
%requires HttpServer
%requires WebSocketHandler
%requires QoreRepl

# Create handler
QoreReplWebSocketHandler handler();

# Add to HTTP server
HttpServer server();
server.setHandler("repl", "/ws/repl", NOTHING, handler);
server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 8080});
# serve until the server is stopped
server.waitStop();
    @endcode

    @par Example: With Authentication
    @code{.py}
# Use callback authentication
code auth_callback = sub (hash<auto> cx, hash<auto> hdr) returns bool {
    return http_get_field(hdr, "x-api-key") == "secret123";
};

QoreReplWebSocketHandler handler(NOTHING, {"auth_callback": auth_callback});
    @endcode

    @par Security Considerations
    Running a REPL over WebSocket allows arbitrary code execution. Always:
    - Use TLS (wss://) in production
    - Implement authentication via setAuthCallback() or HttpServer authentication
    - Consider network-level restrictions (firewall, VPN)
    - Use restrictive parse options if appropriate

    @see QoreReplWebSocketConnection
    @see WebSocketHandler::WebSocketHandler
*/
public class QoreReplWebSocketHandler inherits WebSocketHandler::WebSocketHandler {
    public {
        #! Default maximum connections (0 = unlimited)
        const DefaultMaxConnections = 0;

        #! Known handler options
        const HandlerOptions = (
            "auth_callback",
            "repl_options",
            "max_connections",
        ) + WebSocketHandler::Options;
    }

    private {
        #! Optional authentication callback
        *code auth_callback;

        #! Options for creating QoreRepl instances
        *hash<auto> repl_options;

        #! Maximum number of concurrent connections (0 = unlimited)
        int max_connections = DefaultMaxConnections;

        #! Current connection count
        int connection_count = 0;

        #! Lock for connection count
        Mutex count_lock();
    }

    #! Creates a new REPL WebSocket handler
    /** @param auth Optional HTTP authenticator
        @param opts Handler options:
        - \c auth_callback: A callback code(hash cx, hash hdr) returns bool for custom authentication; see
          setAuthCallback() for the request that it gets
        - \c repl_options: Options for each QoreRepl. Each connection captures its own output, so a shared
          \c program is rejected and \c capture_output is always enabled.
        - \c max_connections: Maximum concurrent connections (0 = unlimited, default: 0)
        - \c max_queue_size: Disconnect slow clients at 256 queued HTTP/1.1 frames by default, or when the
          HTTP/2 or HTTP/3 stream buffer fills. Set to 0 to disable this transport limit.
        - Plus all options from WebSocketHandler (heartbeat, heartbeat_msg, logger, send_timeout)

        @throw WEBSOCKETHANDLER-OPTION-ERROR Unknown or invalid option
    */
    constructor(*HttpServer::AbstractAuthenticator auth, *hash<auto> opts)
            : WebSocketHandler(auth, opts - ("auth_callback", "repl_options", "max_connections")) {
        if (!exists opts.max_queue_size) {
            setMaxQueueSize(256);
        }
        if (opts.auth_callback) {
            if (opts.auth_callback.typeCode() != NT_CLOSURE && opts.auth_callback.typeCode() != NT_CALLREF) {
                throw "WEBSOCKETHANDLER-OPTION-ERROR",
                    sprintf("Option 'auth_callback' has type %y; expecting closure or call reference",
                        opts.auth_callback.fullType());
            }
            auth_callback = opts.auth_callback;
        }

        if (opts.repl_options) {
            if (opts.repl_options.typeCode() != NT_HASH) {
                throw "WEBSOCKETHANDLER-OPTION-ERROR",
                    sprintf("Option 'repl_options' has type %y; expecting hash",
                        opts.repl_options.fullType());
            }
            setReplOptions(opts.repl_options);
        }

        if (exists opts.max_connections) {
            if (!opts.max_connections.intp() || opts.max_connections < 0) {
                throw "WEBSOCKETHANDLER-OPTION-ERROR",
                    sprintf("Option 'max_connections' value %y is not a non-negative integer",
                        opts.max_connections);
            }
            max_connections = opts.max_connections;
        }
    }

    #! Handle incoming HTTP request for WebSocket upgrade
    /** Validates the request and optionally authenticates via callback.

        @param cx Call context hash
        @param hdr HTTP headers
        @param b Request body

        @return Response hash with code 101 to accept, or error code to reject
    */
    hash<auto> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        # a request whose method cannot open a WebSocket is refused before it counts or is authenticated (qore#7668)
        *hash<auto> refused = WebSocketHandler::checkRequestMethod(cx, hdr);
        if (refused) {
            return refused;
        }
        # Check max connections with lock held for the entire check-and-increment
        # to prevent race conditions where multiple requests see the same count
        {
            count_lock.lock();
            on_exit count_lock.unlock();

            if (max_connections > 0 && connection_count >= max_connections) {
                return {
                    "code": 503,
                    "body": "Maximum connections reached",
                };
            }
            # Pre-increment connection count here while holding the lock
            # to reserve our slot before the WebSocket upgrade
            connection_count++;
        }

        # Custom authentication callback
        if (*code callback = auth_callback) {
            try {
                if (!callAuthCallback(callback, cx, hdr)) {
                    decrementConnectionCount();
                    return {
                        "code": 401,
                        "body": "Unauthorized",
                    };
                }
            } catch (hash<ExceptionInfo> ex) {
                decrementConnectionCount();
                logError("Auth callback error: %s: %s", ex.err, log_get_masked_exception_desc(ex));
                return {
                    "code": 500,
                    "body": "Authentication error",
                };
            }
        }

        # Delegate to parent for WebSocket upgrade
        hash<auto> result = WebSocketHandler::handleRequest(cx, hdr, b);
        # If the upgrade fails, decrement the connection count
        if (result.code != 101) {
            decrementConnectionCount();
        }
        return result;
    }

    #! Calls the authentication callback; the callback of a restricted %Program gets the request without its
    #! credentials (qore#7303)
    /** See @ref HttpServer::AbstractHttpRequestHandler::filterRequestForCode() "filterRequestForCode()"
    */
    private:internal bool callAuthCallback(code callback, hash<auto> cx, hash<auto> hdr) {
        if (AbstractHttpRequestHandler::codeIsRestricted(callback)) {
            hash<HttpFilteredRequestInfo> filtered = filterRequestForCode(cx, hdr);
            return callback(filtered.cx, filtered.hdr) ? True : False;
        }
        return callback(cx, hdr) ? True : False;
    }

    #! Decrements the connection count (thread-safe)
    private decrementConnectionCount() {
        count_lock.lock();
        on_exit count_lock.unlock();
        connection_count--;
    }

    #! Creates a new connection instance
    /** @param cx Call context hash
        @param hdr HTTP headers
        @param cid Connection ID

        @return A new QoreReplWebSocketConnection instance
    */
    WebSocketHandler::WebSocketConnection getConnectionImpl(hash<auto> cx, hash<auto> hdr, string cid) {
        # Note: connection_count was already incremented in handleRequest() to prevent
        # race conditions between the max_connections check and the WebSocket upgrade
        logDebug("New REPL connection: %s from %s", cid, cx."peer-info".hostname_desc);
        return new QoreReplWebSocketConnection(self, repl_options);
    }

    #! Called when a connection terminates
    /** @param wsc The connection being closed
    */
    deregisterConnectionImpl(WebSocketHandler::WebSocketConnection wsc) {
        # Decrement connection count
        {
            count_lock.lock();
            on_exit count_lock.unlock();
            connection_count--;
        }

        if (wsc instanceof QoreReplWebSocketConnection) {
            QoreReplWebSocketConnection repl_conn = cast<QoreReplWebSocketConnection>(wsc);
            logDebug("REPL connection closed: %s", repl_conn.getSessionId());
        }
    }

    #! Sets the authentication callback
    /** @param callback A callback code(hash cx, hash hdr) returns bool

        The callback receives the HTTP context and headers, and should return
        True to allow the connection or False to reject it.

        The callback of a %Program that a sandbox that does not trust its code governs gets the request without its
        credentials, also when trusted code set it (see @ref httpserverutil_request_credentials): the keys of the
        request that the request filter gives (the user, the address of the client, the URL and the header fields
        other than the credentials, such as an API key field), but not the \c Proxy-Authorization, \c Cookie and
        \c Set-Cookie fields, the raw \c Authorization value (\c auth), the objects of the server or the handler's
        state; it gets the \c Authorization field only when the handler has no authenticator of the platform and
        trusted code opts in to it with
        @ref HttpServer::AbstractHttpRequestHandler::setRequestCredentialHeaders() "setRequestCredentialHeaders()"
        (the opt-in is the handler's: it gives the field to every code of a restricted %Program that the handler calls
        with the request, not only to this callback)

        @par Example
        @code{.py}
handler.setAuthCallback(sub (hash<auto> cx, hash<auto> hdr) returns bool {
    return http_get_field(hdr, "x-api-key") == "secret123";
});
        @endcode
    */
    setAuthCallback(code callback) {
        auth_callback = callback;
    }

    #! Clears the authentication callback
    clearAuthCallback() {
        delete auth_callback;
    }

    #! Returns the current connection count
    int getConnectionCount() {
        count_lock.lock();
        on_exit count_lock.unlock();
        return connection_count;
    }

    #! Returns the maximum connections setting
    int getMaxConnections() {
        return max_connections;
    }

    #! Sets the maximum connections
    /** @param max Maximum connections (0 = unlimited)
    */
    setMaxConnections(int max) {
        if (max < 0) {
            throw "INVALID-ARGUMENT", sprintf("'max' value %d is not a non-negative integer", max);
        }
        count_lock.lock();
        on_exit count_lock.unlock();
        max_connections = max;
    }

    #! Returns the REPL options used for new connections
    *hash<auto> getReplOptions() {
        return repl_options;
    }

    #! Sets the REPL options for new connections
    /** @param opts Options hash to pass to QoreRepl constructor
    */
    setReplOptions(*hash<auto> opts) {
        if (opts.program) {
            throw "WEBSOCKETHANDLER-OPTION-ERROR", "each WebSocket session requires its own Program";
        }
        repl_options = opts;
    }
}

} # namespace QoreRepl
