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
#! Gmail attachment matched event
public const EVENT_ATTACHMENT_MATCHED = "ATTACHMENT-MATCHED";

#! Raises \c ATTACHMENT-MATCHED for each attachment that matches the optional filename pattern
public class GmailAttachmentWatchDataProvider inherits GmailMessageWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "watch-attachment",
            "desc": "Gmail message attachment watch data provider",
            "type": "GmailAttachmentWatchDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_observable": True,
        };

        #! Constructor options
        const ConstructorOptions = GmailMessageWatchDataProviderBase::ConstructorOptions - "retrieve_attachments" + {
            "attachment_glob": <DataProviderOptionInfo>{
                "display_name": "Attachment file pattern",
                "short_desc": "An optional filename pattern (glob) for matching attachments",
                "desc": "An optional filename pattern (glob) for matching attachments; if not set, then all "
                    "attachments are reported; if set, then only attachments matching the pattern are reported; by "
                    "default, the glob pattern is case-insensitive; to make it case-sensitive, set the `ignore_case` "
                    "option to `false`",
                "type": (AbstractDataProviderTypeMap."string",),
                "example_value": "*.csv",
            },
            "ignore_case": <DataProviderOptionInfo>{
                "display_name": "Ignore glob case?",
                "short_desc": "Ignore case in globs",
                "desc": "Ignore case in globs; ignored if `attachment_glob` is not set",
                "type": (AbstractDataProviderTypeMap."bool",),
                "default_value": True,
            },
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! Glob for matching attachment filenames
        string attachment_glob;

        #! Regular expression for matching attachment filenames
        string attachment_regex;

        #! Regular expression match flags
        int re_flags = RE_Unicode;
    }

    #! Creates the object from a REST connection
    constructor(GoogleRestClient::GoogleRestClientIo rest, *hash<auto> options)
            : GmailMessageWatchDataProviderBase(rest, ConstructorOptions, options) {
        retrieve_attachments = True;
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Google data %s provider for `%s`", ProviderInfo.name, rest.getSafeUrl());
    }

    #! Process constructor options
    private processOptions(*hash<auto> copts) {
        GmailMessageWatchDataProviderBase::processOptions(copts);
        if (copts.attachment_glob.val()) {
            attachment_glob = copts.attachment_glob;
            if (copts.attachment_glob == "*") {
                return;
            }
            attachment_regex = copts.attachment_glob;

            # replace . -> \.
            attachment_regex =~ s/\./\\./g;
            # replace ? -> .
            attachment_regex =~ s/\?/./g;
            # replace * -> .*
            attachment_regex =~ s/\*/.*/g;
            attachment_regex = sprintf("^%s$", attachment_regex);
        }
        if (copts.ignore_case) {
            re_flags |= RE_Caseless;
        }
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @note only called if the provider supports the observer pattern / event API
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_ATTACHMENT_MATCHED: <DataProviderMessageInfo>{
                "desc": "An email attachment has been matched",
                "type": GmailAttachmentEventDataType,
            },
        };
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Raise events
    /** @note the ID of the message carrying the attachment is added to each event as
        \c message_id, and the ID of its thread as \c thread_id; without them an event consumer has
        no way to refer back to the source message (to delete or label it after successful
        processing, or to reply in its thread, for example), because the event otherwise carries
        attachment data only
    */
    private messageReceived(hash<auto> msg) {
        int matches;
        # the same for every attachment of the message
        hash<auto> source_info = GmailAttachmentWatchDataProvider::getSourceInfo(msg);
        foreach hash<auto> att in (msg.attachments) {
            if (attachment_regex && (!att.filename.val() || !regex(att.filename, attachment_regex, re_flags))) {
                LoggerWrapper::debug("Gmail: skipping attachment with filename %y; does not match glob: %y",
                    att.filename, attachment_glob);
                continue;
            }
            notifyObservers(EVENT_ATTACHMENT_MATCHED, att + source_info);
            ++matches;
        }
        LoggerWrapper::info("Gmail: message %y matched attachments: %d/%d", msg.id, matches, msg.attachments.size());
    }

    #! Returns example data for the given observable event
    /** @param event_id the event ID of the event

        @return example data for the given observable event

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.0
    */
    private auto getExampleEventDataImpl(string event_id) {
        *hash<auto> msg = getExampleMessage();
        if (msg.attachments) {
            # must match the shape raised by messageReceived(), including the source message and thread IDs
            return msg.attachments[0] + GmailAttachmentWatchDataProvider::getSourceInfo(msg);
        }
        return AbstractDataProvider::getExampleEventDataImpl(event_id);
    }

    #! Returns the source message fields carried by every attachment event
    /** @param msg the Gmail message carrying the attachment

        @return a hash with \c message_id and \c thread_id

        @since GmailDataProvider 1.2
    */
    static hash<auto> getSourceInfo(hash<auto> msg) {
        return {
            "message_id": msg.id,
            "thread_id": msg.threadId,
        };
    }
}

#! Attachment event data type
public class GmailAttachmentEventDataType inherits HashDataType {
    public {
        const Fields = {
            "message_id": {
                "display_name": "Message ID",
                "short_desc": "The ID of the Gmail message carrying the attachment",
                "desc": "The ID of the Gmail message carrying the attachment; use this to refer back to the "
                    "source message after processing the attachment - to delete or label it, for example - "
                    "with the `make-api-call` action.  Always set on events raised by this provider",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "thread_id": {
                "display_name": "Thread ID",
                "short_desc": "The ID of the Gmail thread of the message carrying the attachment",
                "desc": "The ID of the Gmail thread of the message carrying the attachment; pass it as "
                    "`thread_id` to the `send-message` or `create-draft` action to answer in the same "
                    "conversation. Always set on events raised by this provider",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "hdr": {
                "display_name": "Headers",
                "short_desc": "Attachment headers, if any",
                "desc": "Attachment headers, if any",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "content_type": {
                "display_name": "MIME type",
                "short_desc": "MIME Content-Type for the attachment, if present",
                "desc": "MIME `Content-Type` for the attachment, if present",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "filename": {
                "display_name": "File name",
                "short_desc": "The file name for the attachment, if present",
                "desc": "The file name for the attachment, if present in the `Content-Disposition` header",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "encoding": {
                "display_name": "Character encoding",
                "short_desc": "The character encoding for the attachment, if present",
                "desc": "The character encoding for the attachment, if provided by a `charset` value in the "
                    "`Content-Type` header",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "body": {
                "display_name": "Attachment body",
                "short_desc": "Attachment file data",
                "desc": "Attachment file data; this is a string if the mime type is known to be a text type, "
                    "otherwise this is binary data",
                "type": AbstractDataProviderTypeMap."data",
            },
        };
    }
    constructor() : HashDataType("GmailAttachmentEvent") {
        addQoreFields(Fields);
    }
}

#! Attachment event data type constant
public const GmailAttachmentEventDataType = new GmailAttachmentEventDataType();
}
