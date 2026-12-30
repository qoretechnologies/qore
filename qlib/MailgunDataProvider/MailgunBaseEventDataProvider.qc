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

    Mailgun signs only a time and a token, and not the event.  A trigger therefore takes a token once: the same
    delivery is ignored if it comes again, and another event with the same token is refused.  An event whose time is
    more than @ref SignatureTolerance away from the time here is refused as well.  Each trigger knows only the tokens
    that came to it, as long as it exists, and up to the last @ref MaxTokens of them: with more events than that within
    the time, the oldest ones are not known any more.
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

        #! How far the signed time of an event can be away from the time here
        /** Mailgun sends a delivery that failed again for 8 hours, and its documentation does not say if the time of a
            repeated delivery is a new one, so this is one hour more
        */
        const SignatureTolerance = 9h;

        #! The number of the tokens of deliveries that a trigger knows at most
        const MaxTokens = 20000;

        #! The reason for refusing another event with a token that was used
        const OtherEventText = "its token was used for another event; Mailgun makes a new one for each event";
    }

    private {
        #! Domain to watch
        *string domain;

        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! Mailgun webhook name (the event type)
        *string webhook_name;

        #! The tokens of the deliveries that were taken in
        MailgunWebhookTokens tokens(MaxTokens, 2 * SignatureTolerance);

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
            "delivery_queue": {
                "accept": \acceptDelivery(),
                "process": \processDelivery(),
                "id_path": ("event-data", "id"),
                "id_retention_secs": get_duration_seconds(2 * SignatureTolerance),
            },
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
    private handleWebhookEvent(auto payload) {
        log(LoggerLevel::DEBUG, "handleWebhookEvent: received %s event for domain %s", getEventType(), domain);

        if (*string refusal = checkDelivery(payload)) {
            logRefusal(refusal);
            return;
        }
        hash<auto> event_data = getEventData(payload);
        string token = payload.signature.token;
        string digest = getDigest(event_data);
        # the token is only used up when the event was taken in: after an error, Mailgun can send it again
        MailgunWebhookTokens used = tokens;
        switch (used.take(token, digest)) {
            case MailgunWebhookTokens::Known:
                log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring an event that came before");
                return;
            case MailgunWebhookTokens::Busy:
                throw "MAILGUN-WEBHOOK-ERROR", "the same event is being processed; it can be sent again later";
            case MailgunWebhookTokens::Other:
                logRefusal(OtherEventText);
                return;
        }
        on_error used.release(token);
        # an event of another type uses up its token as well, or an event of the right type could be made with it
        if (checkEventType(event_data)) {
            reportEvent(event_data);
        }
        used.confirm(token);
    }

    #! Checks a delivery before it is stored by an infrastructure that has a queue for deliveries
    /** Such an infrastructure ignores a delivery whose ID it knows; the same delivery is therefore accepted again if it
        has an ID, as it was possibly not stored the first time.  Mailgun gives each event an ID; one without it is
        accepted once, as nothing else would tell that it came before

        @return the reason if it is refused
    */
    private *string acceptDelivery(auto payload) {
        if (*string refusal = checkDelivery(payload)) {
            return refusal;
        }
        string token = payload.signature.token;
        switch (tokens.take(token, getDigest(getEventData(payload)))) {
            case MailgunWebhookTokens::Known:
            case MailgunWebhookTokens::Busy:
                return hasQueueId(payload) ? NOTHING : "the same event was accepted before";
            case MailgunWebhookTokens::Other:
                return OtherEventText;
        }
        tokens.confirm(token);
    }

    #! Returns True if an infrastructure with a queue finds the ID of a delivery, see "id_path" in observersReady()
    private bool hasQueueId(hash<auto> payload) {
        auto id = payload."event-data".id;
        return id.typeCode() == NT_STRING && id != "";
    }

    #! Reports the event of a delivery that acceptDelivery() accepted
    private processDelivery(auto payload) {
        hash<auto> event_data = getEventData(payload);
        if (checkEventType(event_data)) {
            reportEvent(event_data);
        }
    }

    #! Logs that an event is refused
    /** It is probably lost, as Mailgun does not send it again after an answer without an error; only an event that was
        taken in before, and that comes again in another form, is not
    */
    private logRefusal(string refusal) {
        # without a webhook signing key, the connection has to be changed
        log(has_signing_key && webhook_signing_key.val() ? LoggerLevel::WARN : LoggerLevel::ERROR,
            "handleWebhookEvent: an event of type %s for the domain %s is refused and probably lost: %s",
            getEventType(), domain, refusal);
    }

    #! Returns the event of a delivery that was checked
    private hash<auto> getEventData(auto payload) {
        return payload."event-data" ?? payload;
    }

    #! Returns what tells one event from another
    private string getDigest(hash<auto> event_data) {
        return SHA256(make_json(event_data));
    }

    #! Returns True if the event is of the type that this provider handles, and logs a line for debugging if not
    private bool checkEventType(hash<auto> event_data) {
        if (isExpectedEvent(event_data)) {
            return True;
        }
        log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring event type %y with severity %y (expecting %s)",
            event_data.event, event_data.severity, getEventType());
        return False;
    }

    #! Reports an event
    private reportEvent(hash<auto> event_data) {
        string event_type = getEventType();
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

    #! Verifies a delivery of Mailgun
    /** Mailgun signs webhooks using HMAC-SHA256 with the webhook signing key of the account, which is another key than
        the API key in most accounts.
        The signature is computed as: HMAC-SHA256(timestamp + token, signing_key)

        @param payload the webhook payload containing the signature block

        @return the reason if the delivery is refused, without a value of it
    */
    private *string checkDelivery(auto payload) {
        if (payload.typeCode() != NT_HASH) {
            return "it is no JSON object";
        }
        if (exists payload."event-data" && payload."event-data".typeCode() != NT_HASH) {
            return "it has no event";
        }
        auto sig = payload.signature;
        if (sig.typeCode() != NT_HASH) {
            return "it has no signature";
        }
        auto time = sig.timestamp;
        # Mailgun sends the time as a string
        string timestamp = time.typeCode() == NT_STRING || time.typeCode() == NT_INT ? time.toString() : "";
        if (sig.token.typeCode() != NT_STRING || !sig.token.val()
            || sig.signature.typeCode() != NT_STRING || !sig.signature.val()
            # up to 11 digits: a longer one would not be a time that can be compared
            || timestamp == "" || timestamp.size() > 11 || trim(timestamp, "0123456789") != "") {
            return "its signature has no valid time, token or value";
        }

        # the key is read once, as a change of the connection can replace it at any time
        *string signing_key = webhook_signing_key;
        if (!signing_key) {
            # only possible if code set an empty key: a connection and a client always have an API key
            return "no webhook signing key is set, so no event can be verified";
        }

        hash<DataProvider::WebhookSignatureInfo> info = <DataProvider::WebhookSignatureInfo>{
            "secret": signing_key,
            "payload": timestamp + sig.token,
            "signatures": sig.signature,
        };
        if (!DataProvider::WebhookSignature::verify(info)) {
            return has_signing_key
                ? "signature mismatch with the webhook signing key of the connection, which is probably wrong; "
                    "copy the HTTP webhook signing key from Settings > API Security in Mailgun to the "
                    "\"webhook_signing_key\" option of the connection"
                : "signature mismatch with the API key: the webhook signing key is missing in the connection; copy the "
                    "HTTP webhook signing key from Settings > API Security in Mailgun to the \"webhook_signing_key\" "
                    "option of the connection";
        }
        info.timestamp = gmtime(timestamp.toInt());
        info.tolerance = SignatureTolerance;
        if (!DataProvider::WebhookSignature::verify(info)) {
            return sprintf("the time of its signature is more than %d hours %s; if this is not an old delivery, the "
                "clock of this host is probably wrong", get_duration_seconds(SignatureTolerance) / 3600,
                info.timestamp < now_us() ? "ago" : "in the future");
        }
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

#! The tokens of the deliveries that a trigger took in
/** All methods are short and wait for nothing but each other

    @since %MailgunDataProvider 1.10
*/
public class MailgunWebhookTokens {
    public {
        #! The token is new and belongs to the caller, who must call confirm() or release()
        const New = 0;

        #! The same event was taken in with the token
        const Known = 1;

        #! The same event with the token is being processed
        const Busy = 2;

        #! The token belongs to another event
        const Other = 3;
    }

    private:internal {
        #! For each token, in the order in which they came: the digest of its event, if it was taken in, and the time
        hash<string, hash<auto>> tokens();

        #! The number of the tokens that are kept
        int max;

        #! How long a token is kept
        date lifetime;
    }

    #! Creates the object
    /** @param max the number of the tokens that are kept
        @param lifetime how long a token is kept
    */
    constructor(int max, date lifetime) {
        self.max = max;
        self.lifetime = lifetime;
    }

    #! Checks a token and takes it if it is new
    /** @param token the token of a delivery whose signature is right
        @param digest what tells its event from another
        @param now the time at which the delivery came

        @return @ref New, @ref Known, @ref Busy or @ref Other
    */
    synchronized int take(string token, string digest, date now = now_us()) {
        *hash<auto> known = tokens{token};
        if (known) {
            return known.digest != digest ? Other : (known.confirmed ? Known : Busy);
        }
        date oldest = now - lifetime;
        while (tokens && (tokens.size() >= max || tokens.firstValue().time < oldest)) {
            remove tokens{tokens.firstKey()};
        }
        hash<auto> entry = {"digest": digest, "confirmed": False, "time": now};
        tokens{token} = entry;
        return New;
    }

    #! The event of a token was taken in
    synchronized confirm(string token) {
        if (tokens{token}) {
            tokens{token}.confirmed = True;
        }
    }

    #! The event of a token was not taken in, so that it can come again
    synchronized release(string token) {
        remove tokens{token};
    }
}

} # namespace MailgunDataProvider
