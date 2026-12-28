# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file TableauWebhookEventDataProviderBase.qc Base class for Tableau webhook event data providers

/*  TableauWebhookEventDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the TableauDataProvider module
public namespace TableauDataProvider {

#! Base class for Tableau webhook event data providers
/** When there is an observer, a webhook for the event is created on the site of the connection; it is deleted again
    when the provider is stopped.

    - Tableau lets only site and server administrators manage webhooks, and sends events only to an HTTPS address with
      a valid certificate.  If it refuses the webhook, the provider cannot be started, and the error has Tableau's
      reason.
    - Events are not sent again later: the ones that occur while the provider is stopped are lost.
    - Tableau can send the same event more than once.  Repeated events are left out, except for updates of datasources:
      Tableau does not say if the time in such an event is the one of the update, so two updates can look alike.
    - Tableau does not sign events.  Only events with the ID of the site of the connection are reported.
*/
public class TableauWebhookEventDataProviderBase inherits TableauDataProviderBase,
        DataProvider::DelayedObservable {
    public {
        #! Constructor options for webhook providers
        const WebhookConstructorOptions = BaseConstructorOptions;

        #! The path for the webhooks of a site
        const WebhookPath = "webhooks";

        #! The number of events that are remembered to find repeated ones
        const MaxSeenEvents = 1000;
    }

    private {
        #! The event name for this provider
        string event_name;

        #! The Tableau webhook event type string
        string tableau_event_type;

        #! The address for the events and its context
        *hash<auto> webhook_info;

        #! The ID of the webhook in Tableau if it was created
        *string webhook_id;

        #! The events that were reported, from the oldest to the newest one
        hash<string, bool> seen = {};

        #! Protects @ref seen, as events can arrive at the same time
        Mutex seen_lock();
    }

    #! Creates the object with a REST client
    constructor(TableauRestClient::TableauRestClientIo rest, string event_name,
            string tableau_event_type, *hash<auto> options)
            : TableauDataProviderBase(rest) {
        self.event_name = event_name;
        self.tableau_event_type = tableau_event_type;
    }

    #! Deletes the webhook
    destructor() {
        deleteWebhook();
    }

    #! Creates the webhook when all observers have been added
    /** @throw TABLEAU-WEBHOOK-ERROR Tableau's answer has no ID for the new webhook
        @throw REST-RESPONSE-ERROR Tableau refused the webhook; the description has Tableau's reason
    */
    observersReady() {
        webhook_info = DataProviderWebhook::createWebhook({
            "method": "POST",
            "callback": \handleWebhookEvent(),
        });
        try {
            webhook_id = doPost(WebhookPath, {
                "webhook": {
                    # a site can have the webhooks of several triggers for the same event
                    "name": sprintf("Qore %s %s", event_name, get_random_string(12)),
                    "event": tableau_event_type,
                    "webhook-destination": {
                        "webhook-destination-http": {
                            "method": "POST",
                            "url": webhook_info.url,
                        },
                    },
                },
            }).webhook.id;
            if (!webhook_id.val()) {
                throw "TABLEAU-WEBHOOK-ERROR", "the answer to the request has no ID for the new webhook";
            }
        } catch (hash<ExceptionInfo> ex) {
            deleteWebhook();
            rethrow ex.err, sprintf("cannot create a Tableau webhook for %s events: %s; the user of the connection "
                "must be a site or server administrator, and the address of this server must use HTTPS with a valid "
                "certificate", tableau_event_type, getErrorText(ex)), ex.arg;
        }
        log(LoggerLevel::INFO, "Created the webhook %y for %s events at %y",
            webhook_id, tableau_event_type, DataProviderWebhook::getMaskedUrl(webhook_info.url));
    }

    #! Stops event generation and deletes the webhook
    stopEvents() {
        deleteWebhook();
    }

    #! Returns Tableau's reason for a refused request, or the description of the error if there is none
    private static string getErrorText(hash<ExceptionInfo> ex) {
        auto error = get_exception_arg_hash(ex.arg).body.error;
        if (error.typeCode() != NT_HASH) {
            return ex.desc;
        }
        *string text = error.detail ?? error.summary;
        if (!text.val()) {
            return ex.desc;
        }
        return error.code.val() ? sprintf("%s (code: %s)", text, error.code) : text;
    }

    #! Deletes the webhook in Tableau and the address for its events
    private deleteWebhook() {
        if (*string id = remove webhook_id) {
            try {
                doDelete(WebhookPath + "/" + id);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::WARN, "Cannot delete the Tableau webhook %y for %s events: %s", id,
                    tableau_event_type, log_get_masked_exception_summary(ex));
            }
        }
        if (*hash<auto> info = remove webhook_info) {
            DataProviderWebhook::deleteWebhook(info);
        }
    }

    #! Reports an event that Tableau sends
    private handleWebhookEvent(hash<auto> payload) {
        if (payload.event_type != tableau_event_type) {
            log(LoggerLevel::DEBUG, "Ignoring a Tableau event of type %y; expecting %y",
                payload.event_type, tableau_event_type);
            return;
        }
        # anybody who knows the address can send a request to it
        *string site = rest.getSiteLuid();
        if (!payload.site_luid.val() || payload.site_luid != site) {
            log(LoggerLevel::ERROR, "Ignoring a Tableau event of type %y that is not from the site of the "
                "connection", tableau_event_type);
            return;
        }
        if (isRepeated(payload)) {
            log(LoggerLevel::DEBUG, "Ignoring a repeated Tableau event of type %y", tableau_event_type);
            return;
        }
        hash<auto!> event = {} + payload{keys TableauWebhookEventDataType::Fields};
        if (event.created_at.typeCode() == NT_STRING) {
            try {
                event.created_at = date(event.created_at);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::WARN, "Ignoring the time of a Tableau event of type %y, as it cannot be "
                    "read: %s", tableau_event_type, log_get_masked_exception_summary(ex));
                remove event.created_at;
            }
        }
        notifyObservers(event_name, event);
    }

    #! Returns @ref True if the event was already reported, and remembers it otherwise
    /** Tableau's documentation says that the payloads of a repeated event are identical
    */
    private bool isRepeated(hash<auto> payload) {
        if (tableau_event_type == TABLEAU_EVENT_DATASOURCE_UPDATED) {
            return False;
        }
        string key = sprintf("%y/%y", payload.resource_luid, payload.created_at);
        AutoLock al(seen_lock);
        if (seen{key}) {
            return True;
        }
        seen{key} = True;
        if (seen.size() > MaxSeenEvents) {
            remove seen{seen.firstKey()};
        }
        return False;
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            event_name: <DataProviderMessageInfo>{
                "desc": sprintf("Fires when a Tableau %s event occurs", tableau_event_type),
                "type": new TableauWebhookEventDataType(),
            },
        };
    }

    #! Returns example event data for documentation/testing
    private auto getExampleEventDataImpl(string event_id) {
        return getExampleEventData();
    }

    #! Returns example webhook event data
    hash<auto> getExampleEventData() {
        return {
            "resource": tableau_event_type =~ /Refresh/ ? "EXTRACTS" : "DATASOURCE",
            "event_type": tableau_event_type,
            "resource_name": "Example Datasource",
            "resource_luid": "a1b2c3d4-e5f6-7890-abcd-ef1234567890",
            "site_luid": "f1e2d3c4-b5a6-7890-abcd-ef1234567890",
            "created_at": 2026-01-15T10:30:00Z,
        };
    }
}

} # namespace TableauDataProvider
