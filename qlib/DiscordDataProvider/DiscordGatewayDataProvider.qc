# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DiscordGatewayDataProvider module definition

/* DiscordGatewayDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DiscordDataProvider module
public namespace DiscordDataProvider {
#! Discord MESSAGE_CREATE event constant
public const EVENT_MESSAGE_CREATE = "MESSAGE_CREATE";

#! Forwards the events of a DiscordWebSocketClient to a DiscordGatewayDataProvider; internal
/** Holds only a weak reference to the data provider, so the client, which holds its observers strongly, never keeps
    the data provider alive.

    @since DiscordDataProvider 2.1
*/
public class DiscordGatewayEventForwarder inherits DataProvider::ForwardingObserver {
    private {
        #! the data provider (weak reference)
        *DiscordGatewayDataProvider provider;
    }

    #! Creates the object
    constructor(DiscordGatewayDataProvider provider) {
        self.provider := provider;
    }

    #! Returns @ref True if the data provider exists and has an observer
    bool isListening() {
        *DiscordGatewayDataProvider p = provider;
        try {
            return p ? p.hasListeners() : False;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "OBJECT-ALREADY-DELETED") {
                rethrow;
            }
            return False;
        }
    }

    #! Forwards an event of the client to the data provider, if it still exists
    update(string event_id, hash<auto> data_) {
        *DiscordGatewayDataProvider p = provider;
        if (p) {
            try {
                p.update(event_id, data_);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
    }
}

#! The Discord gateway data provider class
public class DiscordGatewayDataProvider inherits DataProvider::AbstractDataProvider, DataProvider::DelayedObservable,
        DataProvider::Observer {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "DiscordGatewayDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_observable": True,
            "supports_connections": True,
            "supports_auto_reconnect": True,
            "connection_event": EVENT_WS_CONNECTED,
            "disconnection_event": EVENT_WS_CLOSED,
        };

        #! Constructor options
        const ConstructorOptions = {
            "intents": <DataProviderOptionInfo>{
                "display_name": "Intents",
                "short_desc": "The intent bitfield for gateway events",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "The intent bitfield for gateway events",
                "default_value": DI_GUILD_MESSAGES | DI_DIRECT_MESSAGES | DI_MESSAGE_CONTENT,
                "required": True,
            },
            "token": <DataProviderOptionInfo>{
                "display_name": "Token",
                "short_desc": "The bot token for the gateway",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The bot token for the gateway",
                "sensitive": True,
                "required": True,
            },
            "wsclient": <DataProviderOptionInfo>{
                "display_name": "WebSocket client",
                "short_desc": "The DiscordWebSocketClient object",
                "type": AbstractDataProviderType::get(new Type("DiscordWebSocketClient")),
                "desc": "The DiscordWebSocketClient object",
            },
            "wsclient_options": <DataProviderOptionInfo>{
                "display_name": "WebSocket client options",
                "short_desc": "Options to the DiscordWebSocketClient constructor",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "Options to the DiscordWebSocketClient constructor; only used if a DiscordWebSocketClient "
                    "object is created",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The connection object used to create the REST client
        *DiscordWebSocketClient::DiscordWebSocketConnection conn;

        #! The WebSocket client object
        *DiscordWebSocketClient::DiscordWebSocketClient ws;

        #! The observer registered with the client, forwarding its events to this object
        *DiscordGatewayEventForwarder forwarder;
    }

    private:internal {
        #! Stops the events of the client; set if the code that created this object owns the client
        /** Used by the destructor, and by @ref stopEvents() also for sandboxed code that this object is lent to
            (qore#10065)
        */
        *code<nothing()> stop_call;

        #! The identity of the object that the constructor created
        /** A copy has the members of the original, also this one, but another identity, so the destructor of a copy
            that failed does nothing
        */
        *string holder_id;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        holder_id = get_object_unique_hash(self);
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        ws = getWebSocketConnection(copts, logger);
        observeClient();
        takeStopCall();
    }

    #! Creates the object from a DiscordWebSocketClient
    constructor(DiscordWebSocketClient::DiscordWebSocketClient ws) {
        holder_id = get_object_unique_hash(self);
        self.ws = ws;
        observeClient();
        takeStopCall();
    }

    #! Creates the object from a DiscordWebSocketConnection
    constructor(DiscordWebSocketClient::DiscordWebSocketConnection conn) {
        holder_id = get_object_unique_hash(self);
        self.conn = conn;
        self.ws = conn.get();
        observeClient();
        takeStopCall();
    }

    #! An object of this class cannot be copied
    /** A copy would share the client and the registration for its events with the original, and get no events.  The
        destructor of a subclass can also run for the refused copy, whose members are those of the original

        @throw COPY-ERROR the object cannot be copied; the original stays as it is
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied: it is registered for the events of its client",
            self.className());
    }

    #! Deletes the object
    /** The connection of the client is closed if the code that created this object owns the client, unless the client
        has another observer that needs its events or was made with a \c raw_callback option: the connection stays open
        for them then.  It makes no difference which code or thread drops the last reference to this object.
    */
    destructor() {
        if (get_object_unique_hash(self) != holder_id) {
            return;
        }
        if (ws && forwarder) {
            ws.deregisterObserver(forwarder);
        }
        if (ws) {
            # Stop the connection and its async I/O deterministically while we still hold a strong
            # reference (so the gateway cannot linger connected if anything else keeps the object
            # alive), then drop our reference.  `remove` (not `delete`) lets the client be destroyed
            # by reference count — running its async-shutdown drain while the object is still valid —
            # rather than marking it destroyed out from under in-flight async I/O controller callbacks
            # that still log through it (which would throw OBJECT-ALREADY-DELETED on a background
            # thread).  The ws -> self observer reference is released when the ws object's own
            # destructor tears down its observer map, so there is no reference cycle or leak.
            on_exit remove ws;
            # The thread that drops the last reference says nothing about whose object this is: it can be one of
            # sandboxed code that the object was lent to, or a thread that has just delivered an event for the owner
            # of the client.  Without the call, this object was made by code that the client was lent to.
            if (stop_call && !ws.isNeeded()) {
                stop_call();
            }
        }
    }

    #! Registers an observer with the client that forwards its events to this object without keeping it alive
    private observeClient() {
        forwarder = new DiscordGatewayEventForwarder(self);
        ws.registerObserver(forwarder);
    }

    #! Takes the call that stops the events of the client, if the code that creates this object owns the client
    private:internal takeStopCall() {
        try {
            stop_call = ws.getStopCall();
        } catch (hash<ExceptionInfo> ex) {
            # sandboxed code that the client was lent to creates this object
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
    }

    #! Disconnects from the gateway and stops all background threads
    /** @throw PERMISSION-DENIED sandboxed code that does not own the client calls this method; such code stops the
        events with @ref stopEvents()
    */
    disconnect() {
        ws.disconnect();
    }

    #! Reconnects with the gateway immediately
    bool reconnect() {
        return ws.reconnect();
    }

    #! This method is called when an event is raised
    /**
        @param event_id unique ID identifying an event type or class
        @param msg the data generated by the Observable event source
    */
    update(string event_id, hash<auto> msg) {
        if (isDebugEnabled()) {
            debug("DiscordGatewayDataProvider::update() event_id: %y msg: %y", event_id, http_mask_value(msg));
        }
        if (event_id == EVENT_WS_DATA) {
            switch (msg."data".t) {
                case EVENT_MESSAGE_CREATE:
                    notifyObservers(EVENT_MESSAGE_CREATE, msg."data");
                    break;
            }
        } else if (event_id == EVENT_WS_CONNECTED || event_id == EVENT_WS_CLOSED) {
            # the connection and disconnection events declared in the provider info
            notifyObservers(event_id, msg);
        }
    }

    #! Returns information about the connection
    hash<auto> getWebSocketInfo() {
        return ws ? ws.getInfo() : {};
    }

    #! Called when all observers have been added to the object
    /** This method is meant to trigger event generation.

        Sandboxed code that this object was lent to cannot start the events again while the connection is open.  If it
        stopped the events before and other code started them, it registers its observer again to keep the connection
        open for itself; see @ref stopEvents().  Only one of its threads should start or stop the events at a time.
    */
    observersReady() {
        if (!isLentToCaller()) {
            ws.observersReady();
            return;
        }
        # the caller needs the events again, unless the start fails; the owner starts them for no certain observer
        list<string> changed = setOwnObserversStopped(False);
        on_error setOwnObserversStopped(True, changed);
        ws.observersReady();
    }

    #! Called to stop generating events
    /** Disconnects from the server.

        If sandboxed code that this object was lent to calls this method, only the observers that this code created are
        removed while an observer of other code is registered with this object, or while the client has another observer
        that needs its events or was made with a \c raw_callback option: the connection stays open for them then.
        Otherwise the connection is closed, as for the owner of the object.  If sandboxed code created this object,
        nothing changes while the caller has an observer registered: the connection stays open, and the observer still
        gets the events; it can be removed with
        @ref DataProvider::Observable::deregisterObserver() "deregisterObserver()".
    */
    stopEvents() {
        if (!isLentToCaller()) {
            ws.stopEvents();
            return;
        }
        if (!leaveOtherObservers(ws.isNeeded(forwarder))) {
            # the caller's observers are told of the end and stay registered, but do not keep the connection open for
            # the next code that starts the events; noted before the end, as an observer can start them again when it
            # is told
            list<string> changed = setOwnObserversStopped(True);
            on_error setOwnObserversStopped(False, changed);
            stop_call();
        }
    }

    #! Returns @ref True if the calling code was lent this object, and the object can end the client's events for it
    private:internal bool isLentToCaller() {
        return stop_call && !SandboxManager::isObjectOwnedByCaller(self);
    }

    #! Returns the data provider name
    string getName() {
        return "discordws";
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Discord WebSocket API data provider for `%s`", ws.getSafeUrl());
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
        Logger::LoggerWrapper::setLoggerOf(ws, logger, self);
    }

    #! Returns a DiscordWebSocketClient connection from the options
    static DiscordWebSocketClient::DiscordWebSocketClient getWebSocketConnection(*hash<auto> options,
            *Logger::LoggerInterface logger) {
        DiscordWebSocketClient ws;
        if (options.wsclient) {
            ws = options.wsclient;
        } else {
            if (!options.token) {
                throw "CONSTRUCTOR-ERROR", "no 'wsclient' or 'token' options passed; "
                    "cannot create WebSocket connection to Discord gateway";
            }

            hash<auto> opts;
            opts += options.wsclient_options + options{
                "token",
                "intents",
            } + {
                "logger": logger,
                "reconnect": True,
            };
            ws = new DiscordWebSocketClient(opts);
        }
        return ws;
    }

    #! Returns connection info
    /** @return the connection hash; see @ref WebSocketClient::WebSocketClient::getConnectionInfo() for information about the \c info
        key

        @since DataProvider 3.0
    */
    private *hash<DataProviderConnectionInfo> getConnectionInfoImpl() {
        return <DataProviderConnectionInfo>{
            "connected": ws.isOpen(),
            "reconnecting": ws.isReconnecting(),
            "auto_reconnect": ws.getReconnect(),
            "url": ws.getSafeUrl(),
            "info": ws.getConnectionInfo(),
        };
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @note only called if the provider supports the observer pattern / event API
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_MESSAGE_CREATE: <DataProviderMessageInfo>{
                "desc": "A message has been posted to a Discord channel",
                "type": new DiscordMessageCreateEventDataType(),
            },
        };
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
