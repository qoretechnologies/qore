# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore PaddleDataProvider module definition

/*  PaddleBaseEventDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the PaddleDataProvider module
public namespace PaddleDataProvider {
#! Base class for Paddle webhook event data providers
/** Registers a notification destination with Paddle when observers are ready, verifies the signature on
    every delivery, and notifies observers for the one event type the subclass watches.

    @section paddleevent_polling Why Webhooks and Not Polling

    The application this module replaces watched Paddle by listing entities ordered by creation time and
    remembering the newest ID seen.  That cannot see anything created and removed between two polls, cannot
    see an update at all, and costs a request per interval whether or not anything happened.  A webhook
    delivery is the event itself, so nothing is inferred and nothing is missed.

    @section paddleevent_verification Signature Verification

    A webhook destination is a URL anyone can post to.  Without verification it would accept a fabricated
    \c transaction.completed - enough to make an integration provision a paid plan nobody paid for - or a
    fabricated \c subscription.canceled, enough to cut off a paying customer.  So a delivery whose signature
    cannot be verified is <b>dropped</b>; there is no configuration that turns this off.

    Paddle gives the secret in its answer to the registration.  A delivery that arrives before this answer is refused
    with an error, so that Paddle sends it again.  This ends with the registration: if it fails, a delivery is only
    dropped.

    Paddle sends a \c Paddle-Signature header holding the time it signed at and an HMAC-SHA256 signature
    over \c "{timestamp}:{body}", as \c "ts=1671552777;h1=eb4d0d…" - semicolon-separated, where Stripe uses
    a comma, and joined with a colon where Stripe uses a full stop.  The timestamp is checked against
    @ref ReplayTolerance so that a captured delivery cannot be replayed indefinitely.

    @note The signature covers the <b>exact bytes</b> Paddle sent.  A body that has been parsed into a hash and
    re-serialized is a different sequence of bytes, so a delivery that arrives already parsed cannot be
    verified and is dropped with an error saying so, rather than being accepted unchecked.

    @section paddleevent_destinations Notification Destinations

    One destination is created per subscribed event type and deleted when the subscription stops.  Paddle
    caps how many destinations an account may have, so an account that subscribes to a great many events at
    once can reach that cap; Paddle reports it, and the error is propagated rather than swallowed.
*/
public class PaddleBaseEventDataProvider inherits AbstractDataProvider, DataProvider::DelayedObservable {
    public {
        #! How old a signed delivery may be before it is treated as a replay
        /** Paddle's own libraries default to five seconds, which is too tight to survive ordinary clock
            skew between Paddle and this host; five minutes matches the tolerance used for other webhook
            sources here and still bounds how long a captured delivery stays usable.
        */
        const ReplayTolerance = 5m;

        #! The header carrying the signature
        const SignatureHeader = "paddle-signature";

        #! The character separating one key/value pair from the next in the signature header
        const SignatureSeparator = ";";

        #! The character joining the timestamp to the body in the signed payload
        const SignaturePayloadSeparator = ":";

        #! The key in the signature header holding the time the payload was signed
        const SignatureTimestampKey = "ts";

        #! The key in the signature header holding an HMAC-SHA256 signature
        const SignatureSchemeKey = "h1";

        #! The Paddle API path for managing notification destinations
        const NotificationSettingPath = "/notification-settings";

        #! The notification destination type for a webhook endpoint
        const NotificationTypeUrl = "url";
    }

