# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InstantlyDataProvider module definition

/*  InstantlyBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InstantlyDataProvider module
public namespace InstantlyDataProvider {

#! Base class for Instantly event data providers
/** This abstract class provides common functionality for all Instantly webhook-based event providers.

    Instantly webhooks are registered via POST /webhooks and deliver events via HTTP POST.
    The webhook payload contains the event data directly.

    Instantly does not sign its deliveries, but sends the headers that a webhook was registered with in each one.  Each
    webhook gets a header with a new secret; a delivery without it is dropped.
*/
public class InstantlyBaseEventDataProvider inherits InstantlyDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Local options (event-specific options)
        const LocalOptions = {
            "campaign_id": <DataProviderOptionInfo>{
                "display_name": "Campaign ID",
                "short_desc": "The campaign to watch for events",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The Instantly campaign ID to monitor for events. If not specified, watches all campaigns.",
            },
        };

        #! The header with the secret of the webhook
        const SecretHeader = "X-Qore-Webhook-Secret";
    }

    private {
        #! Campaign ID to filter events (optional)
        *string campaign_id;

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(InstantlyRestClient::InstantlyRestClientIo rest, *hash<auto> options)
            : InstantlyDataProviderBase(rest) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions, options);
        if (copts.campaign_id) {
            campaign_id = copts.campaign_id;
        }
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    abstract string getEventType();

    #! Returns the Instantly webhook event type (e.g., reply_received)
    abstract string getWebhookEventType();

    #! Returns the event data type
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        # Get campaign_id from context if not provided
        if (!exists campaign_id) {
            *hash<auto> ctx = DataProvider::DataProviderDataContextHelper::getHash();
            if (ctx.campaign_id) {
                campaign_id = ctx.campaign_id;
            }
        }

        InstantlyWebhooks webhooks(rest, getLogger());
        string secret = DataProvider::WebhookDelivery::makeSecret();
        hash<auto!> body = {
            "event_type": getWebhookEventType(),
            "headers": {
                SecretHeader: secret,
            },
        };
        # Optionally filter by campaign
        if (campaign_id) {
            body.campaign = campaign_id;
        }
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SecretHeader.lwr(),),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) { return webhooks.registerWebhook({"target_hook_url": url} + body); },
            \webhooks.deleteWebhook(), getLogger(), self.className());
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
        try {
            return getExampleEventDataFromApi();
        } catch () {
            # Fall back to fake example data if API call fails
        }
        return getFakeExampleData();
    }

    #! Tries to get real example data from the API
    private hash<auto> getExampleEventDataFromApi() {
        # Try to get a real lead to use for example data
        hash<auto> body = {"limit": 1};
        hash<auto> response = rest.restPost("/leads/list", body);
        if (response.body.typeCode() == NT_HASH && response.body.items.size() > 0) {
            hash<auto> lead = response.body.items[0];
            hash<auto> example = getFakeExampleData();
            if (lead.email) {
                example.lead_email = lead.email;
            }
            if (lead.campaign_id) {
                example.campaign_id = lead.campaign_id;
            }
            if (lead.campaign_name) {
                example.campaign_name = lead.campaign_name;
            }
            return example;
        }
        throw "NO-DATA", "no leads available for example data";
    }

    #! Returns example event data - to be overridden by subclasses
    private hash<auto> getFakeExampleData() {
        return {
            "event_type": getWebhookEventType(),
            "timestamp": now_us().format("YYYY-MM-DDTHH:mm:SS.msZ"),
            "campaign_id": "00000000-0000-0000-0000-000000000000",
            "campaign_name": "Example Campaign",
        };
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
            new InstantlyWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handle incoming webhook events from Instantly
    /** Uses the content of the delivery only if it has the secret of the webhook in its header
    */
    private final handleWebhookEvent(auto request, string secret) {
        string event_type = getEventType();
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getJsonWithSecret(request, secret, SecretHeader,
            \refusal);
        if (!payload) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: %s", self.className(), event_type,
                refusal);
            return;
        }
        log(LoggerLevel::DEBUG, "handleWebhookEvent: received %s event", event_type);

        # Verify the event type matches
        auto received_type = payload.event_type;
        if (received_type.val() && received_type !== getWebhookEventType()) {
            log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring event type %y (expecting %s)",
                received_type, getWebhookEventType());
            return;
        }

        # Transform to standard format; hash<auto!>: the literal is narrowed to the type of its values, and adding
        # event-specific fields of another type would throw
        hash<auto!> transformed = {
            "event_type": getWebhookEventType(),
            "timestamp": payload.timestamp ?? now_us().format("YYYY-MM-DDTHH:mm:SS.msZ"),
            "campaign_id": payload.campaign_id,
            "campaign_name": payload.campaign_name,
        };

        # Add event-specific fields from payload
        transformed += getEventSpecificFields(payload);

        notifyObservers(event_type, transformed);
    }

    #! Returns event-specific fields from the webhook payload
    /** Can be overridden by subclasses to extract additional fields */
    private hash<auto> getEventSpecificFields(hash<auto> payload) {
        return {};
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at Instantly
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class InstantlyWebhooks inherits InstantlyDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(InstantlyRestClient::InstantlyRestClientIo rest, *LoggerInterface logger)
            : InstantlyDataProviderBase(rest) {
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
            "desc": "The webhooks of the Instantly triggers",
        };
    }

    #! Registers a webhook with Instantly
    /** @param body the body of the request

        @return the ID of the webhook
    */
    string registerWebhook(hash<auto> body) {
        string id = DataProvider::WebhookDelivery::getRegistrationId(doPost("/webhooks", body));
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "InstantlyBaseEventDataProvider", body.target_hook_url,
            id, body.event_type);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doDelete(sprintf("/webhooks/%s", encode_url(id, True)));
            log(LoggerLevel::INFO, "InstantlyBaseEventDataProvider: deleted Instantly webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "InstantlyBaseEventDataProvider", id, ex);
        }
    }
}

} # namespace InstantlyDataProvider
