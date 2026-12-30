# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore EasyPostDataProvider module definition

#! Contains all public definitions in the EasyPostDataProvider module
public namespace EasyPostDataProvider {

#! Base class for EasyPost webhook event providers
public class EasyPostBaseEventDataProvider inherits EasyPostDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Local options - none by default; subclasses may add some
        const LocalOptions = {};

        #! The header carrying the HMAC-SHA256 signature
        const SignatureHeader = "x-hmac-signature";

        #! What EasyPost writes before the digest in the signature header
        const SignaturePrefix = "hmac-sha256-hex=";
    }

    private {
        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options) : EasyPostDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    abstract string getEventType();

    #! Returns the EasyPost webhook event description (e.g. <tt>tracker.created</tt>)
    abstract string getWebhookEventType();

    #! Returns the event data type
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        if (!rest) {
            throw "EASYPOST-WEBHOOK-ERROR", sprintf("cannot register a webhook for %s: no REST client is available",
                getEventType());
        }
        EasyPostWebhooks webhooks(rest, getLogger());
        string event_type = getEventType();
        string secret = DataProvider::WebhookDelivery::makeSecret();
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SignatureHeader,),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) {
                return webhooks.registerWebhook({
                    "url": url,
                    "webhook_secret": secret,
                    "custom_headers": (),
                }, event_type);
            }, \webhooks.deleteWebhook(), getLogger(), self.className());
    }

    #! Stops generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns the supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        string event_type = getEventType();
        return {
            event_type: <DataProviderMessageInfo>{
                "desc": sprintf("EasyPost `%s` webhook event", getWebhookEventType()),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example event data
    /** Tries to fetch a real event of this type from the EasyPost API; on any failure
        falls back to the static fake event envelope.
    */
    private auto getExampleEventDataImpl(string event_id) {
        if (rest) {
            try {
                # the example data is requested once, without retries
                auto response = DataProviderRetryUtil::runWithoutRetries(auto sub () {
                    return doGet("events", {"page_size": 10});
                });
                *list<auto> evts = response.events ?? (response.typeCode() == NT_LIST ? response : ());
                foreach hash<auto> evt in (evts) {
                    if (evt.description == getWebhookEventType()) {
                        return evt;
                    }
                }
            } catch (hash<ExceptionInfo> ex) {
                # silently fall through to fake data
            }
        }
        return getFakeEventData();
    }

    #! Returns hardcoded fake example event data; subclasses override to populate <tt>result</tt>
    private hash<auto> getFakeEventData() {
        return {
            "id": "evt_example",
            "object": "Event",
            "mode": "production",
            "description": getWebhookEventType(),
            "status": "completed",
            "result": {},
            "user_id": "user_example",
            "created_at": now_us(),
            "updated_at": now_us(),
        };
    }

    #! Stops the webhook and deletes it at EasyPost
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
            new EasyPostWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handles an incoming webhook event
    /** @param request the argument of the callback of the webhook
        @param secret the secret that the webhook was created with; EasyPost signs each delivery with it
    */
    private handleWebhookEvent(auto request, string secret) {
        string event_type = getEventType();
        # EasyPost writes the algorithm and the encoding before the digest
        *string signature = request.typeCode() == NT_HASH
            ? DataProvider::WebhookDelivery::getHeader(request, SignatureHeader)
            : NOTHING;
        string refusal;
        # the webhook body is itself an Event object
        *hash<auto> payload = DataProvider::WebhookDelivery::getSignedJson(request, secret, SignatureHeader, \refusal,
            "hex", exists signature && signature.equalPartial(SignaturePrefix) ? SignaturePrefix : "");
        if (!payload) {
            log(LoggerLevel::ERROR, "EasyPostBaseEventDataProvider: dropping a delivery for %s: %s", event_type,
                refusal);
            return;
        }

        # Filter on description matching this provider's webhook type
        if (payload.description !== getWebhookEventType()) {
            log(LoggerLevel::DEBUG, "EasyPostBaseEventDataProvider: ignoring event %y (expected %y)",
                payload.description, getWebhookEventType());
            return;
        }

        notifyObservers(event_type, payload);
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at EasyPost
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class EasyPostWebhooks inherits EasyPostDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(RestClientIo::RestClientIo rest, *LoggerInterface logger) : EasyPostDataProviderBase(rest) {
        # not with setLogger(): this object is made for its trigger, also if a sandbox calls the trigger, and
        # setLogger() allows no logger of the host then
        self.logger = logger;
    }

    #! Returns the name of the object
    string getName() {
        return "webhooks";
    }

    #! Returns static provider information
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "name": getName(),
            "desc": "The webhooks of the EasyPost triggers",
        };
    }

    #! Registers a webhook with EasyPost
    /** @param webhook the values of the webhook
        @param event_type the event of the trigger, for the log

        @return the ID of the webhook
    */
    string registerWebhook(hash<auto> webhook, string event_type) {
        # a second request after a lost answer would leave the webhook of the first one
        string id = DataProvider::WebhookDelivery::getRegistrationId(
            doRestRequestIntern("POST", "webhooks", {WrapperKeyWebhook: webhook}, False));
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "EasyPostBaseEventDataProvider", webhook.url, id,
            event_type);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doRestRequestIntern("DELETE", "webhooks/" + encode_url(id, True));
            log(LoggerLevel::INFO, "EasyPostBaseEventDataProvider: deleted EasyPost webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "EasyPostBaseEventDataProvider", id, ex);
        }
    }
}

} # namespace EasyPostDataProvider
