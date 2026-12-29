# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ServerSentEventClientDataProviderBase.qc SSE connection client

/*  ServerSentEventClientDataProviderBase.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! the ServerSentEventClient namespace contains all the objects in the ServerSentEventClient module
public namespace ServerSentEventClient {
#! Event-based data provider for ServerSentEvent client-side events
/**
*/
public class ServerSentEventClientDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "supports_children": True,
            "supports_observable": True,
            "supports_connections": True,
            "supports_auto_reconnect": True,
            "children_can_support_apis": True,
            "constructor_options": ConstructorOptions,
            "required_constructor_options": RequiredConstructorOptions,
            "desc": "Allows receiving ServerSentEvent messages from an HTTP server",
            "connection_event": EVENT_SSE_CONNECTED,
            "disconnection_event": EVENT_SSE_CLOSED,
        };

        #! Constructor options
        const ConstructorOptions = {
            "connect_timeout": <DataProviderOptionInfo>{
                "display_name": "Connect timeout",
                "short_desc": "Connect timeout in milliseconds",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Connection timeout to use in milliseconds",
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "Data serialization",
                "short_desc": "Data serialization for string messages",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "data serialization to use:\n"
                    " - `json`: JSON serialization (default)\n"
                    " - `none`: no serialization; raw messages\n",
                "default_value":
                    "json"
                    ,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "json",
                        "desc": "Use JSON serialization",
                    },
                    <AllowedValueInfo>{
                        "value": "none",
                        "desc": "Use no data serialization",
                    },
                ),
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Request headers",
                "short_desc": "HTTP headers to send in the request",
                "type": AbstractDataProviderTypeMap."hash",
                "desc": "HTTP headers to add in the initial connection request",
                "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
            },
            "http_version": <DataProviderOptionInfo>{
                "display_name": "HTTP version",
                "short_desc": "HTTP version to use",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The HTTP version to use: `auto` (HTTP/3-first happy eyeballs for HTTPS, default), "
                    "`1.0`, `1.1`, `2.0`, or `3.0`. HTTP/2 requires TLS and is negotiated via ALPN. HTTP/3 requires "
                    "TLS and uses QUIC",
                "default_value": "auto",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "auto",
                        "desc": "Use HTTP/3-first happy eyeballs for HTTPS; fall back to HTTP/2 if needed (default)",
                    },
                    <AllowedValueInfo>{
                        "value": "1.0",
                        "desc": "HTTP/1.0 only",
                    },
                    <AllowedValueInfo>{
                        "value": "1.1",
                        "desc": "HTTP/1.1 only",
                    },
                    <AllowedValueInfo>{
                        "value": "2.0",
                        "desc": "Require HTTP/2, fail if the server doesn't support it (TLS required)",
                    },
                    <AllowedValueInfo>{
                        "value": "3.0",
                        "desc": "Require HTTP/3 (QUIC), fail if unavailable (TLS required)",
                    },
                ),
            },
            "last_event_id": <DataProviderOptionInfo>{
                "display_name": "Last event ID",
                "short_desc": "Request the server restart sending events from this ID",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Request the server restart sending events from this ID. This will be send in the "
                    "`Last-Event-ID` header in the connection request to the SSE server",
            },
            "logger": <DataProviderOptionInfo>{
                "display_name": "Logger",
                "short_desc": "The logger to use",
                "type": AbstractDataProviderType::get(new Type("Logger::LoggerInterface")),
                "desc": "Any logger to use for information about data provider operations",
            },
            "max_redirects": <DataProviderOptionInfo>{
                "display_name": "Max HTTP redirects",
                "short_desc": "Maximum HTTP redirects to support",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum HTTP redirects to support",
            },
            "password": <DataProviderOptionInfo>{
                "display_name": "Password",
                "short_desc": "The password for HTTP basic authentication",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The password for HTTP basic authentication; only used if no username or password is set "
                    "in the URL and if the `username` option is also used",
                "sensitive": True,
            },
            "proxy": <DataProviderOptionInfo>{
                "display_name": "HTTP proxy",
                "short_desc": "The HTTP proxy to use",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The proxy URL to use",
                "sensitive": True,
            },
            "reconnect": <DataProviderOptionInfo>{
                "display_name": "Reconnect?",
                "short_desc": "Automatically reconnect when the connection is closed or lost",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "Automatically reconnect when the connection is closed or lost",
                "default_value": False,
            },
            "method": <DataProviderOptionInfo>{
                "display_name": "HTTP method",
                "short_desc": "HTTP method for the SSE connection request",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The HTTP method to use for the SSE connection request; default: "
                    "GET. Use POST for APIs that require a request body (e.g., OpenAI, "
                    "Anthropic streaming APIs)",
                "default_value": "GET",
            },
            "body": <DataProviderOptionInfo>{
                "display_name": "Request body",
                "short_desc": "Request body for non-GET SSE requests",
                "type": AbstractDataProviderTypeMap."any",
                "desc": "The request body to send with the SSE connection request; if "
                    "serialization is set to 'json' and the body is not a string, it will "
                    "be serialized to JSON automatically. Only valid with non-GET methods. "
                    "The body is resent on each reconnection attempt",
            },
            "asyncapi": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI schema",
                "short_desc": "AsyncAPI schema URL or file path",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI schema URL or file path used to validate received SSE event data",
            },
            "asyncapi_channel": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI channel",
                "short_desc": "AsyncAPI channel for validation",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI channel name to use when `asyncapi` is configured",
            },
            "timeout": <DataProviderOptionInfo>{
                "display_name": "I/O timeout",
                "short_desc": "Maximum time a single I/O operation can take in milliseconds",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum time a single I/O operation can take in milliseconds",
            },
            "token": <DataProviderOptionInfo>{
                "display_name": "Authorization token",
                "short_desc": "Set an authorization token to be included in requests",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Any bearer token to use for the connection; will be passed as "
                    "`Authorization: Bearer ...`  (assuming that `token_type` is `Bearer`) in request headers; this "
                    "option cannot be used with username and password options or authentication information in the "
                    "URL; if this option is set then OAuth2 options are ignored for login",
                "sensitive": True,
            },
            "token_type": <DataProviderOptionInfo>{
                "display_name": "Authorization token type",
                "short_desc": "The type of authorization token",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The type of `token` to use for the `Authorization` header; ignored if no `token` "
                    "option is set",
                "default_value": "Bearer",
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to connect to",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "A URL for a ServerSentEvent connection; either this or the `sseclient` option must be provided",
            },
            "username": <DataProviderOptionInfo>{
                "display_name": "Username",
                "short_desc": "Sets the username for HTTP basic authentication",
                "desc": "The username for HTTP basic authentication; only used if no username or password is set in "
                    "the URL and if the `password` option is also used",
                "type": AbstractDataProviderTypeMap."string",
            },
            "sseclient": <DataProviderOptionInfo>{
                "display_name": "ServerSentEvent client",
                "short_desc": "The ServerSentEventClient object",
                "type": AbstractDataProviderType::get(new Type("ServerSentEventClient")),
                "desc": "A `ServerSentEventClient` for the connection; either this or the `url` option must "
                    "be provided; if this option is provided, then all other options are ignored",
            },
        };

        #! Required constructor option combinations
        const RequiredConstructorOptions = "url|sseclient";

        #! Registered API classes
        const ApiClasses = {
            "wait-for-message": Class::forName("ServerSentEventClientWaitForMessageDataProvider"),
        };
    }

    private {
        #! The SSE client itself
        ServerSentEventClientIo client;

        #! Mutex for wait for message child data provider handling
        Mutex m();

        #! Wait for message API data provider
        ServerSentEventClientWaitForMessageDataProvider child;

        #! Queued observer
        QueuedObserver queued_observer;
    }

    private:internal {
        #! True if the client is deleted with this object (qore#9608)
        /** Set when the object is created: for a client that the object creates, and for a client given to the
            constructor if the code that creates the object may delete it as its owner (see
            @ref Qore::SandboxManager::isObjectOwnedByCaller() "SandboxManager::isObjectOwnedByCaller()"); a client
            that that code was lent is not deleted
        */
        bool owns_client;

        #! The identity of the object that the constructor created (qore#9608)
        /** The destructor deletes the client only for this object: a copy has the members of the original, also this
            one and \c owns_client, but another identity, whichever class's \c copy() method fails, so the destructor
            of a copy, also of one that failed, never deletes the original's client
        */
        *string holder_id;
    }

    #! Creates the object from constructor options
    /** @param options the constructor options; events are received with a
        @ref ServerSentEventClientIo "ServerSentEventClientIo" object created from the options of the synchronous
        client given in the \c sseclient option (see @ref getAsyncClient()), or from the other options

        @throw CONSTRUCTOR-ERROR invalid or missing option
        @throw SSE-ERROR invalid client option
    */
    constructor(*hash<auto> options) {
        hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options, RequiredConstructorOptions);
        if (copts.sseclient) {
            client = ServerSentEventClientDataProviderBase::getAsyncClient(copts.sseclient);
        } else {
            client = new ServerSentEventClientIo(copts);
        }
        # the client is this object's own
        owns_client = True;
        holder_id = get_object_unique_hash(self);
        if (copts.logger) {
            setLogger(copts.logger);
        }
    }

    #! Creates the object with the client used to receive events
    /** @param client the client used to receive events; it is deleted with this object if the calling code may
        delete it as its owner (see @ref Qore::SandboxManager::isObjectOwnedByCaller()
        "SandboxManager::isObjectOwnedByCaller()"), as with the \c delete operator: a client that the calling code
        was lent by code of another %Program that it may not delete, such as a client of the host that an isolating
        sandbox was lent, is not deleted, so that releasing this object never deletes a client that its creator could
        not delete (qoretechnologies/qore#9608)
        @param logger an optional logger

        @since ServerSentEventClient 1.1
    */
    constructor(ServerSentEventClientIo client, *Logger::LoggerInterface logger) {
        self.client = client;
        # decided when the object is created, for the code that creates it: the destructor runs as the code that
        # releases the object, which can be the code of another Program
        owns_client = SandboxManager::isObjectOwnedByCaller(client);
        holder_id = get_object_unique_hash(self);
        if (logger) {
            setLogger(logger);
        }
    }

    #! Returns the client used to receive events
    /** @return the client used to receive events

        @since ServerSentEventClient 1.1
    */
    ServerSentEventClientIo getClient() {
        return client;
    }

    #! Returns an asynchronous client created with the options of a synchronous client
    /** @param client the synchronous client

        @return an asynchronous client created with the options and the data serialization of \a client

        @since ServerSentEventClient 1.1
    */
    static ServerSentEventClientIo getAsyncClient(ServerSentEventClient client) {
        # with the logger of the client, which getConstructorOptions() does not give to code that was lent the client
        return client.createAsyncClient();
    }

    #! Code that a sandbox restricts cannot copy a data provider of this class
    /** A copy shares the original's client and could outlive the original; code that a sandbox does not restrict
        copies a data provider as before.  The destructor of a copy, which also runs for a copy that failed, does not
        delete the client (qoretechnologies/qore#9608)

        @throw COPY-ERROR the running code is restricted by a sandbox (see
        @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()"), as is any code in a method of an
        object that such code created, so that the host cannot copy such an object either
    */
    copy() {
        if (SandboxManager::isRestricted()) {
            throw "COPY-ERROR", sprintf("a %s cannot be copied in code that a sandbox restricts", self.className());
        }
    }

    #! Destroys the object; the client is deleted with it if it is the object's own (see the constructors)
    destructor() {
        if (owns_client && get_object_unique_hash(self) == holder_id) {
            delete client;
        }
    }

    string getName() {
        return "sseclient";
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
        Logger::LoggerWrapper::setLoggerOf(client, logger, self);
    }

    #! Regstiger a child data provider
    register(ServerSentEventClientWaitForMessageDataProvider child) {
        AutoLock al(m);
        if (self.child) {
            throw "SSE-ERROR", "A child data provider to wait for a message on this connection already exists; "
                "only one child data provider to wait on messages can exist at a time for a single connection";
        }
        self.child = child;
        queued_observer = new QueuedObserver();
        client.registerObserver(queued_observer);
    }

    #! Dergister a child data provider
    deregister() {
        AutoLock al(m);
        remove child;
        delete queued_observer;
    }

    #! Returs the child message queue
    Queue getQueue() {
        return queued_observer.getQueue();
    }

    #! The method registers the given observer
    registerObserver(object observer, ...) {
        client.registerObserverArgs(observer, argv);
    }

    #! The method deregisters the given observer
    /** @param observer the observer to be deregistered

        @return True if found otherwise False
    */
    bool deregisterObserver(object observer) {
        return client.deregisterObserver(observer);
    }

    #! Called when all observers have been added to the object
    /** This method is meant to trigger event generation
    */
    observersReady() {
        client.observersReady();
    }

    #! Called to stop generating events
    /** Disconnects the event stream and stops the event thread of the client

        @since ServerSentEventClient 1.1
    */
    stopEvents() {
        client.stopEvents();
    }

    #! Returns True if the object is currently connected
    bool isConnected() {
        return client.isOpen();
    }

    #! Initiate a reconnect action on the client
    reconnect() {
        client.reconnect();
    }

    #! Returns connection info
    /** @return the connection hash; see @ref ServerSentEventClient::getConnectionInfo() for information about the \c info
        key

        @since DataProvider 3.0
    */
    private *hash<DataProviderConnectionInfo> getConnectionInfoImpl() {
        return <DataProviderConnectionInfo>{
            "connected": client.isOpen(),
            "reconnecting": client.isReconnecting(),
            "auto_reconnect": client.getReconnect(),
            "url": client.getSafeUrl(),
            "info": client.getConnectionInfo(),
        };
    }

    #! Returns a list of child data provider names
    /** @return a list of child data provider names
    */
    private *list<string> getChildProviderNamesImpl() {
        return keys ApiClasses;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @throw CHILD-PROVIDER-ERROR error acquiring child provider

        @see getChildProviderEx()
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ApiClasses{name};
        if (cls) {
            return cls.newObject(self);
        }
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @note only called if the provider supports the observer pattern / event API
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_SSE_CONNECTED: <DataProviderMessageInfo>{
                "desc": "The event signaling that the channel has been connected",
                "type": new HashDataType(),
            },
            EVENT_SSE_DATA: <DataProviderMessageInfo>{
                "desc": "A data event; data will be deserialized according to the serialization option",
                "type": ServerSentEventClientEventDataType,
            },
            EVENT_SSE_CLOSED: <DataProviderMessageInfo>{
                "desc": "The event signaling that the channel was closed",
                "type": new HashDataType(),
            },
        };
    }

    #! Returns options from a template
    static hash<auto> getOptionsFromTemplate(hash<auto> template_options, *hash<auto> options) {
        if (exists options && template_options.url) {
            # overwrite the URL with a sample value to ensure that the data provider can be created for configuration
            # information only
            template_options.url = "sse://localhost";
        }
        return template_options + options;
    }
}
}
