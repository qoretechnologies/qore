# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LinearDataProvider module definition

/*  LinearBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the LinearDataProvider module
public namespace LinearDataProvider {

#! Base class of the Linear event data providers, which use webhooks
/** Each webhook is registered with a new secret, which Linear signs each delivery with; a delivery without the right
    signature, or one that was sent at another time, is refused and logged.

    @since %LinearDataProvider 1.7
*/
public class LinearBaseEventDataProvider inherits LinearDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! The header with the signature: the HMAC-SHA256 of the body in hexadecimal digits
        const SignatureHeader = "linear-signature";

        #! How far the time when Linear sent a delivery may be from the time of this server
        const ReplayTolerance = 5m;
    }

    private {
        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : LinearDataProviderBase(options) {
    }

    #! Creates the object with a REST client
    constructor(LinearRestClient::LinearRestClientIo rest) : LinearDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the data provider name, which is the ID of the event
    abstract string getName();

    #! Returns what the webhook is registered for: \c resourceTypes and either \c teamId or \c allPublicTeams
    private abstract hash<auto> getWebhookScope();

    #! Handles the content of a delivery whose signature is right
    private abstract handleVerifiedEvent(hash<auto> payload);

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        LinearWebhooks webhooks(rest, getLogger());
        string name = getName();
        hash<auto> scope = getWebhookScope();
        string secret = DataProvider::WebhookDelivery::makeSecret();
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SignatureHeader,),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) {
                return webhooks.registerWebhook(name, scope + {
                    "url": url,
                    "label": sprintf("Qorus %s webhook", name),
                    "secret": secret,
                });
            }, \webhooks.deleteWebhook(), getLogger(), self.className());
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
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
            new LinearWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handles an incoming webhook delivery
    /** Checks the signature and the time of the delivery; handleVerifiedEvent() gets the content only if both are right
    */
    private final handleWebhookEvent(auto request, string secret) {
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getSignedJson(request, secret, SignatureHeader,
            \refusal);
        if (!payload) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: %s", self.className(), getName(),
                refusal);
            return;
        }
        # a signature alone stays right for ever, so a captured delivery could be sent again; the time is in the body,
        # which is signed; Linear repeats a delivery that was not answered after a minute, an hour and six hours, and
        # does not document if a repeated one has a new time: with the old one, only the first repetition is in time
        auto sent = payload.webhookTimestamp;
        int now = clock_getmillis();
        int tolerance = ReplayTolerance.durationMilliseconds();
        if (sent.typeCode() != NT_INT || sent < now - tolerance || sent > now + tolerance) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for %s: its time is %y, which must be within %y of "
                "the time of this server; it is a late retry, or was sent again by somebody else; if all deliveries "
                "are dropped, check the clock of this server", self.className(), getName(),
                sent.typeCode() == NT_INT ? date_ms(sent) : "missing", ReplayTolerance);
            return;
        }
        handleVerifiedEvent(payload);
    }
}

#! Registers and deletes the webhook of a trigger at Linear
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class LinearWebhooks inherits LinearDataProviderBase {
    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(LinearRestClient::LinearRestClientIo rest, *LoggerInterface logger)
            : LinearDataProviderBase(rest) {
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
            "desc": "The webhooks of the Linear triggers",
        };
    }

    #! Registers a webhook with Linear
    /** @param name the name of the trigger
        @param input the values of the webhook

        @return the ID of the webhook
    */
    string registerWebhook(string name, hash<auto> input) {
        auto result = doGraphQLRequest(CreateWebhookMutation, {"input": input});
        auto created = result.typeCode() == NT_HASH ? result.webhookCreate : NOTHING;
        if (created.typeCode() == NT_HASH && !created.success) {
            throw "LINEAR-WEBHOOK-ERROR", "Failed to create webhook with Linear";
        }
        string id = DataProvider::WebhookDelivery::getRegistrationId(
            created.typeCode() == NT_HASH ? created.webhook : NOTHING);
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "LinearBaseEventDataProvider", input.url, id, name);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            doGraphQL(DeleteWebhookMutation, {"id": id});
            log(LoggerLevel::INFO, "LinearBaseEventDataProvider: deleted Linear webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            string shown = DataProvider::WebhookTriggerState::getShownRegistration(id);
            string text = http_get_masked_exception_string(ex);
            log(LoggerLevel::ERROR, "LinearBaseEventDataProvider: error deleting Linear webhook %s: %s", shown,
                shown == id ? text : DataProvider::WebhookDelivery::getMaskedText(text, (id,)));
        }
    }
}

} # namespace LinearDataProvider
