# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WebSocketTransport class definition

/** WebSocketTransport.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the AsyncApiDataProvider module
public namespace AsyncApiDataProvider {

#! WebSocket transport implementation for AsyncAPI
/** This class provides bidirectional WebSocket transport for AsyncAPI \c send and \c receive operations.

    Uses @ref WebSocketClient::WebSocketClientWithSerialization "WebSocketClientWithSerialization" for built-in
    JSON/YAML serialization and deserialization support:
    - Outbound (\c send) operations serialize and transmit payloads via @ref send(), automatically connecting the
      underlying WebSocket client if it is not yet connected.
    - Inbound (\c receive) operations subscribe via @ref subscribe(), automatically connecting the underlying
      WebSocket client if needed and delivering decoded messages to registered callbacks until @ref unsubscribe()
      or connection loss.

    @since
    - AsyncApiDataProvider 1.1: initial implementation
    - AsyncApiDataProvider 1.2: added @ref subscribe() and @ref unsubscribe() for AsyncAPI \c receive operations,
      auto-connect on @ref send() and @ref subscribe(), and live connection-state tracking via the underlying
      WebSocket client
*/
public class WebSocketTransport inherits AbstractAsyncApiTransport {
    private {
        #! The WebSocket client with serialization support
        WebSocketClient::WebSocketClientWithSerialization wsc;

        #! Internal observer bridging WebSocketClientWithSerialization events to transport subscribers
        Priv::WebSocketTransportObserver ws_observer();

        #! Mutex serializing connect/disconnect transitions
        Mutex conn_mutex();

        #! True when this transport created and owns the underlying WebSocket client
        bool owns_wsc = False;
    }

    #! Creates the transport with an existing WebSocket client
    /** @param wsc the WebSocket client to use; destroying this transport deregisters its observer without
        disconnecting the externally supplied client
    */
    constructor(WebSocketClient::WebSocketClientWithSerialization wsc) {
        self.wsc = wsc;
        wsc.registerObserver(ws_observer, WebSocketClient::EVENT_WS_DATA, WebSocketClient::EVENT_WS_CLOSED);
    }

    #! Creates the transport with connection options
    /** @param opts WebSocket client options including 'url'

        The following options are supported in addition to standard HTTP client options:
        - \c data: serialization format: \c "json" (default), \c "yaml", or \c "none"
        - \c url: the WebSocket URL to connect to
    */
    constructor(hash<auto> opts) {
        # Default to JSON serialization if not specified
        if (!opts.hasKey("data")) {
            opts.data = "json";
        }
        wsc = new WebSocketClientWithSerialization(opts);
        owns_wsc = True;
        wsc.registerObserver(ws_observer, WebSocketClient::EVENT_WS_DATA, WebSocketClient::EVENT_WS_CLOSED);
    }

    #! Deregisters the internal observer and disconnects an owned WebSocket client
    destructor() {
        ws_observer.clearSubscribers();
        if (wsc) {
            wsc.deregisterObserver(ws_observer);
            if (owns_wsc && wsc.isOpen()) {
                try {
                    wsc.disconnect();
                } catch () {
                    # ignore teardown errors
                }
            }
        }
    }

    #! Sends a message via WebSocket
    /** Automatically connects the WebSocket client if it is not yet connected.

        @param channel the channel (not used for WebSocket - messages go to the connected endpoint)
        @param msg the message data to send
        @param headers optional headers (not used for WebSocket)

        @throw TRANSPORT-ERROR if the WebSocket connection cannot be established

        @note Messages are automatically serialized according to the \c data option (default: JSON).
    */
    send(string channel, auto msg, *hash<auto> headers) {
        if (!wsc.isOpen()) {
            connect();
        }
        wsc.sendData(msg);
    }

    #! Subscribes to incoming WebSocket messages
    /** Registers \a callback before opening the connection (if not already connected) so messages sent
        immediately upon handshake completion are not missed.

        @param channel the AsyncAPI channel name
        @param callback callback invoked for each decoded incoming message:
        <tt>callback(auto msg, *hash&lt;auto&gt; headers)</tt>
        @param options optional subscription metadata (such as \c operation and \c channel_address)

        @return a subscription handle to pass to @ref unsubscribe(); an opaque string with a random part, unique to the
        subscription

        @throw TRANSPORT-ERROR if the WebSocket connection cannot be established

        @note The transport delivers every incoming message of the connection to every subscriber, also to code that the
        transport was lent to.  Such code also shares the connection itself: it can send messages, disconnect the
        transport, and use its client (see @ref getWebSocketClient()); give code that must not affect the other
        subscribers a transport of its own, with its own client.

        @since AsyncApiDataProvider 1.3
    */
    auto subscribe(string channel, code<nothing(auto, *hash<auto>)> callback, *hash<auto> options) {
        string sub_id = ws_observer.addSubscriber(channel, callback, options);
        try {
            if (!wsc.isOpen()) {
                connect();
            }
        } catch (hash<ExceptionInfo> ex) {
            ws_observer.removeSubscriber(sub_id);
            rethrow;
        }
        return sub_id;
    }

