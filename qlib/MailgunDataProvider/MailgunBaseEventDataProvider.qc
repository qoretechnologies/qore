# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MailgunDataProvider module definition

/*  MailgunBaseEventDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the MailgunDataProvider module
public namespace MailgunDataProvider {

#! Base class for Mailgun event data providers
/** This abstract class provides common functionality for all Mailgun webhook-based event providers.

    Mailgun webhooks are registered per-domain and deliver events via HTTP POST with HMAC-SHA256 signatures.
*/
public class MailgunBaseEventDataProvider inherits MailgunDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Local options (event-specific only - for use when REST client is provided)
        const LocalOptions = {
            "domain": <DataProviderOptionInfo>{
                "display_name": "Domain",
                "short_desc": "The domain to watch for events",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The Mailgun domain to monitor for events. If not specified, uses the connection's default domain.",
                "ref_data": "domains",
            },
        };

        #! The name of the event that Mailgun sends for all delivery failures
        const FailedEvent = "failed";

        #! The severity of a delivery failure in the events of each event type for failures
        const FailureSeverities = {
            EVENT_PERMANENT_FAIL: "permanent",
            EVENT_TEMPORARY_FAIL: "temporary",
        };
    }

    private {
        #! Domain to watch
        *string domain;

        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! Mailgun webhook name (the event type)
        *string webhook_name;

        #! The REST client that registered the webhook
        *MailgunRestClient::MailgunRestClientIo webhook_rest;
    }

    #! Creates the object with a REST client
    constructor(MailgunRestClient::MailgunRestClientIo rest, *string api_domain, *hash<auto> options)
            : MailgunDataProviderBase(rest, api_domain) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions, options);
        # the domain of the action goes before the one of the connection; the form of an action names it "api_domain"
        copts = DataProviderDataContextHelper::getOptions({"domain": True, "api_domain": True}, copts);
        auto id = copts.domain ?? copts.api_domain;
        if (id) {
            domain = id.value ?? id;
        } else {
            domain = api_domain;
        }
    }

    #! Stops observing and deletes the object
    destructor() {
        stopEventsIntern();
    }

    #! Sets the logger of the data provider and of its REST clients
    /** A trigger that runs has two of them after a change of its connection: the new one, and the one that registered the
        webhook, which can be needed to remove it. Each gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the client of an unchanged connection is not listed twice
        *MailgunRestClient::MailgunRestClientIo cur_webhook_rest = webhook_rest;
        if (cur_webhook_rest && cur_webhook_rest == rest) {
            remove cur_webhook_rest;
        }
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, cur_webhook_rest));
    }

    #! Returns the event type that this provider handles
    /** Must be overridden by subclasses */
    abstract string getEventType();

    #! Returns the event data type
    /** Must be overridden by subclasses */
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # Get domain from context if not provided
        if (!domain) {
            *hash<auto> ctx = DataProvider::DataProviderDataContextHelper::getHash();
            # Check both "domain" (LocalOptions) and "api_domain" (BaseConstructorOptions)
            if (ctx.domain) {
                domain = ctx.domain;
            } else if (ctx.api_domain) {
                domain = ctx.api_domain;
            }
        }
        if (!domain) {
            throw "MAILGUN-ERROR", "domain is required to watch for events";
        }

        # Create local webhook endpoint
        webhook_info = DataProvider::DataProviderWebhook::createWebhook({
            "method": "POST",
            "callback": \handleWebhookEvent(),
        });

        # Mailgun webhook names are the event types
        webhook_name = getEventType();

        # Register webhook with Mailgun
        try {
            hash<auto> body = {
                "id": webhook_name,
                "url": webhook_info.url,
            };

            webhook_rest = rest;
            hash<auto> response = doPostFormEncoded(sprintf("%s/domains/%s/webhooks", ApiV3, domain), body);

            log(LoggerLevel::INFO, "MailgunBaseEventDataProvider: registered webhook %y for %s events on domain %s",
                DataProviderWebhook::getMaskedUrl(webhook_info.url), webhook_name, domain);
        } catch (hash<ExceptionInfo> ex) {
            # Clean up local webhook on failure
            if (webhook_info) {
                DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
                remove webhook_info;
            }
            # a trigger that could not stop, such as after a crash, leaves its address there
            if (ex.err == "REST-RESPONSE-ERROR" && get_exception_arg_hash(ex.arg).status_code == 400) {
                rethrow ex.err, sprintf("%s; Mailgun takes up to three addresses for an event of a domain: if the "
                    "domain %y has three for %y already, remove those that are no longer used in Mailgun under "
                    "\"Webhooks\", and start the trigger again", ex.desc, domain, webhook_name), ex.arg;
            }
            rethrow;
        }
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        string event_type = getEventType();
        return {
            event_type: <DataProviderMessageInfo>{
                "desc": sprintf("A %s event has occurred", event_type),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example data for the given observable event
    private auto getExampleEventDataImpl(string event_id) {
        return {
            "event": getEventType(),
            "timestamp": now_us().toFloat(),
            "id": "example-event-id-12345",
            "recipient": "user@example.com",
            "message": {
                "headers": {
                    "message-id": "<example@mail.example.com>",
                    "subject": "Example Email",
                    "from": "sender@example.com",
                    "to": "user@example.com",
                },
            },
            "tags": ("tag1", "tag2"),
        };
    }

    #! Stops the webhook and cleans up
    private stopEventsIntern() {
        # Remove this trigger's own address from Mailgun first: a webhook of a domain has up to three addresses, and
        # the request of version 3 of the API to delete it removes those of other triggers and systems as well
        if (webhook_name && domain && webhook_info) {
            string path = sprintf("%s/domains/%s/webhooks?url=%s", ApiV4, domain, encode_url(webhook_info.url, True));
            # if the connection was changed since the start, the new client can have another account or region, where
            # the webhook is not known, and the key of the client that registered it can be invalid: try both
            list<MailgunRestClient::MailgunRestClientIo> clients = (rest,);
            if (webhook_rest && webhook_rest != rest) {
                clients += webhook_rest;
            }
            list<string> errors = ();
            foreach MailgunRestClient::MailgunRestClientIo client in (clients) {
                try {
                    doDeleteWith(client, path);
                    errors = ();
                    log(LoggerLevel::INFO, "MailgunBaseEventDataProvider: deleted the address of this trigger from "
                        "the Mailgun webhook %s for domain %s", webhook_name, domain);
                    break;
                } catch (hash<ExceptionInfo> ex) {
                    errors += http_get_masked_exception_string(ex);
                }
            }
            foreach string error in (errors) {
                log(LoggerLevel::ERROR, "MailgunBaseEventDataProvider: error deleting Mailgun webhook: %s", error);
            }
            remove webhook_name;
            remove webhook_rest;
        }

        # Delete local webhook endpoint
        if (webhook_info) {
            DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
            remove webhook_info;
        }
    }

    #! Handle incoming webhook events from Mailgun
    private handleWebhookEvent(hash<auto> payload) {
        string event_type = getEventType();
        log(LoggerLevel::DEBUG, "handleWebhookEvent: received %s event for domain %s", event_type, domain);

        # Verify webhook signature for security
        if (!verifyWebhookSignature(payload)) {
            log(LoggerLevel::ERROR, "handleWebhookEvent: invalid webhook signature, rejecting event");
            return;
        }

        # Mailgun webhook payload contains event-data
        hash<auto> event_data = payload."event-data" ?? payload;

        # Filter by event type if needed
        if (!isExpectedEvent(event_data)) {
            log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring event type %y with severity %y (expecting %s)",
                event_data.event, event_data.severity, event_type);
            return;
        }

        # Transform to standard format
        hash<auto> transformed = {
            "event": event_type,
            "timestamp": event_data.timestamp,
            "id": event_data.id,
            "recipient": event_data.recipient,
            "message": event_data.message,
            "tags": event_data.tags,
            "campaigns": event_data.campaigns,
            "user-variables": event_data."user-variables",
        };

        # Add event-specific fields
        transformed += getEventSpecificFields(event_data);

        notifyObservers(event_type, transformed);
    }

    #! Returns True if the event is of the type that this provider handles
    /** Mailgun names the webhooks for delivery failures \c permanent_fail and \c temporary_fail, but the events that it
        sends to them \c failed, with a \c severity.  An event without a name is expected

        @param event_data the data of the event

        @return True if the event is of the type that this provider handles
    */
    private bool isExpectedEvent(hash<auto> event_data) {
        string event_type = getEventType();
        if (!event_data.event || event_data.event == event_type) {
            return True;
        }
        *string severity = FailureSeverities{event_type};
        return severity && event_data.event == FailedEvent && (event_data.severity ?? severity) == severity;
    }

    #! Verifies the Mailgun webhook signature
    /** Mailgun signs webhooks using HMAC-SHA256 with the webhook signing key of the account, which is another key than
        the API key in most accounts.
        The signature is computed as: HMAC-SHA256(timestamp + token, signing_key)

        @param payload the webhook payload containing the signature block
        @return True if signature is valid, False otherwise
    */
    private bool verifyWebhookSignature(hash<auto> payload) {
        # Get the signature block from the payload
        *hash<auto> sig = payload.signature;
        if (!sig) {
            log(LoggerLevel::WARN, "verifyWebhookSignature: no signature block in payload");
            return False;
        }

        # Extract signature components
        *string timestamp = string(sig.timestamp);
        *string token = sig.token;
        *string signature = sig.signature;

        if (!timestamp || !token || !signature) {
            log(LoggerLevel::WARN, "verifyWebhookSignature: missing signature components");
            return False;
        }

        # the key is read once, as a change of the connection can replace it at any time
        *string signing_key = webhook_signing_key;
        if (!signing_key) {
            # only possible if code set an empty key: a connection and a client always have an API key
            log(LoggerLevel::ERROR, "verifyWebhookSignature: no webhook signing key is set, so no event can be "
                "verified");
            return False;
        }

        # Compute the expected signature: HMAC-SHA256 over timestamp + token, keyed with the signing key
        # NOTE: the arguments to hmac() are (algorithm, data, key), and this passed the key as the data and
        # the data as the key, so the digest never matched and every genuine delivery was rejected
        if (!DataProvider::WebhookSignature::verify(<DataProvider::WebhookSignatureInfo>{
            "secret": signing_key,
            "payload": timestamp + token,
            "signatures": signature,
        })) {
            if (has_signing_key) {
                log(LoggerLevel::WARN, "verifyWebhookSignature: signature mismatch with the webhook signing key of the "
                    "connection");
            } else {
                log(LoggerLevel::ERROR, "verifyWebhookSignature: signature mismatch with the API key: the webhook "
                    "signing key is missing in the connection; copy the HTTP webhook signing key from Settings > API "
                    "Security in Mailgun to the \"webhook_signing_key\" option of the connection");
            }
            return False;
        }

        log(LoggerLevel::DEBUG, "verifyWebhookSignature: signature verified successfully");
        return True;
    }

    #! Returns event-specific fields from the payload
    /** Can be overridden by subclasses to extract additional fields */
    private hash<auto> getEventSpecificFields(hash<auto> event_data) {
        return {};
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

} # namespace MailgunDataProvider
