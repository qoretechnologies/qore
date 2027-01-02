# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GmailDataProvider module definition

/* GmailMessageWatchDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GmailDataProvider module
public namespace GmailDataProvider {
#! Gmail email matched event
public const EVENT_EMAIL_MATCHED = "EMAIL-MATCHED";

#! Raises \c EMAIL-MATCHED for each matching Gmail message
public class GmailMessageWatchDataProvider inherits GmailMessageWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "watch",
            "desc": "Gmail message watch data provider",
            "type": "GmailMessageWatchDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_observable": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private:internal {
        #! The message event type, shared by every caller; built on first use as library code (qore#8971)
        static *GmailMessageEventDataType gmailMessageEventDataType;

        #! Why the capability that builds the type could not be created, if it could not
        static *string event_type_build_error;

        #! The capability that builds the type as trusted library code, for any caller
        static *code event_type_build = GmailMessageWatchDataProvider::initEventTypeBuild(
            \GmailMessageWatchDataProvider::buildMessageEventType());

        #! Serializes the store of the type
        static Mutex event_type_lck();

%ifdef QoreDebug
        #! Called by the build before it builds the type, to hold concurrent builds at one point (tests; debug builds)
        static *code event_type_build_hook;
%endif
    }

    #! Creates the object from a REST connection
    constructor(GoogleRestClient::GoogleRestClientIo rest, *hash<auto> options)
            : GmailMessageWatchDataProviderBase(rest, ConstructorOptions, options) {
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Google data %s provider for `%s`", ProviderInfo.name, rest.getSafeUrl());
    }

    #! Returns the message event data type
    /** The type is built from the module's own data (the Gmail Discovery document shipped with
        GoogleDataProvider) and is shared by every caller: it is built as library code, so a first call by code
        that the sandbox of an isolation domain governs, or by restricted code, gets the same type that trusted
        code's first call builds, which no tenant owns (see DataProvider::runLibraryBuild()); two callers that
        build it at once get the type that was stored first
    */
    static AbstractDataProviderType getMessageEventType() {
        return gmailMessageEventDataType ?? cast<GmailMessageEventDataType>(DataProvider::runLibraryBuild(
            event_type_build, \GmailMessageWatchDataProvider::buildMessageEventType(), NOTHING,
            event_type_build_error));
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the hook that the builds of the message event type call before they build it; a debug build of the library
    #! only
    /** For tests that hold concurrent builds at one point: the hook runs in the trusted builds that every later
        caller starts, so only trusted code with process control can set it, and the method exists only in a debug
        build of the library

        @param hook the hook, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static setEventTypeBuildHook(*code hook) [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted with PO_NO_PROCESS_CONTROL; restricted Programs
        # load this module, so it does not call Program::getCallerCapabilityMask(), which is of that domain itself
        SandboxManager::checkProcessWideRegistrationOf("set the message event type build hook of GmailDataProvider",
            hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the message event type build hook of GmailDataProvider from a "
                "context with restricted process control";
        }
        event_type_build_hook = hook;
    }
    #! @endcond
%endif

    #! Builds the message event type, and keeps the first one that is stored; the build has no input from the caller
    private:internal static GmailMessageEventDataType buildMessageEventType() {
%ifdef QoreDebug
        *code hook = event_type_build_hook;
        if (hook) {
            hook();
        }
%endif
        # built before the lock is taken, as it takes the locks of the Google schema caches
        GmailMessageEventDataType type();
        # shared by every caller, which cannot change it (qore#6843)
        type.freeze();
        AutoLock al(event_type_lck);
        return gmailMessageEventDataType ?? (gmailMessageEventDataType = type);
    }

    #! Creates the capability that builds the type as library code; records why if it cannot be created
    private:internal static *code initEventTypeBuild(code callback) {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall", callback);
        } catch (hash<ExceptionInfo> ex) {
            event_type_build_error = sprintf("%s: %s", ex.err, ex.desc);
        }
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @note only called if the provider supports the observer pattern / event API
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_EMAIL_MATCHED: <DataProviderMessageInfo>{
                "desc": "An email has been matched",
                "type": getMessageEventType(),
            },
        };
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Raise events
    private messageReceived(hash<auto> msg) {
        notifyObservers(EVENT_EMAIL_MATCHED, msg);
    }

    #! Returns example data for the given observable event
    /** @param event_id the event ID of the event

        @return example data for the given observable event

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.0
    */
    private auto getExampleEventDataImpl(string event_id) {
        if (*hash<auto> msg = getExampleMessage()) {
            return msg;
        }
        return AbstractDataProvider::getExampleEventDataImpl(event_id);
    }
}

