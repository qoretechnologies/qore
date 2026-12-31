# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore CustomerIoDataProvider module definition

/*  CustomerIoBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the CustomerIoDataProvider module
public namespace CustomerIoDataProvider {

#! Base class for Customer.io event data providers
/** This abstract class provides common functionality for all Customer.io webhook-based event providers.

    Customer.io reporting webhooks are registered via POST /reporting_webhooks (App API) and deliver
    events via HTTP POST.
*/
public class CustomerIoBaseEventDataProvider inherits CustomerIoDataProviderBase, DataProvider::DelayedObservable {
    private {
        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(CustomerIoRestClient::CustomerIoRestClientIo rest)
            : CustomerIoDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    /** Must be overridden by subclasses */
    abstract string getEventType();

    #! Returns the Customer.io webhook metric name (e.g., "email_sent")
    /** Must be overridden by subclasses */
    abstract string getMetricName();

    #! Returns the event data type
    /** Must be overridden by subclasses */
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        CustomerIoWebhooks webhooks(rest, getLogger());
        string event_type = getEventType();
        string metric = getMetricName();
        started.startWebhook({"method": "POST"}, sub (auto payload) { handleWebhookEvent(payload); },
            DataProvider::WebhookDelivery::getClientCredentials(rest),
            string sub (string url) {
                return webhooks.registerWebhook({
                    "name": sprintf("Qore %s", event_type),
                    "endpoint": url,
                    "events": (metric,),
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
                "desc": sprintf("A %s event has occurred", event_type),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example data for the given observable event
    private auto getExampleEventDataImpl(string event_id) {
        # Try to fetch real event data from the API
        try {
            auto response = doGet("/activities", {"type": getMetricName(), "limit": 1});
            auto activities = response.activities ?? response;
            if (activities.typeCode() == NT_LIST && elements activities > 0) {
                return activities[0];
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getExampleEventDataImpl: error fetching real data: %s",
                log_get_masked_exception_desc(ex));
        }
        return getFakeExampleData();
    }

    #! Returns fake example data with event-type-specific fields
    private hash<auto> getFakeExampleData() {
        string metric = getMetricName();
        hash<auto> rv = {
            "event_id": "evt_0123456789abcdef",
            "metric": metric,
            "object_type": getObjectType(),
            "timestamp": get_epoch_seconds(now()),
            "customer_id": "customer-123",
            "email_address": "customer@example.com",
            "campaign_id": 100,
            "action_id": 200,
            "delivery_id": "del_0123456789abcdef",
        };
        # Add event-type-specific fields
        switch (metric) {
            case "email_sent":
            case "email_delivered":
            case "email_opened":
                rv.subject = "Welcome to our service!";
                rv.recipient = "customer@example.com";
                break;
            case "email_clicked":
            case "sms_clicked":
            case "slack_clicked":
                rv.subject = "Check out our new features!";
                rv.recipient = "customer@example.com";
                rv.link_url = "https://example.com/features";
                rv.href = "https://example.com/features";
                break;
            case "email_bounced":
                rv.subject = "Welcome!";
                rv.recipient = "bounced@invalid.example.com";
                rv.bounce_type = "hard";
                rv.reason = "550 5.1.1 User unknown";
                break;
            case "email_dropped":
            case "email_spammed":
            case "email_unsubscribed":
                rv.subject = "Newsletter";
                rv.recipient = "customer@example.com";
                rv.reason = metric == "email_spammed" ? "Marked as spam by recipient" : "Unsubscribed";
                break;
            case "sms_sent":
            case "sms_delivered":
                rv.recipient = "+15551234567";
                break;
            case "sms_failed":
                rv.recipient = "+15551234567";
                rv.reason = "Invalid phone number";
                break;
            case "push_sent":
            case "push_delivered":
            case "push_opened":
                rv.subject = "New message for you!";
                break;
            case "push_failed":
                rv.subject = "New message for you!";
                rv.reason = "Device token expired";
                break;
            case "slack_sent":
                rv.subject = "Slack notification";
                break;
            case "slack_failed":
                rv.subject = "Slack notification";
                rv.reason = "Channel not found";
                break;
        }
        return rv;
    }

    #! Returns the object type based on the metric name
    private string getObjectType() {
        string metric = getMetricName();
        if (metric =~ /^email_/) return "email";
        if (metric =~ /^sms_/) return "sms";
        if (metric =~ /^push_/) return "push";
        if (metric =~ /^slack_/) return "slack";
        return "customer";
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
            new CustomerIoWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handle incoming webhook events from Customer.io
    /** A delivery has the type of the object and the metric in separate fields, and the data of the event in \c data:
        @code{.json}
{"event_id": "...", "object_type": "email", "metric": "sent", "timestamp": 1700000000, "data": {"subject": "..."}}
        @endcode
        The event has all fields on one level, and \c metric is the name of the event, ex: \c "email_sent".

        When a person subscribes or unsubscribes through a message, \c object_type is the channel of the message, ex:
        \c "email", and not \c "customer".
    */
    private handleWebhookEvent(auto payload) {
        string event_type = getEventType();
        log(LoggerLevel::DEBUG, "handleWebhookEvent: received %s event", event_type);

        # Verify metric matches
        if (payload.typeCode() != NT_HASH || payload.metric.typeCode() != NT_STRING
            || !isEventType(payload.object_type, payload.metric)) {
            log(LoggerLevel::DEBUG, "handleWebhookEvent: ignoring another event (expecting %s)", getMetricName());
            return;
        }

        *hash<auto> data_ = payload.data.typeCode() == NT_HASH ? payload.data : NOTHING;
        hash<auto!> event = {};
        event += data_ + (payload - "data");
        event.metric = getMetricName();
        # the names that Customer.io uses for the link and for the reason
        foreach hash<auto> i in ({"link_url": "href", "reason": "failure_message"}.pairIterator()) {
            if (!exists event{i.key} && exists event{i.value}) {
                event{i.key} = event{i.value};
            }
        }

        notifyObservers(event_type, event);
    }

    #! Returns @ref True if a delivery with the given type of the object and metric is for this trigger
    private bool isEventType(auto object_type, string metric) {
        string name = getMetricName();
        if (name == "customer_" + metric) {
            # the webhook is registered only for this event of the person
            return !exists object_type || object_type.typeCode() == NT_STRING;
        }
        return object_type.typeCode() == NT_STRING && object_type + "_" + metric == name;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at Customer.io
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class CustomerIoWebhooks inherits CustomerIoDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(CustomerIoRestClient::CustomerIoRestClientIo rest, *LoggerInterface logger)
            : CustomerIoDataProviderBase(rest) {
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
            "desc": "The webhooks of the CustomerIo triggers",
        };
    }

    #! Registers a reporting webhook with Customer.io
    /** @param body the body of the request

        @return the ID of the webhook
    */
    string registerWebhook(hash<auto> body) {
        hash<auto> response = rest.restPost("/reporting_webhooks", body);
        checkResponse(response);
        string id = DataProvider::WebhookDelivery::getRegistrationId(response.body);
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "CustomerIoBaseEventDataProvider", body.endpoint, id,
            body.events);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doDelete(sprintf("/reporting_webhooks/%s", encode_url(id, True)));
            log(LoggerLevel::INFO, "CustomerIoBaseEventDataProvider: deleted Customer.io webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "CustomerIoBaseEventDataProvider", id, ex);
        }
    }
}

} # namespace CustomerIoDataProvider
