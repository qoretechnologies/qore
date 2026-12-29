# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GoHighLevelWatchNewMessageDataProvider.qc GoHighLevel watch new message trigger provider

/*  GoHighLevelWatchNewMessageDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GoHighLevelDataProvider module
public namespace GoHighLevelDataProvider {

#! GoHighLevel message record type
public class GoHighLevelMessageDataType inherits HashDataType {
    public {
        #! Field definitions for GoHighLevel messages
        const Fields = {
            "id": {
                "type": StringType,
                "display_name": "Message ID",
                "short_desc": "Unique identifier of the message",
                "desc": "Unique identifier of the message",
            },
            "type": {
                "type": StringOrNothingType,
                "display_name": "Type",
                "short_desc": "The message type",
                "desc": "Message type: `SMS`, `Email`, `WhatsApp`, `FB`, `IG`, `Live_Chat`",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "SMS", "desc": "SMS message"},
                    <AllowedValueInfo>{"value": "Email", "desc": "Email message"},
                    <AllowedValueInfo>{"value": "WhatsApp", "desc": "WhatsApp message"},
                    <AllowedValueInfo>{"value": "FB", "desc": "Facebook message"},
                    <AllowedValueInfo>{"value": "IG", "desc": "Instagram message"},
                    <AllowedValueInfo>{"value": "Live_Chat", "desc": "Live chat message"},
                ),
            },
            "body": {
                "type": StringOrNothingType,
                "display_name": "Body",
                "short_desc": "The message body content",
                "desc": "The message body content",
            },
            "direction": {
                "type": StringOrNothingType,
                "display_name": "Direction",
                "short_desc": "The message direction",
                "desc": "The message direction (`inbound` or `outbound`)",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "inbound", "desc": "Inbound message"},
                    <AllowedValueInfo>{"value": "outbound", "desc": "Outbound message"},
                ),
            },
            "status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "The message delivery status",
                "desc": "The message delivery status",
            },
            "contactId": {
                "type": StringOrNothingType,
                "display_name": "Contact ID",
                "short_desc": "The contact associated with this message",
                "desc": "The contact associated with this message",
            },
            "conversationId": {
                "type": StringOrNothingType,
                "display_name": "Conversation ID",
                "short_desc": "The conversation this message belongs to",
                "desc": "The conversation this message belongs to",
            },
            "dateAdded": {
                "type": DateOrNothingType,
                "display_name": "Date added",
                "short_desc": "Timestamp when the message was created",
                "desc": "Timestamp when the message was created",
            },
            "messageType": {
                "type": StringOrNothingType,
                "display_name": "Message type",
                "short_desc": "The type classification of the message",
                "desc": "The type classification of the message",
            },
            "locationId": {
                "type": StringOrNothingType,
                "display_name": "Location ID",
                "short_desc": "The location/sub-account ID",
                "desc": "The location/sub-account ID",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(Fields);
    }
}

#! Watch for new inbound messages in GoHighLevel
public class GoHighLevelWatchNewMessageDataProvider inherits GoHighLevelWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_MESSAGE,
            "desc": "Watch for new inbound messages in GoHighLevel",
            "type": "GoHighLevelWatchNewMessageDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };

        #! The OAuth2 scope that the connection needs to read messages
        const MessageScope = "conversations/message.readonly";

        #! The names of the types of messages by the values of the service
        const MessageTypes = {
            "TYPE_SMS": "SMS",
            "TYPE_EMAIL": "Email",
            "TYPE_WHATSAPP": "WhatsApp",
            "TYPE_FACEBOOK": "FB",
            "TYPE_INSTAGRAM": "IG",
            "TYPE_LIVE_CHAT": "Live_Chat",
        };
    }

    #! Creates the object with a REST client
    constructor(GoHighLevelRestClient::GoHighLevelRestClientIo rest, *hash<auto> options)
            : GoHighLevelWatchDataProviderBase(rest, options) {
    }

    #! Returns the provider name
    string getName() {
        return EVENT_NEW_MESSAGE;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Watch for new inbound messages in GoHighLevel";
    }

    #! Returns the configuration that defines the feed, with a version
    /** Version 2 is the feed of the messages by the time when they were added. A position that was saved before is
        one of the conversations by their last message, and does not fit; with the version, a host does not find it, and
        the event starts as a new one does
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return (GoHighLevelWatchDataProviderBase::getWatchStreamIdentityImpl() ?? {}) + {"version": 2};
    }

    #! Fetches the inbound messages that were added at or after the given date
    /** The service lists the conversations whose last message was sent in a range of time, and the messages of one
        conversation, so that all new messages of a conversation are returned
    */
    private list<hash<auto>> fetchRecords(date since) {
        # a message that is received while the conversations are read is left to the next look
        date look = now_us();
        list<hash<auto>> rv = ();
        foreach string id in (fetchConversations(since)) {
            hash<auto!> params = {"limit": DefaultPageSize};
            hash<string, bool> seen = {};
            int page = 0;
            while (True) {
                hash<auto> page_info = fetchMessages(id, params);
                *list<auto> recent = select page_info.messages, (getRecordTimestamp($1) ?? since) >= since;
                map rv += getMessage($1), recent, $1.direction == "inbound";
                # the next page has older messages
                if (!page_info.nextPage || !recent) {
                    break;
                }
                AbstractDataProvider::checkPaginationProgress(\seen, string(page_info.lastMessageId), ++page);
                params.lastMessageId = page_info.lastMessageId;
            }
        }
        return select rv, isOlderThanLook($1, look);
    }

    #! Returns a page of the messages of a conversation
    /** The conversations are listed with a scope that the connection has by default, and their messages are not, so a
        refusal here names the scope
    */
    private hash<auto> fetchMessages(string id, hash<auto> params) {
        try {
            return doGet("conversations/" + encode_url(id, True) + "/messages", params).messages ?? {};
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "REST-RESPONSE-ERROR" && (ex.arg.status_code == 401 || ex.arg.status_code == 403)) {
                throw "GOHIGHLEVEL-SCOPE-ERROR", sprintf("the service refuses to give the messages of a conversation; "
                    "the connection needs the OAuth2 scope \"%s\", which is not one of its default scopes: %s",
                    MessageScope, ex.desc), ex.arg;
            }
            rethrow;
        }
    }

    #! Returns the IDs of the conversations whose last message was sent at or after the given date
    /** The next page starts at the time of the last conversation of the page before, so that no conversation is left
        out if several have their last message at the same time
    */
    private list<string> fetchConversations(date since) {
        hash<auto!> params = {
            "lastMessageDateStart": getEpochMilliseconds(since),
            "sortBy": "last_message_date",
            "sort": "asc",
            "limit": DefaultPageSize,
        };
        hash<string, bool> rv = {};
        hash<string, bool> seen = {};
        int page = 0;
        while (True) {
            *list<auto> conversations = doGet("conversations/search", params).conversations;
            map rv{$1.id} = True, conversations;
            if (conversations.size() < DefaultPageSize) {
                break;
            }
            hash<auto> last = conversations.last();
            int time = last.sort ? int(last.sort[0]) : getEpochMilliseconds(date(last.lastMessageDate));
            AbstractDataProvider::checkPaginationProgress(\seen, string(time), ++page);
            params.lastMessageDateStart = time;
        }
        return keys rv;
    }

    #! Returns a message with the name of its type
    /** The service gives the type as a number, and its name in \c messageType
    */
    private static hash<auto> getMessage(hash<auto> message) {
        return message - "type" + (MessageTypes{message.messageType}
            ? {"type": MessageTypes{message.messageType}}
            : NOTHING);
    }

    #! All messages of the conversations are read, so the example data uses only a short time
    private list<int> getExampleDays() {
        return (1,);
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_NEW_MESSAGE;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the data type for message event records
    private AbstractDataProviderType getRecordDataType() {
        return new GoHighLevelMessageDataType();
    }

    #! Returns fake example data for messages
    private hash<auto> getFakeExampleData() {
        return {
            "id": "EXAMPLE_MESSAGE_12345",
            "type": "SMS",
            "body": "Hello, I would like to schedule an appointment.",
            "direction": "inbound",
            "status": "delivered",
            "contactId": "EXAMPLE_CONTACT_12345",
            "conversationId": "EXAMPLE_CONVERSATION_12345",
            "dateAdded": "2026-01-30T10:30:00.000Z",
            "messageType": "TYPE_SMS",
            "locationId": "EXAMPLE_LOCATION_12345",
        };
    }
}

} # namespace GoHighLevelDataProvider