    private {
        #! The REST client used for API calls
        *PaddleRestClient::PaddleRestClientIo rest;

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(*PaddleRestClient::PaddleRestClientIo rest) {
        self.rest = rest;
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the data provider name
    string getName() {
        return getEventId();
    }

    #! Returns the Paddle event type this provider watches
    /** ex: \c "transaction.completed"
    */
    abstract string getPaddleEventType();

    #! Returns the data provider event ID
    abstract string getEventId();

    #! Returns a description of what the event means
    abstract string getEventDesc();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        if (!rest) {
            throw "PADDLE-WEBHOOK-ERROR", sprintf("cannot register a notification destination for %y: no REST client "
                "is available", getPaddleEventType());
        }
        PaddleWebhooks webhooks(rest, getLogger());
        hash<auto> body = {
            "description": sprintf("%s %s", PaddleDataProvider::AppName, getEventId()),
            "type": NotificationTypeUrl,
            "subscribed_events": (getPaddleEventType(),),
        };
        # Paddle gives the secret in its answer; a delivery that comes before that cannot be verified
        *string secret;
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SignatureHeader,),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest),
            string sub (string url) {
                hash<auto> webhook = webhooks.registerWebhook(url, body, started);
                secret = webhook.secret;
                return webhook.id;
            }, \webhooks.deleteWebhook(), getLogger(), self.className());
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventId(): <DataProviderMessageInfo>{
                "desc": getEventDesc(),
                "type": AbstractDataProviderTypeMap."hash",
            },
        };
    }

    #! Returns example data for the given observable event
    /** Retrieves a recent real event of this type where possible, so that what is shown is what this
        account actually receives; falls back to a static example when there is none or the call fails.
    */
    private auto getExampleEventDataImpl(string event_id) {
        if (rest) {
            try {
                hash<auto> resp = rest.restGet(sprintf("/events?event_type=%s&per_page=1",
                    getPaddleEventType()));
                if (resp.body.data) {
                    return resp.body.data[0];
                }
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::DEBUG, "%s: could not retrieve a recent %y event: %s", self.className(),
                    getPaddleEventType(), http_get_masked_exception_string(ex));
            }
        }
        return getStaticExampleEvent();
    }

    #! Returns a static example event used when no real one can be retrieved
    private hash<auto> getStaticExampleEvent() {
        return {
            "event_id": "evt_01h8b8b8b8b8b8b8b8b8b8b8b8",
            "notification_id": "ntf_01h8b8b8b8b8b8b8b8b8b8b8b8",
            "event_type": getPaddleEventType(),
            "occurred_at": "2026-08-09T12:00:00.000000Z",
            "data": getExampleObject(),
        };
    }

    #! Returns the example entity carried by this event type
    abstract hash<auto> getExampleObject();

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "type": self.className(),
            "supports_observable": True,
        };
    }

    #! Stops the webhook and removes the notification destination from Paddle
    /** @param last if @ref True, the trigger cannot be started again
    */
    private stopEventsIntern(bool last = False) {
        # another thread can delete the trigger at any time, so all that is needed is read first; nothing that can fail
        # comes before the stop, which deletes the webhook of the infrastructure also if the client is gone
        DataProvider::WebhookTriggerState stopping = state;
        auto client = rest;
        string trigger_name = self.className();
        *LoggerInterface webhook_logger = getLogger();
        stopping.stopWebhook(sub (string id) {
            new PaddleWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handles an incoming webhook delivery
    /** @param request the argument of the callback of the webhook
        @param secret the secret that Paddle signs the deliveries of the webhook with, if it is known already

        @throw PADDLE-WEBHOOK-ERROR the secret is not known yet
    */
    private handleWebhookEvent(auto request, *string secret) {
        *hash<auto> event = verifyAndParse(request, secret);
        if (!event) {
            return;
        }
        # a destination is created per event type, but one can be configured in the Paddle dashboard to
        # send more, and a delivery is not trustworthy input just because it was signed
        if (event.event_type != getPaddleEventType()) {
            log(LoggerLevel::DEBUG, "%s: ignoring event type %y (watching %y)", self.className(),
                event.event_type, getPaddleEventType());
            return;
        }
        log(LoggerLevel::DEBUG, "%s: received %s event %y", self.className(), event.event_type,
            event.event_id);
        notifyObservers(getEventId(), event);
    }

    #! Verifies a delivery's signature and returns the parsed event, or nothing if it must be dropped
    private *hash<auto> verifyAndParse(auto request, *string secret) {
        if (!secret.val()) {
            # an error, so that Paddle sends it again; if the registration fails, no delivery comes here any more
            log(LoggerLevel::WARN, "%s: refusing a delivery that came before the signing secret of the destination",
                self.className());
            throw "PADDLE-WEBHOOK-ERROR", "the delivery came before the answer of Paddle with the signing secret, so "
                "it cannot be verified yet; it can be sent again";
        }

        # the signature covers the exact bytes Paddle sent, so a body that has already been parsed cannot
        # be verified: re-serializing it produces different bytes
        *data body = request.typeCode() == NT_HASH ? DataProvider::WebhookDelivery::getRawBody(request) : NOTHING;
        if (!exists body) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose raw body is not available; the signature "
                "covers the bytes as sent and cannot be checked against a re-serialized body",
                self.className());
            return;
        }

        *string sig_header = DataProvider::WebhookDelivery::getHeader(request, SignatureHeader);
        if (!sig_header.val()) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery without one %s header", self.className(),
                SignatureHeader);
            return;
        }

        hash<string, list<string>> parts = DataProvider::WebhookSignature::parseKeyValueHeader(sig_header,
            SignatureSeparator);
        *string timestamp = parts{SignatureTimestampKey}[0];
        *list<string> signatures = parts{SignatureSchemeKey};
        # the time is a count of seconds; a number that is too long for one is no time
        if (!timestamp.val() || timestamp !~ /^[0-9]{1,11}$/ || !signatures) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose %s header has no valid %y and %y values",
                self.className(), SignatureHeader, SignatureTimestampKey, SignatureSchemeKey);
            return;
        }

        date signed_at = gmtime(timestamp.toInt());
        if (!DataProvider::WebhookSignature::verify(<DataProvider::WebhookSignatureInfo>{
            "secret": secret,
            # Paddle signs the timestamp and the body joined with a ":"
            "payload": binary(timestamp + SignaturePayloadSeparator) + binary(body),
            "signatures": signatures,
            "timestamp": signed_at,
            "tolerance": ReplayTolerance,
        })) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose signature did not verify; it was signed at %y, "
                "which must be within %y of the time of this server", self.className(), signed_at, ReplayTolerance);
            return;
        }

        string refusal;
        *hash<auto> event = DataProvider::WebhookDelivery::getCheckedJson(request, \refusal);
        if (!event) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery: %s", self.className(), refusal);
        }
        return event;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

