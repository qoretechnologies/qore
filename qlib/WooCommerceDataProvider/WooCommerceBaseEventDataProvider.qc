# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the WooCommerceDataProvider module
public namespace WooCommerceDataProvider {

#! Base class for WooCommerce built-in webhook event data providers
/** This abstract class provides common functionality for all WooCommerce webhook-based event providers.

    WooCommerce webhooks are registered via POST /webhooks and deliver events via HTTP POST.
    For built-in topics (e.g., order.created), the webhook payload contains the full resource JSON.

    Each webhook is registered with a new secret, which WooCommerce signs each delivery with; a delivery without the
    right signature is refused and logged.

    @note WooCommerce does not sign the time of a delivery, so a delivery that is sent again unchanged while the trigger
    runs is another event; use the ID and the modification date to recognize it where the event has them: an event for
    a deleted resource has only the ID, and the argument of a custom action has neither.
*/
public class WooCommerceBaseEventDataProvider inherits WooCommerceDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Constructor options for event data providers
        const ConstructorOptions = WooCommerceDataProviderBase::BaseConstructorOptions;

        #! The header with the signature: the HMAC-SHA256 of the body in base64
        const SignatureHeader = "x-wc-webhook-signature";
    }

    private {
        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(WooCommerceRestClient::WooCommerceRestClientIo rest) : WooCommerceDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(WooCommerceRestClient::WooCommerceRestConnection conn) : WooCommerceDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : WooCommerceDataProviderBase(options) {
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    /** Must be overridden by subclasses */
    abstract string getEventType();

    #! Returns the WooCommerce webhook topic (e.g., "order.created")
    /** Must be overridden by subclasses */
    abstract string getWebhookTopic();

    #! Returns the event data type
    /** Must be overridden by subclasses */
    abstract AbstractDataProviderType getEventDataType();

    #! Returns the provider name
    string getName() {
        return getEventType();
    }

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        WooCommerceWebhooks webhooks(rest, getLogger());
        string event_type = getEventType();
        string topic = getWebhookTopic();
        # WooCommerce decodes HTML entities in the secret before it signs: this one has none
        string secret = DataProvider::WebhookDelivery::makeSecret();
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SignatureHeader,),
            "delivery_queue": getDeliveryQueue(secret),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) {
                return webhooks.registerWebhook({
                    "name": sprintf("Qorus %s webhook", event_type),
                    "topic": topic,
                    "delivery_url": url,
                    "secret": secret,
                    "status": "active",
                });
            }, \webhooks.deleteWebhook(), getLogger(), self.className());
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
                "desc": sprintf("Fired when a %s event occurs in WooCommerce", event_type),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns the API resource path for fetching example data (e.g., "orders", "products")
    /** Must be overridden by subclasses */
    abstract string getResourcePath();

    #! Returns example event data for UI preview
    private auto getExampleEventDataImpl(string event_id) {
        try {
            # the example data is requested once, without retries
            auto response = DataProviderRetryUtil::runWithoutRetries(auto sub () {
                return doGet(getResourcePath(), {"per_page": "1"});
            });
            if (response.typeCode() == NT_LIST && response.size() > 0) {
                return response[0];
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getExampleEventDataImpl: error fetching example data: %s",
                log_get_masked_exception_desc(ex));
        }
        return getFakeExampleData();
    }

    #! Returns fake example data for when the API is not available
    /** Must be overridden by subclasses to return resource-specific fake data */
    abstract hash<auto> getFakeExampleData();

    #! Handles an incoming webhook delivery
    /** Checks the signature of the delivery; handleVerifiedEvent() gets the content only if it is right.

        When a webhook is registered, WooCommerce sends an unsigned test request with the body \c "webhook_id=N" to its
        address, which is ignored.
    */
    private final handleWebhookEvent(auto request, string secret) {
        if (isPing(request)) {
            log(LoggerLevel::DEBUG, "%s: ignoring the test request of WooCommerce for a new webhook", self.className());
            return;
        }
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getSignedJson(request, secret, SignatureHeader,
            \refusal, "base64");
        if (!payload) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: %s", self.className(), getEventType(),
                refusal);
            return;
        }
        handleVerifiedEvent(payload);
    }

    #! Returns the parts of the callback for an infrastructure with a queue for deliveries
    /** Everything is in the delivery here, so nothing is read later.  There is no \c id_header: WooCommerce does not
        send a delivery again, so its ID is not needed.
    */
    private hash<auto> getDeliveryQueue(string secret) {
        return {
            "accept": *string sub (auto request) { return checkDelivery(request, secret); },
            "process": sub (auto request) {
                if (*hash<auto> payload = getAcceptedPayload(request)) {
                    handleVerifiedEvent(payload);
                }
            },
        };
    }

    #! Checks a delivery before it is stored
    /** @return the reason if it is refused; the test request of WooCommerce, which is not signed, is accepted and has
        no event
    */
    private final *string checkDelivery(auto request, string secret) {
        if (isPing(request)) {
            return;
        }
        string refusal;
        if (!DataProvider::WebhookDelivery::getSignedJson(request, secret, SignatureHeader, \refusal, "base64")) {
            return refusal;
        }
    }

    #! Returns the content of a delivery that checkDelivery() accepted, or @ref nothing for the test request
    private final *hash<auto> getAcceptedPayload(auto request) {
        if (isPing(request)) {
            log(LoggerLevel::DEBUG, "%s: ignoring the test request of WooCommerce for a new webhook", self.className());
            return;
        }
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getCheckedJson(request, \refusal);
        if (!payload) {
            throw "WOOCOMMERCE-WEBHOOK-ERROR", sprintf("a delivery for %s cannot be processed: %s", getEventType(),
                refusal);
        }
        return payload;
    }

    #! Handles the content of a delivery whose signature is right
    /** For built-in topics, the payload IS the full resource JSON.
    */
    private handleVerifiedEvent(hash<auto> payload) {
        string event_type = getEventType();
        log(LoggerLevel::DEBUG, "handleVerifiedEvent: received %s event", event_type);
        notifyObservers(event_type, payload);
    }

    #! Returns @ref True for the unsigned test request that WooCommerce sends when a webhook is registered
    private bool isPing(auto request) {
        if (request.typeCode() != NT_HASH
            || exists DataProvider::WebhookDelivery::getHeader(request, SignatureHeader)) {
            return False;
        }
        *data body = DataProvider::WebhookDelivery::getRawBody(request);
        # also binary: "webhook_id=" and a number
        return exists body && body.size() < 40 && body.toHex() =~ /^776562686f6f6b5f69643d(3[0-9])+$/i;
    }

    #! Stops the webhook and cleans up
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
            new WooCommerceWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at WooCommerce
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class WooCommerceWebhooks inherits WooCommerceDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(WooCommerceRestClient::WooCommerceRestClientIo rest, *LoggerInterface logger)
            : WooCommerceDataProviderBase(rest) {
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
            "desc": "The webhooks of the WooCommerce triggers",
        };
    }

    #! Registers a webhook with WooCommerce
    /** @param body the body of the request

        @return the ID of the webhook
    */
    string registerWebhook(hash<auto> body) {
        string id = DataProvider::WebhookDelivery::getRegistrationId(doApiRequest("POST", "webhooks", body).body);
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "WooCommerceBaseEventDataProvider", body.delivery_url,
            id, body.topic);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doDelete(sprintf("webhooks/%s", encode_url(id, True)), {"force": "true"});
            log(LoggerLevel::INFO, "WooCommerceBaseEventDataProvider: deleted WooCommerce webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "WooCommerceBaseEventDataProvider", id, ex);
        }
    }
}

} # namespace WooCommerceDataProvider
