# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JotformDataProvider module definition

/*  JotformWebhookEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JotformDataProvider module
public namespace JotformDataProvider {

#! Base class of the triggers that watch a form with a webhook
/** Note: JotForm webhooks only fire for submissions made through the form UI, not for
    API-created submissions. This is a platform limitation.

    @since JotformDataProvider 1.7
*/
public class JotformWebhookEventDataProvider inherits JotformDataProviderBase, DataProvider::DelayedObservable {
    private {
        #! Form ID to watch
        *string formID;

        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! True if JotForm has the webhook
        bool registered;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : JotformDataProviderBase(options) {
    }

    #! Creates the object with a REST client
    constructor(JotformRestClient::JotformRestClientIo rest) : JotformDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        stopEventsIntern();
    }

    #! Called when all observers have been added to the object
    observersReady() {
        # Get formID from context if not provided in constructor
        if (!formID) {
            *hash<auto> ctx = DataProvider::DataProviderDataContextHelper::getHash();
            if (ctx.formID) {
                formID = ctx.formID;
            }
        }
        if (!formID) {
            throw "JOTFORM-ERROR", sprintf("formID is required for the %y trigger", getName());
        }

        # Create local webhook endpoint
        webhook_info = DataProvider::DataProviderWebhook::createWebhook({
            "method": "POST",
            "callback": \handleWebhookEvent(),
        });

        # Register webhook with JotForm
        try {
            # the API takes the address as a form field
            doPostFormEncoded(sprintf("/form/%s/webhooks", formID), {
                "webhookURL": webhook_info.url,
            });
            registered = True;

            log(LoggerLevel::INFO, "%s: registered webhook %y for form %s", self.className(),
                DataProviderWebhook::getMaskedUrl(webhook_info.url), formID);
        } catch (hash<ExceptionInfo> ex) {
            # Clean up local webhook on failure
            if (webhook_info) {
                DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
                remove webhook_info;
            }
            rethrow;
        }
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns data provider static info
    private abstract hash<DataProviderInfo> getStaticInfoImpl();

    #! Handles a delivery of the webhook
    private abstract handleWebhookEvent(hash<auto> payload);

    #! Stops the webhook and cleans up
    private stopEventsIntern() {
        # Delete webhook from JotForm first
        if (registered) {
            try {
                *string id = getWebhookId();
                # "0" is an ID
                if (exists id) {
                    doDelete(sprintf("/form/%s/webhooks/%s", formID, id));
                    log(LoggerLevel::INFO, "%s: deleted JotForm webhook %s", self.className(), id);
                } else {
                    log(LoggerLevel::WARN, "%s: JotForm no longer has the webhook for form %s", self.className(),
                        formID);
                }
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "%s: error deleting JotForm webhook: %s", self.className(),
                    http_get_masked_exception_string(ex));
            }
            registered = False;
        }

        # Delete local webhook endpoint
        if (webhook_info) {
            DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
            remove webhook_info;
        }
    }

    #! Returns the ID that JotForm has for the webhook now, or @ref nothing if it does not have the webhook
    /** The API has the webhooks of a form as a list of addresses, and the ID of a webhook is its place there; it is
        looked up when it is used, because the place can change when another webhook is deleted.
    */
    private *string getWebhookId() {
        auto hooks = doGet(sprintf("/form/%s/webhooks", formID)).content;
        if (hooks.typeCode() == NT_LIST) {
            foreach auto address in (hooks) {
                if (address === webhook_info.url) {
                    return $#.toString();
                }
            }
        } else if (hooks.typeCode() == NT_HASH) {
            foreach hash<auto> i in (hooks.pairIterator()) {
                if (i.value === webhook_info.url) {
                    return i.key;
                }
            }
        }
    }
}

} # namespace JotformDataProvider
