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
        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! Linear webhook ID for cleanup
        *string linear_webhook_id;

        #! The secret that the webhook is registered with; Linear signs each delivery with it
        *string webhook_secret;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : LinearDataProviderBase(options) {
    }

    #! Creates the object with a REST client
    constructor(LinearRestClient::LinearRestClientIo rest) : LinearDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        stopEventsIntern();
    }

    #! Returns the data provider name, which is the ID of the event
    abstract string getName();

    #! Returns what the webhook is registered for: \c resourceTypes and either \c teamId or \c allPublicTeams
    private abstract hash<auto> getWebhookScope();

    #! Handles the content of a delivery whose signature is right
    private abstract handleVerifiedEvent(hash<auto> payload);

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

        # kept here, as a stop at the same time removes them
        push hidden, webhook_info.url;

        try {
            webhook_secret = DataProvider::WebhookDelivery::makeSecret();
            push hidden, webhook_secret;
            auto result = doGraphQLRequest(CreateWebhookMutation, {
                "input": getWebhookScope() + {
                    "url": webhook_info.url,
                    "label": sprintf("Qorus %s webhook", getName()),
                    "secret": webhook_secret,
                },
            });
            auto created = result.typeCode() == NT_HASH ? result.webhookCreate : NOTHING;
            if (created.typeCode() == NT_HASH && !created.success) {
                throw "LINEAR-WEBHOOK-ERROR", "Failed to create webhook with Linear";
            }
            linear_webhook_id = DataProvider::WebhookDelivery::getRegistrationId(
                created.typeCode() == NT_HASH ? created.webhook : NOTHING);
            log(LoggerLevel::INFO, "%s: registered webhook %y with Linear (ID: %s)", self.className(),
                DataProviderWebhook::getMaskedUrl(webhook_info.url), linear_webhook_id);
        } catch (hash<ExceptionInfo> ex) {
            remove webhook_secret;
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden, remove webhook_info);
        }
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Stops the webhook and cleans up
    private stopEventsIntern() {
        # Delete webhook from Linear first
        if (exists linear_webhook_id) {
            try {
                doGraphQL(DeleteWebhookMutation, {"id": linear_webhook_id});
                log(LoggerLevel::INFO, "%s: deleted Linear webhook %s", self.className(), linear_webhook_id);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "%s: error deleting Linear webhook: %s", self.className(),
                    http_get_masked_exception_string(ex));
            }
            remove linear_webhook_id;
        }
        remove webhook_secret;

        # Delete local webhook endpoint
        if (webhook_info) {
            DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
            remove webhook_info;
        }
    }

    #! Handles an incoming webhook delivery
    /** Checks the signature and the time of the delivery; handleVerifiedEvent() gets the content only if both are right
    */
    private final handleWebhookEvent(auto request) {
        string refusal;
        *hash<auto> payload = DataProvider::WebhookDelivery::getSignedJson(request, webhook_secret, SignatureHeader,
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

} # namespace LinearDataProvider
