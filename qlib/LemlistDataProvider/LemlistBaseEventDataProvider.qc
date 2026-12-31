# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LemlistDataProvider module definition

/*  LemlistBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the LemlistDataProvider module
public namespace LemlistDataProvider {

#! Base class for Lemlist event data providers (webhook-based triggers)
/** This abstract class provides common functionality for all Lemlist webhook-based event providers.

    Lemlist webhooks deliver events via HTTP POST to a registered URL.
    The webhook payload contains the event type and lead/campaign metadata.

    Lemlist does not sign its deliveries, but sends the secret that a webhook was registered with back in the body of
    each one.  Each webhook gets a new secret; a delivery without it is dropped, and the event does not have it.
*/
public class LemlistBaseEventDataProvider inherits LemlistDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Local options (event-specific options)
        const LocalOptions = {
            "campaignId": <DataProviderOptionInfo>{
                "display_name": "Campaign ID",
                "short_desc": "Filter events to a specific campaign",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Filter events to a specific Lemlist campaign. If not specified, watches all campaigns.",
            },
        };
    }

    private {
        #! Optional campaign ID to filter events
        *string campaignId;

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    /** @param rest the REST client
        @param options the options in \c LocalOptions; the value of an option that is not given is the one of the
        action, which the application gives with
        @ref DataProvider::DataProviderDataContextHelper "DataProviderDataContextHelper"
    */
    constructor(LemlistRestClient::LemlistRestClientIo rest, *hash<auto> options)
            : LemlistDataProviderBase(rest) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions, options);
        if (!copts.campaignId.val()) {
            # only the option of the trigger is taken: the context can have the values of another object, too
            copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions,
                DataProviderDataContextHelper::getHash(){"campaignId",});
        }
        if (copts.campaignId.val()) {
            campaignId = copts.campaignId;
        }
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    /** Must be overridden by subclasses */
    abstract string getEventType();

    #! Returns the Lemlist webhook event type (e.g., emailsSent)
    /** Must be overridden by subclasses */
    abstract string getWebhookEventType();

    #! Returns the event data type
    /** Must be overridden by subclasses */
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        LemlistWebhooks webhooks(rest, getLogger());
        string path = "/hooks";
        # Optionally filter by campaign: the API's description has the campaign as a query parameter, and its
        # examples have it in the body
        hash<auto> campaign = {};
        if (campaignId) {
            campaign.campaignId = campaignId;
            path += "?" + buildQueryString({"campaignId": campaignId});
        }
        string event_type = getWebhookEventType();
        string secret = DataProvider::WebhookDelivery::makeSecret();
        started.startWebhook({"method": "POST"}, sub (auto payload) { handleWebhookEvent(payload, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) {
                return webhooks.registerWebhook(path,
                    {"targetUrl": url, "type": event_type, "secret": secret} + campaign);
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
                "desc": sprintf("A %s event has occurred", event_type),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example data for the given observable event
    private auto getExampleEventDataImpl(string event_id) {
        # Try real API data first
        try {
            hash<auto> params = {"type": getWebhookEventType(), "limit": 1};
            auto response = doGet("/activities", params);
            list<auto> items = response.typeCode() == NT_LIST
                ? response
                : (response.activities ?? response.items ?? ());
            if (items) {
                hash<auto> item = items[0];
                return {
                    "type": item.type ?? getWebhookEventType(),
                    "campaignId": item.campaignId,
                    "campaignName": item.campaignName,
                    "leadId": item.leadId,
                    "leadEmail": item.leadEmail ?? item.email,
                    "sequenceStepId": item.sequenceStepId,
                    "createdAt": item.createdAt,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "LemlistBaseEventDataProvider: failed to get live example data: %s; using fake data",
                http_get_masked_exception_string(ex));
        }
        return getFakeExampleData();
    }

    #! Returns fake example data for the event type
    private hash<auto> getFakeExampleData() {
        return {
            "type": getWebhookEventType(),
            "campaignId": "cam_abc123",
            "campaignName": "My Outreach Campaign",
            "leadId": "lea_xyz789",
            "leadEmail": "prospect@example.com",
            "sequenceStepId": "seq_step_001",
            "createdAt": "2026-01-15T10:30:00.000Z",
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
            new LemlistWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handle incoming webhook events from Lemlist
    private final handleWebhookEvent(auto payload, string secret) {
        string event_type = getEventType();
        if (payload.typeCode() != NT_HASH
            || !DataProvider::WebhookDelivery::isSecret(payload.secret, secret)) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: it does not have the secret of the current "
                "webhook",
                self.className(), event_type);
            return;
        }
        log(LoggerLevel::DEBUG, "handleWebhookEvent: received %s event", event_type);

        # Verify the event type matches
        auto received_type = payload.type;
        if (received_type !== getWebhookEventType()) {
            log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring event type %y (expecting %s)",
                received_type, getWebhookEventType());
            return;
        }

        # the events of other campaigns are ignored whatever the service sends
        if (campaignId && payload.campaignId.val() && payload.campaignId != campaignId) {
            log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring an event of another campaign");
            return;
        }

        # Build normalized event data
        hash<auto> event_data = {
            "type": payload.type,
            "campaignId": payload.campaignId,
            "campaignName": payload.campaignName,
            "leadId": payload.leadId,
            "leadEmail": payload.leadEmail ?? payload.email,
            "sequenceStepId": payload.sequenceStepId,
            "createdAt": payload.createdAt ?? now_us().format("YYYY-MM-DDTHH:mm:SS.msZ"),
        };

        notifyObservers(event_type, event_data);
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at Lemlist
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class LemlistWebhooks inherits LemlistDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(LemlistRestClient::LemlistRestClientIo rest, *LoggerInterface logger)
            : LemlistDataProviderBase(rest) {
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
            "desc": "The webhooks of the Lemlist triggers",
        };
    }

    #! Registers a webhook with Lemlist
    /** @param path the path with the campaign, if there is one
        @param body the body of the request

        @return the ID of the webhook
    */
    string registerWebhook(string path, hash<auto> body) {
        string id = DataProvider::WebhookDelivery::getRegistrationId(doPost(path, body), ("_id", "id"));
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "LemlistBaseEventDataProvider", body.targetUrl, id,
            body.type);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doDelete(sprintf("/hooks/%s", encode_url(id, True)));
            log(LoggerLevel::INFO, "LemlistBaseEventDataProvider: deleted Lemlist webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "LemlistBaseEventDataProvider", id, ex);
        }
    }
}

} # namespace LemlistDataProvider