#! Registers and deletes the notification destination of a trigger at Paddle
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class PaddleWebhooks {
    private:internal {
        #! The REST client
        PaddleRestClient::PaddleRestClientIo rest;

        #! The logger of the trigger
        *LoggerInterface logger;
    }

    #! Creates the object
    constructor(PaddleRestClient::PaddleRestClientIo rest, *LoggerInterface logger) {
        self.rest = rest;
        self.logger = logger;
    }

    #! Registers a notification destination
    /** @param url the address of the webhook
        @param body the other values of the request
        @param state the state of the trigger

        @return \c id, the ID at Paddle, and \c secret, the secret that Paddle signs the deliveries with

        @throw PADDLE-WEBHOOK-ERROR Paddle gave no secret, so deliveries could not be verified; what was registered is
        deleted again
    */
    hash<auto> registerWebhook(string url, hash<auto> body, DataProvider::WebhookTriggerState state) {
        auto answer = rest.restPost(PaddleBaseEventDataProvider::NotificationSettingPath,
            body + {"destination": url}).body;
        # the values are in "data"
        answer = answer.typeCode() == NT_HASH ? answer.data : NOTHING;
        string id = DataProvider::WebhookDelivery::getRegistrationId(answer);
        auto secret = answer.endpoint_secret_key;
        if (secret.typeCode() != NT_STRING || !secret.val()) {
            # what cannot verify is worse than no notification destination at all; if this thread is stopped
            # here, the state of the trigger keeps the ID for the next stop
            bool deleted = False;
            state.unregisterWebhook(sub (string left) { deleted = deleteWebhook(left); }, id, logger,
                "PaddleBaseEventDataProvider");
            throw "PADDLE-WEBHOOK-ERROR", sprintf("Paddle returned no signing secret for the "
                "notification destination %s; deliveries could not be verified%s",
                DataProvider::WebhookTriggerState::getShownRegistration(id), deleted
                    ? "" : "; it may be left at Paddle: delete it in its settings if it is there");
        }
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "PaddleBaseEventDataProvider", url, id,
            body.description);
        return {"id": id, "secret": secret};
    }

    #! Deletes a notification destination; an error of the service is only logged
    /** @param id the ID at Paddle

        @return @ref True if Paddle deleted it, or does not have it any more
    */
    bool deleteWebhook(string id) {
        try {
            rest.restDel(PaddleBaseEventDataProvider::NotificationSettingPath + "/" + encode_url(id, True));
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            return DataProvider::WebhookDelivery::logDeletionError(logger, "PaddleBaseEventDataProvider", id, ex);
        }
    }
}
}