    #! Unsubscribes a handle returned by @ref subscribe()
    /** Unsubscribing the last active subscriber leaves an owned WebSocket connection open so subsequent @ref send()
        or @ref subscribe() calls can reuse it; call @ref disconnect() or destroy the transport to close the
        connection.

        @param subscription the subscription handle returned by @ref subscribe(); a value that is not the handle of an
        active subscription is ignored

        @since AsyncApiDataProvider 1.3
    */
    unsubscribe(auto subscription) {
        if (!exists subscription || subscription.typeCode() != NT_STRING) {
            return;
        }
        ws_observer.removeSubscriber(subscription);
    }

    #! Returns the protocol name
    /** @return "ws" or "wss" depending on the URL
    */
    string getProtocol() {
        string url = wsc.getUrl();
        if (url =~ /^wss:/i) {
            return "wss";
        }
        return "ws";
    }

    #! Returns True if the underlying WebSocket connection is open
    bool isConnected() {
        return wsc.isOpen();
    }

    #! Connects the WebSocket client if not already connected
    /** @throw TRANSPORT-ERROR if connecting fails
    */
    connect() {
        conn_mutex.lock();
        on_exit conn_mutex.unlock();

        if (!wsc.isOpen()) {
            try {
                wsc.connect();
            } catch (hash<ExceptionInfo> ex) {
                throw "TRANSPORT-ERROR", sprintf("Failed to connect WebSocket transport: %s: %s", ex.err, ex.desc),
                    ex;
            }
        }
    }

    #! Disconnects the WebSocket client
    disconnect() {
        conn_mutex.lock();
        on_exit conn_mutex.unlock();

        if (wsc.isOpen()) {
            wsc.disconnect();
        }
    }

    #! Sets a logger for the transport
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerOf(wsc, logger, self);
    }

    #! Returns the underlying WebSocket client
    /** @return the WebSocket client object
    */
    WebSocketClient::WebSocketClientWithSerialization getWebSocketClient() {
        return wsc;
    }
}

}

# private namespace; not exported
namespace Priv {
class WebSocketTransportObserver inherits DataProvider::Observer {
    private:internal {
        #! The number of random bytes in a subscription ID
        const SubscriptionIdBytes = 16;
    }

    private {
        Mutex m();
        hash<string, code<nothing(auto, *hash<auto>)>> subscribers = {};
    }

    string addSubscriber(string channel, code<nothing(auto, *hash<auto>)> callback, *hash<auto> options) {
        m.lock();
        on_exit m.unlock();

        # a random ID: the subscribers of a shared transport cannot work out each other's subscription
        string sub_id = "ws-sub-" + get_random_bytes(SubscriptionIdBytes).toHex();
        @assert(!subscribers.hasKey(sub_id));
        subscribers{sub_id} = callback;
        return sub_id;
    }

    removeSubscriber(string sub_id) {
        m.lock();
        on_exit m.unlock();

        remove subscribers{sub_id};
    }

    clearSubscribers() {
        m.lock();
        on_exit m.unlock();

        subscribers = {};
    }

    update(string event_id, hash<auto> data_) {
        if (event_id != WebSocketClient::EVENT_WS_DATA) {
            return;
        }
        list<code<nothing(auto, *hash<auto>)>> callbacks;
        {
            m.lock();
            on_exit m.unlock();

            if (!subscribers) {
                return;
            }
            callbacks = subscribers.values();
        }

        int delivered = 0;
        list<hash<ExceptionInfo>> errors = ();
        foreach code<nothing(auto, *hash<auto>)> cb in (callbacks) {
            try {
                cb(data_.data, NOTHING);
                ++delivered;
            } catch (hash<ExceptionInfo> ex) {
                push errors, ex;
            }
        }

        list<hash<ExceptionInfo>> non_validation_errors = select errors, $1.err != "SCHEMA-VALIDATION-ERROR";
        if (non_validation_errors) {
            if (non_validation_errors.size() == 1) {
                throw non_validation_errors[0].err, non_validation_errors[0].desc, non_validation_errors[0].arg;
            }
            throw "ASYNCAPI-MESSAGE-ERROR", sprintf("%d subscriber%s failed to handle incoming WebSocket message: %s",
                non_validation_errors.size(), non_validation_errors.size() == 1 ? "" : "s",
                (foldl $1 + "; " + $2, (map sprintf("%s: %s", $1.err, $1.desc), non_validation_errors))),
                non_validation_errors;
        }
        if (errors && !delivered) {
            if (errors.size() == 1) {
                throw errors[0].err, errors[0].desc, errors[0].arg;
            }
            throw "SCHEMA-VALIDATION-ERROR", sprintf("%d subscriber%s rejected incoming WebSocket message: %s",
                errors.size(), errors.size() == 1 ? "" : "s",
                (foldl $1 + "; " + $2, (map sprintf("%s: %s", $1.err, $1.desc), errors))), errors;
        }
    }
}
}
