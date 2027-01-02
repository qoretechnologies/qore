# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AsyncApiOperationDataProvider module definition

/* AsyncApiOperationDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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
#! The AsyncAPI operation data provider class
public class AsyncApiOperationDataProvider inherits AsyncApiDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Common transport metadata accepted when sending AsyncAPI messages
        const SendMessageOptions = {
            "headers": <DataProviderOptionInfo>{
                "display_name": "Headers",
                "short_desc": "Transport headers to pass with the message",
                "desc": "Optional transport headers or metadata passed to the AsyncAPI transport.",
                "type": AbstractDataProviderTypeMap."*hash",
                "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
            },
            "correlation_id": <DataProviderOptionInfo>{
                "display_name": "Correlation ID",
                "short_desc": "Request/reply correlation identifier",
                "desc": "Optional request/reply correlation identifier for transports that support correlated "
                    "responses.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "reply_topic": <DataProviderOptionInfo>{
                "display_name": "Reply topic",
                "short_desc": "Reply topic for broker request/reply flows",
                "desc": "Optional broker reply topic used by MQTT or Kafka-style request/reply flows.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "response_topic": <DataProviderOptionInfo>{
                "display_name": "Response topic",
                "short_desc": "MQTT response topic",
                "desc": "Optional MQTT response topic.  This mirrors the AsyncAPI MQTT message binding name.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "key": <DataProviderOptionInfo>{
                "display_name": "Message key",
                "short_desc": "Broker message key",
                "desc": "Optional broker message key, for example the Kafka record key.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "partition": <DataProviderOptionInfo>{
                "display_name": "Partition",
                "short_desc": "Kafka target partition",
                "desc": "Optional Kafka target partition.",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "qos": <DataProviderOptionInfo>{
                "display_name": "QoS",
                "short_desc": "MQTT quality-of-service level",
                "desc": "Optional MQTT quality-of-service level.",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "retain": <DataProviderOptionInfo>{
                "display_name": "Retain",
                "short_desc": "MQTT retain flag",
                "desc": "Optional MQTT retain flag.",
                "type": AbstractDataProviderTypeMap."*bool",
            },
        };

        #! The channel name
        string channel_name;

        #! The channel object
        AsyncApi::ChannelObject channel;

        #! The operation ID
        string operation_id;

        #! The operation object
        AsyncApi::OperationObject op;

        #! The message type
        *AbstractDataProviderType message_type;

        #! transport subscription handle for receive operations
        auto subscription;
    }

    #! Creates the object from the arguments
    constructor(AsyncApi::AsyncApi3Schema schema, *AbstractAsyncApiTransport transport, string channel_name,
            AsyncApi::ChannelObject channel, string operation_id, AsyncApi::OperationObject op)
            : AsyncApiDataProviderBase(transport) {
        self.schema = schema;
        self.channel_name = channel_name;
        self.channel = channel;
        self.operation_id = operation_id;
        self.op = op;
    }

    #! Copies the object without its cached message type, active transport subscription, or registered observers
    /** A copy of a shared provider is an ordinary unshared object (qore#7667); resetting the guarded cache
        and observer state ensures the copy rebuilds its own cache rather than keeping shared state.
    */
    copy() {
        remove message_type;
        remove subscription;
        remove observer_map;
    }

    #! Stops any active receive subscription when the provider is destroyed
    destructor() {
        try {
            stopEvents();
        } catch () {
            # ignore teardown errors
        }
    }

    #! Returns the data provider name
    string getName() {
        return operation_id;
    }

    #! Returns the AsyncAPI channel name for this operation
    string getChannelName() {
        return channel_name;
    }

    #! Returns the resolved channel address/topic for this operation
    string getChannelAddress(*hash<auto> params) {
        return channel.getAddress(params);
    }

    #! Returns the AsyncAPI operation action
    string getOperationAction() {
        return op.action;
    }

    #! Returns the data provider description
    *string getDesc() {
        return getOperationDesc(operation_id, op, channel_name);
    }

    #! Returns the markdown description for an AsyncAPI operation
    /** Static so that a caller listing a schema's operations - such as
        @ref AsyncApiDataProvider::AsyncApiDataProvider::getApiManagementEndpoints() "getApiManagementEndpoints()" -
        describes each one exactly as the operation's own data provider does, without having to instantiate a
        provider (and therefore a transport) for every operation in the document.

        @param operation_id the AsyncAPI operation ID
        @param op the operation object
        @param channel_name the name of the channel the operation acts on

        @return a markdown description of the operation
    */
    static string getOperationDesc(string operation_id, AsyncApi::OperationObject op, string channel_name) {
        string desc = sprintf("AsyncAPI operation %y (%s) on channel %y", operation_id, op.action, channel_name);
        if (op.summary) {
            desc += sprintf("\n\n## Summary\n\n%s", op.summary);
        }
        if (op.desc) {
            desc += sprintf("\n\n## Description\n\n%s", op.desc);
        }
        return desc;
    }

    #! Returns True if this operation represents a client-to-server send under the document's perspective
    private bool isClientSend() {
        return schema.resolveClientPerspective() == AsyncApi::AsyncApiPerspective::Server
            ? op.action == "receive"
            : op.action == "send";
    }

    #! Returns True if this operation represents a server-to-client receive under the document's perspective
    private bool isClientReceive() {
        return schema.resolveClientPerspective() == AsyncApi::AsyncApiPerspective::Server
            ? op.action == "send"
            : op.action == "receive";
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        bool can_send = isClientSend();
        bool can_recv = isClientReceive();
        return <DataProviderInfo>{
            "type": "AsyncApiOperationDataProvider",
            "supports_read": False,
            "supports_create": False,
            "supports_update": False,
            "supports_upsert": False,
            "supports_delete": False,
            "supports_native_search": False,
            "supports_bulk_create": False,
            "supports_bulk_upsert": False,
            "supports_children": False,
            "supports_request": can_send,
            "supports_messages": can_send ? DataProvider::MSG_Async : DataProvider::MSG_None,
            "send_message_options": can_send ? SendMessageOptions : NOTHING,
            "supports_observable": can_recv,
            "transaction_management": False,
            "children_can_support_apis": False,
            "children_can_support_records": False,
        };
    }

    #! Starts observing inbound messages for receive operations
    /** If a subscription is already registered but the transport is disconnected (for example after connection loss),
        reconnects the transport while keeping the existing subscription handle.

        @throw TRANSPORT-ERROR no transport is configured for this receive operation
    */
    observersReady() {
        if (!isClientReceive()) {
            return;
        }
        if (!transport) {
            throw "TRANSPORT-ERROR", sprintf("No transport configured; cannot observe receive operation %y",
                operation_id);
        }
        if (subscription) {
            if (!isActive()) {
                transport.connect();
            }
            return;
        }
        subscription = transport.subscribe(channel_name, \handleIncomingMessage(), {
            "operation": operation_id,
            "channel_address": channel.getAddress(),
        });
    }

    #! Stops observing inbound messages
    stopEvents() {
        if (subscription && transport) {
            transport.unsubscribe(subscription);
        }
        subscription = NOTHING;
    }

    #! Returns True while the receive operation has an active subscription on a connected transport
    bool isActive() {
        if (!isClientReceive() || !subscription) {
            return False;
        }
        return transport ? transport.isConnected() : False;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the description of a request message, if any
    private *AbstractDataProviderType getRequestTypeImpl() {
        if (!isClientSend()) {
            return;
        }
        if (message_type) {
            return message_type;
        }
        *AbstractDataProviderType mt = getMessageType();
        # a provider instance can be shared between tenants: a type that a sandboxed caller builds is private to
        # that caller and is not kept in the instance for the others (qore#7104); cached types are frozen and, when
        # the provider or its schema is published, published via DataProvider::freezePublishedObjects() (qore#6947,
        # qore#8245)
        if (mt && prepareCachedType(mt)) {
            message_type = mt;
        }
        return mt;
    }

    #! Freezes and, when the provider or its schema is published, publishes a message type before caching it
    private bool prepareCachedType(AbstractDataProviderType val) {
        if (!DataProvider::mayRegisterShared()) {
            return False;
        }
        bool published = (SandboxManager::isRegisteredObject(self) && SandboxManager::isSharedObject(self))
            || (schema && SandboxManager::isRegisteredObject(schema) && SandboxManager::isSharedObject(schema));
        if (published && SandboxManager::isSandboxed()) {
            return False;
        }
        val.freeze();
        if (published) {
            DataProvider::freezePublishedObjects(val);
        }
        return True;
    }

    #! Returns the description of a response message, if any
    private *AbstractDataProviderType getResponseTypeImpl() {
        # for send operations, there is no response in the traditional sense
        # AsyncAPI is event-driven, not request-response
        return;
    }

    #! Returns the message type for this operation
    /** @return the message type for the operation, or NOTHING if no messages define payloads

        Operations with multiple payload schemas are exposed as a data-provider union type so type metadata,
        action forms, and schema-driven callers do not silently lose alternatives.
    */
    private *AbstractDataProviderType getMessageType() {
        # get message schemas from the operation (already resolved)
        if (!op.messages) {
            return;
        }

        list<AbstractDataProviderType> types;
        foreach AsyncApi::MessageObject msg in (op.messages) {
            if (msg.payload) {
                if (*AbstractDataProviderType type = getTypeFromSchema(msg.payload, msg.name ?? operation_id)) {
                    types += type;
                }
            }
        }
        if (!types) {
            return;
        }
        return types.size() == 1 ? types[0] : new QoreUnionDataType(types);
    }

    #! Returns True if the schema object is registered under components.schemas under its own name
    private bool isComponentSchema(AsyncApi::SchemaObject schemaObj) {
        if (!schemaObj.name.val() || !schema.components || !schema.components.schemas.hasKey(schemaObj.name)) {
            return False;
        }
        return get_object_unique_hash(schema.components.schemas{schemaObj.name})
            == get_object_unique_hash(schemaObj);
    }

    #! Returns a data provider type from a schema object
    private *AbstractDataProviderType getTypeFromSchema(AsyncApi::SchemaObject schemaObj, *string type_name) {
        hash<string, AbstractDataProviderType> seen = {};
        return getTypeFromSchemaIntern(schemaObj, type_name, \seen);
    }

    #! Recursively builds a data provider type from a schema object, preserving recursive references
    private *AbstractDataProviderType getTypeFromSchemaIntern(AsyncApi::SchemaObject schemaObj, *string type_name,
            reference<hash<string, AbstractDataProviderType>> seen) {
        string key = get_object_unique_hash(schemaObj);
        if (seen.hasKey(key)) {
            return seen{key};
        }
        string type = schemaObj.type ?? "object";
        switch (type) {
            case "object": {
                HashDataType rv(sprintf("%s: %s", operation_id, type_name ?? "message"));
                seen{key} = rv;
                rv.beginBuildingFields();
                bool built = False;
                on_exit rv.finishBuildingFields(built);
                if (schemaObj.properties) {
                    foreach hash<auto> i in (schemaObj.properties.pairIterator()) {
                        bool is_required = schemaObj.required{i.key} ?? False;
                        AbstractDataProviderType prop_type = getPropertyType(i.key, i.value, is_required, \seen);
                        rv.addField(new QoreDataField(i.key, i.value.desc ?? "", prop_type));
                    }
                }
                if (schemaObj.additionalProperties.typeCode() == NT_BOOLEAN) {
                    if (schemaObj.additionalProperties) {
                        rv.setDefaultOtherFieldType(AbstractDataProviderTypeMap."auto");
                    } else {
                        rv.setDefaultOtherFieldType();
                    }
                } else if (schemaObj.additionalProperties instanceof AsyncApi::SchemaObject) {
                    AsyncApi::SchemaObject other_schema = cast<AsyncApi::SchemaObject>(schemaObj.additionalProperties);
                    string other_name = isComponentSchema(other_schema)
                        ? other_schema.name
                        : (type_name ? type_name + " additionalProperties" : "additionalProperties");
                    *AbstractDataProviderType other_type = getTypeFromSchemaIntern(other_schema, other_name, \seen);
                    rv.setDefaultOtherFieldType(other_type ?? AbstractDataProviderTypeMap."auto");
                }
                built = True;
                return rv;
            }
            case "array":
                if (schemaObj.items) {
                    seen{key} = AbstractDataProviderTypeMap."list";
                    string item_name = isComponentSchema(schemaObj.items)
                        ? schemaObj.items.name
                        : (type_name ? type_name + " item" : "item");
                    *AbstractDataProviderType element_type = getTypeFromSchemaIntern(schemaObj.items, item_name, \seen);
                    if (element_type) {
                        ListDataType rv(element_type, True);
                        seen{key} = rv;
                        return rv;
                    }
                }
                return AbstractDataProviderTypeMap."list";
            case "string":
                return AbstractDataProviderTypeMap."string";
            case "integer":
                return AbstractDataProviderTypeMap."int";
            case "number":
                return AbstractDataProviderTypeMap."float";
            case "boolean":
                return AbstractDataProviderTypeMap."bool";
            case "any":
            default:
                return AbstractDataProviderTypeMap."auto";
        }
    }

    #! Returns the type for a property
    private AbstractDataProviderType getPropertyType(string name, AsyncApi::SchemaObject prop, bool required,
            reference<hash<string, AbstractDataProviderType>> seen) {
        string prop_type_name = isComponentSchema(prop) ? prop.name : name;
        *AbstractDataProviderType type = getTypeFromSchemaIntern(prop, prop_type_name, \seen);
        if (!type) {
            type = AbstractDataProviderTypeMap."auto";
        }
        if (!required) {
            type = type.getOrNothingType();
        }
        return type;
    }

    #! Returns a hash of all supported observable events
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        hash<string, hash<DataProviderMessageInfo>> rv = {};
        if (isClientReceive() && op.messages) {
            foreach AsyncApi::MessageObject msg in (op.messages) {
                string msg_name = msg.name ?? operation_id;
                *AbstractDataProviderType msg_type;
                if (msg.payload) {
                    msg_type = getTypeFromSchema(msg.payload, msg_name);
                }
                rv{msg_name} = <DataProviderMessageInfo>{
                    "desc": msg.summary ?? msg.desc ?? sprintf("Event for operation %y", operation_id),
                    "type": msg_type ?? AbstractDataProviderTypeMap."auto",
                };
            }
        }
        return rv;
    }

    #! Handles a transport-delivered inbound message
    private handleIncomingMessage(auto msg, *hash<auto> headers) {
        hash<auto> hdrs = headers ?? {};
        string message_name = validateIncomingOperationMessage(\msg, \hdrs, exists headers);
        notifyObservers(message_name, makeEventData(msg, hdrs, message_name));
    }

    #! Validates an inbound operation message and returns the matched AsyncAPI message name
    /** @param msg the message
        @param headers the headers
        @param check_missing_headers False if the transport has no headers, so that missing ones are not checked
    */
    private string validateIncomingOperationMessage(reference<auto> msg, reference<hash<auto>> headers,
            bool check_missing_headers) {
        *AsyncApi::MessageObject matched = op.validateMessageAndGetSchema(\msg, \headers, False, True,
            check_missing_headers);
        return matched ? matched.name ?? operation_id : operation_id;
    }

    #! Builds observable event data while preserving scalar/list payloads
    private static hash<auto> makeEventData(auto msg, hash<auto> headers, string message_name) {
        if (msg.typeCode() == NT_HASH) {
            # a received message keeps its own type, which can be a hash with values of one type only
            hash<auto!> rv = msg;
            if (headers) {
                rv.headers = headers;
            }
            rv.message_id = message_name;
            return rv;
        }
        return {
            "payload": msg,
            "headers": headers,
            "message_id": message_name,
        };
    }

    #! Returns a hash of all supported outbound messages
    private hash<string, hash<DataProviderMessageInfo>> getMessageTypesImpl() {
        hash<string, hash<DataProviderMessageInfo>> rv = {};
        if (isClientSend() && op.messages) {
            foreach AsyncApi::MessageObject msg in (op.messages) {
                string msg_name = msg.name ?? operation_id;
                *AbstractDataProviderType msg_type;
                if (msg.payload) {
                    msg_type = getTypeFromSchema(msg.payload, msg_name);
                }
                rv{msg_name} = <DataProviderMessageInfo>{
                    "desc": msg.summary ?? msg.desc ?? sprintf("Message for operation %y", operation_id),
                    "type": msg_type ?? AbstractDataProviderTypeMap."auto",
                };
            }
        }
        return rv;
    }

    #! Makes a request and returns the response
    /** @param req the message to send
        @param request_options the request options

        @return nothing for async operations

        @throw INVALID-OPERATION if the operation does not support sending
        @throw TRANSPORT-ERROR if no transport is configured
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        if (!isClientSend()) {
            throw "INVALID-OPERATION", sprintf("Operation %y (%s) does not support sending messages from the client",
                operation_id, op.action);
        }

        sendOperationMessage(req, request_options);
    }

    #! Sends a typed AsyncAPI message by message id
    /** @param message_id the message id selected by the data-provider message API
        @param msg the already type-validated message payload; it is checked with the schema of this message only
        @param send_message_options optional transport headers/options; the \c headers are checked with the schema of
        the message's headers.  The transport gets the other options and \a message_id as headers, too; they are checked
        only if the schema names them.  A header \c message_id of the caller is kept.  A header or an option without a
        value counts as not given.

        @throw SCHEMA-VALIDATION-ERROR the payload or the headers do not match the schemas of the message
        @throw TRANSPORT-ERROR if no transport is configured or the transport send fails
    */
    private sendMessageImpl(string message_id, auto msg, *hash<auto> send_message_options) {
        # a header or an option without a value is not given
        hash<auto> given = map {$1.key: $1.value}, send_message_options.headers.pairIterator(), exists $1.value;
        # a hash of the caller can have values of one type only
        hash<auto!> headers = given;
        headers += map {$1.key: $1.value}, (send_message_options - "headers").pairIterator(), exists $1.value;
        # the message that the caller names is checked, and no other one
        *AsyncApi::MessageObject message = getMessage(message_id);
        if (!message) {
            headers.message_id = message_id;
            sendOperationMessage(msg, headers);
            return;
        }
        checkTransport();
        message.validatePayload(channel_name, operation_id, \msg);

        # a header of the caller is never replaced with the message ID
        bool case_sensitive = message.hasCaseSensitiveHeaders();
        if (!(select keys headers, $1 == "message_id" || (!case_sensitive && $1.lwr() == "message_id"))) {
            headers.message_id = message_id;
        }
        # the message ID and the options are for the transport: they are headers of the document only if it names them
        hash<auto!> checked = map {$1.key: $1.value}, headers.pairIterator(),
            given.hasKey($1.key) || message.namesHeader($1.key);
        message.validateHeaders(channel_name, operation_id, \checked);
        transport.send(channel_name, msg, headers + checked);
    }

    #! Returns the message with the given ID, if any; see getMessageTypesImpl()
    private *AsyncApi::MessageObject getMessage(string message_id) {
        # the type of the last message with the ID is the one that getMessageTypesImpl() gives
        return (select op.messages, ($1.name ?? operation_id) == message_id).last();
    }

    #! Raises an exception if there is no transport
    private checkTransport() {
        if (!transport) {
            throw "TRANSPORT-ERROR", "No transport configured; cannot send message";
        }
    }

    #! Validates and sends an outbound operation message through the configured transport
    /** @param msg the outbound message to send
        @param options optional send options

        @throw TRANSPORT-ERROR no transport is configured
    */
    private sendOperationMessage(auto msg, *hash<auto> options) {
        checkTransport();

        # validate the message
        hash<auto> headers = options ? options : {};
        schema.validateClientOutgoingMessage(channel_name, \msg, \headers);

        # send via transport
        transport.send(channel_name, msg, headers);
    }
}
}
