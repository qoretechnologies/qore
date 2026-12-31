# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore StripeDataProvider module definition

/*  StripeBaseEventDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the StripeDataProvider module
public namespace StripeDataProvider {
#! Base class for Stripe webhook event data providers
/** Registers a webhook endpoint with Stripe when observers are ready, verifies the signature on every
    delivery, and notifies observers for the one event type the subclass watches.

    @section stripeevent_verification Signature Verification

    A Stripe webhook endpoint is a URL anyone can post to.  Without verification it would accept a
    fabricated \c charge.succeeded - enough to make an integration ship goods that were never paid for -
    or a fabricated \c invoice.payment_failed, enough to suspend a paying customer's account.  So a
    delivery whose signature cannot be verified is <b>dropped</b>; there is no configuration that turns this off.

    Stripe gives the secret in its answer to the registration.  A delivery that arrives before this answer is refused
    with an error, so that Stripe sends it again.  This ends with the registration: if it fails, a delivery is only
    dropped.

    Stripe sends a \c Stripe-Signature header holding the time it signed at and one or more HMAC-SHA256
    signatures over \c "{timestamp}.{body}", with more than one present while a secret is being rotated.
    The timestamp is checked against @ref ReplayTolerance so that a captured delivery cannot be replayed
    indefinitely.

    @note The signature covers the <b>exact bytes</b> Stripe sent.  A body that has been parsed into a hash
    and re-serialized is a different sequence of bytes, so a delivery that arrives already parsed cannot
    be verified and is dropped with an error saying so, rather than being accepted unchecked.

    @section stripeevent_version The Pinned API Version

    The webhook endpoint is created with an explicit \c api_version, so Stripe formats event payloads to
    the same release the actions are generated from.  Without it Stripe uses the account's default
    version, and the payload shape could differ from what this module documents.
*/
public class StripeBaseEventDataProvider inherits AbstractDataProvider, DataProvider::DelayedObservable {
    public {
        #! How old a signed delivery may be before it is treated as a replay
        /** Stripe's own libraries default to five minutes; the value has to allow for clock skew between
            Stripe and this host without leaving a captured delivery valid indefinitely.
        */
        const ReplayTolerance = 5m;

        #! The header carrying the signature
        const SignatureHeader = "stripe-signature";

        #! The key in the signature header holding the time the payload was signed
        const SignatureTimestampKey = "t";

        #! The key in the signature header holding an HMAC-SHA256 signature
        const SignatureSchemeKey = "v1";

        #! The Stripe API path for managing webhook endpoints
        const WebhookEndpointPath = "/v1/webhook_endpoints";
    }