#! Event data type for new gmail events
public class GmailMessageEventDataType inherits HashDataType {
    public {
        const Fields = {
            "Subject": {
                "display_name": "Subject",
                "short_desc": "Email subject",
                "desc": "Email subject",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "From": {
                "display_name": "From address",
                "short_desc": "From address",
                "desc": "From address",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "To": {
                "display_name": "To addresses",
                "short_desc": "To addreses",
                "desc": "To addresses",
                "type": new SoftListDataType("*StringList", AbstractDataProviderTypeMap."string", True),
            },
            "Cc": {
                "display_name": "CC addresses",
                "short_desc": "CC addresses",
                "desc": "CC - Carbon Copy addresses",
                "type": new SoftListDataType("*StringList", AbstractDataProviderTypeMap."string", True),
            },
            "Bcc": {
                "display_name": "BCC addresses",
                "short_desc": "BCC addresses",
                "desc": "BCC - Blind Carbon Copy addresses",
                "type": new SoftListDataType("*StringList", AbstractDataProviderTypeMap."string", True),
            },
            "Return-Path": {
                "display_name": "Email return / bounce path",
                "short_desc": "This is the address where email servers should send non-delivery notifications",
                "desc": "This is the address where email servers should send non-delivery notifications",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "Date": {
                "display_name": "Client send date",
                "short_desc": "The date the client sets in the email that should indicate when the email was sent",
                "desc": "The date the client sets in the email that should indicate when the email was sent",
                "type": AbstractDataProviderTypeMap."*date",
            },
            "Delivered-To": {
                "display_name": "Delivered to",
                "short_desc": "The email address the email server delivered the email to",
                "desc": "The email address the email server delivered the email to",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "Message-ID": {
                "display_name": "unique email ID",
                "short_desc": "A unique ID for this email",
                "desc": "A unique ID for this email",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "In-Reply-To": {
                "display_name": "In reply to",
                "short_desc": "The Message-ID of the email this email replies to",
                "desc": "The `Message-ID` of the email this email replies to, including the angle brackets; to "
                    "answer this email in its thread, pass its own `Message-ID` as `in_reply_to` and its "
                    "`threadId` as `thread_id` to the `send-message` or `create-draft` action",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "References": {
                "display_name": "Email reference ID",
                "short_desc": "A unique ID for any email this email is in reply to",
                "desc": "A unique ID for any email this email is in reply to",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "Content-Type": {
                "display_name": "Content type",
                "short_desc": "The MIME content type set on the content transfer encoding",
                "desc": "The MIME content type set on the content transfer encoding",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "Content-Transfer-Encoding": {
                "display_name": "Content transfer encoding",
                "short_desc": "The content transfer encoding set on the message or attachment",
                "desc": "The content transfer encoding set on the message or attachment",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "User-Agent": {
                "display_name": "Client email user agent",
                "short_desc": "Information about the client application used to send the email",
                "desc": "Information about the client application used to send the email",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };

        const PartFields = Fields{PartHeaders};

        const PartHeaders = (
            "Content-Type",
            "Content-Transfer-Encoding",
        );
    }

    constructor() : HashDataType("GmailWatchMessage") {
        HashDataType t = GoogleDataProviderBase::getTypeForSchema(GoogleDiscoveryGmailApiName, "Message");
        # the type and the fields of Google's type are shared by every caller and frozen: they are never changed here;
        # each field and type that this type changes is a copy that replaces the original in a copy of its holder
        # (qore#8971)
        hash<string, AbstractDataField> fields = t.getFields() ?? {};

        if (QoreDataField payload = fields.payload) {
            payload = payload.copy();
            HashDataType pt = payload.getType().copy();
            *hash<string, AbstractDataField> pfields = pt.getFields();

            # update type for "parts" fields
            if (QoreDataField parts = pfields.parts) {
                parts = parts.copy();
                ListDataType part_type = parts.getType();
                HashDataType part_element_type = part_type.getElementType().copy();
                *hash<string, AbstractDataField> pefields = part_element_type.getFields();

                if (QoreDataField headers = pefields.headers) {
                    headers = headers.copy();
                    part_element_type.replaceField(headers);
                    HashDataType header_type();
                    header_type.setDefaultOtherFieldType(AbstractDataProviderTypeMap."string");
                    headers.updateFieldType(header_type);

                    # add direct fields for important values
                    map header_type.addField(new QoreDataField({
                        "name": $1.key,
                    } + $1.value)), PartFields.pairIterator();
                }

                part_type = part_type.copyWithElementType(part_element_type);
                parts.updateFieldType(part_type);
                # parts can be nested to any depth: the parts of a part have the changed type as well
                part_element_type.replaceField(parts);
                pt.replaceField(parts);
            }

            # update type for "headers" field
            if (QoreDataField headers = pfields.headers) {
                headers = headers.copy();
                HashDataType header_type();
                header_type.setDefaultOtherFieldType(AbstractDataProviderTypeMap."string");
                headers.updateFieldType(header_type);

                # add direct fields for important values
                map header_type.addField(new QoreDataField({
                    "name": $1.key,
                } + $1.value)), Fields.pairIterator();
                pt.replaceField(headers);
            }

            payload.updateFieldType(pt);
            fields.payload = payload;
        }

        map addField($1), fields.iterator();
        addField(new QoreDataField({
            "name": "attachments",
            "display_name": "Attachments",
            "short_desc": "Message attachments",
            "desc": "Message attachments",
            "type": new ListDataType("AttachmentList", new GmailAttachmentEventDataType(), True),
        }));
        addField(new QoreDataField({
            "name": "superseded_count",
            "display_name": "Superseded message count",
            "short_desc": "How many older messages this event collapsed away",
            "desc": "How many older messages this event collapsed away.\n\n"
                "Only present when the watch runs with `snapshot_mode` set and this event stood in for a "
                "backlog; a consumer can use it to tell a collapsed event from an ordinary one",
            "type": AbstractDataProviderTypeMap."*int",
        }));
        addField(new QoreDataField({
            "name": "superseded_ids",
            "display_name": "Superseded message IDs",
            "short_desc": "The IDs of the older messages this event collapsed away",
            "desc": "The IDs of the older messages this event collapsed away, oldest first.\n\n"
                "Only present when the watch runs with `snapshot_mode` set. The messages are still "
                "addressable with the `trash-message` and `delete-message` actions unless the watch's "
                "`superseded_action` option already removed them",
            "type": new ListDataType("SupersededMessageIdList", AbstractDataProviderTypeMap."string", True),
        }));
    }
}
}
