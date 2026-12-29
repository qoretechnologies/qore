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
        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! WooCommerce webhook ID (returned when creating the webhook)
        *string webhook_id;

        #! The secret that the webhook is registered with; WooCommerce signs each delivery with it
        *string webhook_secret;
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
        stopEventsIntern();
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
        # what the error of a registration must not have
        list<auto> hidden = DataProvider::WebhookDelivery::getClientCredentials(rest);

        # Create local webhook endpoint
        webhook_info = DataProvider::DataProviderWebhook::createWebhook({
            "method": "POST",
            "callback": \handleWebhookEvent(),
            "signature_headers": (SignatureHeader,),
        });

        # Register webhook with WooCommerce
        # kept here, as a stop at the same time removes them
        push hidden, webhook_info.url;

        try {
            # WooCommerce decodes HTML entities in the secret before it signs: this one has none
            webhook_secret = DataProvider::WebhookDelivery::makeSecret();
            push hidden, webhook_secret;
            auto answer = doApiRequest("POST", "webhooks", {
                "name": sprintf("Qorus %s webhook", getEventType()),
                "topic": getWebhookTopic(),
                "delivery_url": webhook_info.url,
                "secret": webhook_secret,
                "status": "active",
            }).body;
            webhook_id = DataProvider::WebhookDelivery::getRegistrationId(answer);

            log(LoggerLevel::INFO, "WooCommerceBaseEventDataProvider: registered webhook %y (ID: %s) for %s events",
                DataProviderWebhook::getMaskedUrl(webhook_info.url), webhook_id, getEventType());
        } catch (hash<ExceptionInfo> ex) {
            remove webhook_secret;
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden, remove webhook_info);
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
    private final handleWebhookEvent(auto request) {
        if (isPing(request)) {
            log(LoggerLevel::DEBUG, "%s: ignoring the test request of WooCommerce for a new webhook", self.className());
            return;
        }
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getSignedJson(request, webhook_secret, SignatureHeader,
            \refusal, "base64");
        if (!payload) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: %s", self.className(), getEventType(),
                refusal);
            return;
        }
        handleVerifiedEvent(payload);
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
    private stopEventsIntern() {
        # Delete webhook from WooCommerce first
        if (exists webhook_id) {
            try {
                doDelete(sprintf("webhooks/%s", encode_url(webhook_id, True)), {"force": "true"});
                log(LoggerLevel::INFO, "WooCommerceBaseEventDataProvider: deleted WooCommerce webhook %s",
                    webhook_id);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "WooCommerceBaseEventDataProvider: error deleting webhook %s: %s",
                    webhook_id, http_get_masked_exception_string(ex));
            }
            remove webhook_id;
        }
        remove webhook_secret;

        # Delete local webhook endpoint
        if (webhook_info) {
            DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
            remove webhook_info;
        }
    }
}

} # namespace WooCommerceDataProvider