    private {
        #! The REST client used for API calls
        *StripeRestClient::StripeRestClientIo rest;

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(*StripeRestClient::StripeRestClientIo rest) {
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

    #! Returns the Stripe event type this provider watches
    /** ex: \c "charge.succeeded"
    */
    abstract string getStripeEventType();

    #! Returns the data provider event ID
    abstract string getEventId();

    #! Returns a description of what the event means
    abstract string getEventDesc();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        if (!rest) {
            throw "STRIPE-WEBHOOK-ERROR", sprintf("cannot register a webhook endpoint for %y: no REST client is "
                "available", getStripeEventType());
        }
        StripeWebhooks webhooks(rest, getLogger());
        hash<auto> body = {
            # Stripe takes form-encoded values, in which each value of a list has a key of its own
            "enabled_events[0]": getStripeEventType(),
            "api_version": StripeSchema::Provenance.api_version,
            "description": sprintf("%s %s", StripeDataProvider::AppName, getEventId()),
        };
        # Stripe gives the secret in its answer; a delivery that comes before that cannot be verified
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
                hash<auto> resp = rest.restGet(sprintf("/v1/events?type=%s&limit=1", getStripeEventType()));
                if (resp.body.data) {
                    return resp.body.data[0];
                }
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::DEBUG, "%s: could not retrieve a recent %y event: %s", self.className(),
                    getStripeEventType(), http_get_masked_exception_string(ex));
            }
        }
        return getStaticExampleEvent();
    }

    #! Returns a static example event used when no real one can be retrieved
    private hash<auto> getStaticExampleEvent() {
        return {
            "id": "evt_00000000000000",
            "object": "event",
            "api_version": StripeSchema::Provenance.api_version,
            "created": 1709294400,
            "livemode": False,
            "type": getStripeEventType(),
            "data": {
                "object": getExampleObject(),
            },
        };
    }

    #! Returns the example object carried by this event type
    abstract hash<auto> getExampleObject();

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "type": self.className(),
            "supports_observable": True,
        };
    }

    #! Stops the webhook and removes the endpoint from Stripe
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
            new StripeWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handles an incoming webhook delivery
    /** @param request the argument of the callback of the webhook
        @param secret the secret that Stripe signs the deliveries of the webhook with, if it is known already

        @throw STRIPE-WEBHOOK-ERROR the secret is not known yet
    */
    private handleWebhookEvent(auto request, *string secret) {
        *hash<auto> event = verifyAndParse(request, secret);
        if (!event) {
            return;
        }
        # an endpoint is created per event type, but Stripe can be configured to send more, and a delivery
        # is not trustworthy input just because it was signed
        if (event.type != getStripeEventType()) {
            log(LoggerLevel::DEBUG, "%s: ignoring event type %y (watching %y)", self.className(), event.type,
                getStripeEventType());
            return;
        }
        log(LoggerLevel::DEBUG, "%s: received %s event %y", self.className(), event.type, event.id);
        notifyObservers(getEventId(), event);
    }

    #! Verifies a delivery's signature and returns the parsed event, or nothing if it must be dropped
    private *hash<auto> verifyAndParse(auto request, *string secret) {
        if (!secret.val()) {
            # an error, so that Stripe sends it again; if the registration fails, no delivery comes here any more
            log(LoggerLevel::WARN, "%s: refusing a delivery that came before the signing secret of the webhook "
                "endpoint", self.className());
            throw "STRIPE-WEBHOOK-ERROR", "the delivery came before the answer of Stripe with the signing secret, so "
                "it cannot be verified yet; it can be sent again";
        }

        # the signature covers the exact bytes Stripe sent, so a body that has already been parsed cannot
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

        hash<string, list<string>> parts = DataProvider::WebhookSignature::parseKeyValueHeader(sig_header);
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
            # Stripe signs the timestamp and the body joined with a "."
            "payload": binary(timestamp + ".") + binary(body),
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

#! Registers and deletes the webhook endpoint of a trigger at Stripe
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class StripeWebhooks {
    private:internal {
        #! The REST client
        StripeRestClient::StripeRestClientIo rest;

        #! The logger of the trigger
        *LoggerInterface logger;
    }

    #! Creates the object
    constructor(StripeRestClient::StripeRestClientIo rest, *LoggerInterface logger) {
        self.rest = rest;
        self.logger = logger;
    }

    #! Registers a webhook endpoint
    /** @param url the address of the webhook
        @param body the other values of the request
        @param state the state of the trigger

        @return \c id, the ID at Stripe, and \c secret, the secret that Stripe signs the deliveries with

        @throw STRIPE-WEBHOOK-ERROR Stripe gave no secret, so deliveries could not be verified; what was registered is
        deleted again
    */
    hash<auto> registerWebhook(string url, hash<auto> body, DataProvider::WebhookTriggerState state) {
        auto answer = rest.restPost(StripeBaseEventDataProvider::WebhookEndpointPath, body + {"url": url}).body;
        string id = DataProvider::WebhookDelivery::getRegistrationId(answer);
        auto secret = answer.secret;
        if (secret.typeCode() != NT_STRING || !secret.val()) {
            # what cannot verify is worse than no webhook endpoint at all; if this thread is stopped
            # here, the state of the trigger keeps the ID for the next stop
            bool deleted = False;
            state.unregisterWebhook(sub (string left) { deleted = deleteWebhook(left); }, id, logger,
                "StripeBaseEventDataProvider");
            throw "STRIPE-WEBHOOK-ERROR", sprintf("Stripe returned no signing secret for the "
                "webhook endpoint %s; deliveries could not be verified%s",
                DataProvider::WebhookTriggerState::getShownRegistration(id), deleted
                    ? "" : "; it may be left at Stripe: delete it in its settings if it is there");
        }
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "StripeBaseEventDataProvider", url, id,
            body.description);
        return {"id": id, "secret": secret};
    }

    #! Deletes a webhook endpoint; an error of the service is only logged
    /** @param id the ID at Stripe

        @return @ref True if Stripe deleted it, or does not have it any more
    */
    bool deleteWebhook(string id) {
        try {
            rest.restDel(StripeBaseEventDataProvider::WebhookEndpointPath + "/" + encode_url(id, True));
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            return DataProvider::WebhookDelivery::logDeletionError(logger, "StripeBaseEventDataProvider", id, ex);
        }
    }
}
}
