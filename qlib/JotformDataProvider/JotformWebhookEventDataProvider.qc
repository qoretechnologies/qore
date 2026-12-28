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

    JotForm does not sign its deliveries.  Only the number of the submission is taken from a delivery; the submission is
    then read with the API and must belong to the form that the trigger watches.  A delivery that is sent again gives
    another event.

    @since JotformDataProvider 1.7
*/
public class JotformWebhookEventDataProvider inherits JotformDataProviderBase, DataProvider::DelayedObservable {
    private {
        #! Form ID to watch
        *string formID;

        #! Webhook info returned from DataProviderWebhook::createWebhook()
        *hash<auto> webhook_info;

        #! The title of the form when the trigger was started
        *string form_title;

        #! True if JotForm has the webhook
        bool registered;
    }

    private:internal {
        #! Held from the time when the ID of a webhook is looked up until it is deleted, for all triggers
        static Mutex deletion_lock();

        #! The time to wait for the lock
        const DeletionLockTimeout = 60s;

        #! How often the deletion is tried if another client changes the webhooks of the form at the same time
        const DeletionTries = 3;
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
            form_title = getText(doGet("/form/" + formID).content.title);

            # the API takes the address as a form field
            doPostFormEncoded(sprintf("/form/%s/webhooks", formID), {
                "webhookURL": webhook_info.url,
            });
            registered = True;

            log(LoggerLevel::INFO, "%s: registered webhook %y for form %s", self.className(),
                DataProviderWebhook::getMaskedUrl(webhook_info.url), formID);
        } catch (hash<ExceptionInfo> ex) {
            list<auto> hidden = (webhook_info.url,);
            # Clean up local webhook on failure
            if (webhook_info) {
                DataProvider::DataProviderWebhook::deleteWebhook(webhook_info);
                remove webhook_info;
            }
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden);
        }
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns data provider static info
    private abstract hash<DataProviderInfo> getStaticInfoImpl();

    #! Returns the fields of the event that only this trigger has
    /** @param submission the submission as the API has it

        @return the fields, or @ref nothing if there is no event for the submission
    */
    private abstract *hash<auto> getEventFields(hash<auto> submission);

    #! Handles a delivery of the webhook, which can come from anybody who knows its address
    private handleWebhookEvent(auto payload) {
        *string id;
        if (payload.typeCode() == NT_HASH) {
            auto number = payload.submissionID ?? payload.submission_id;
            if (number.typeCode() == NT_STRING && regex(number, "^[0-9]{1,32}\\z")) {
                id = number;
            }
        }
        if (!exists id) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for form %s: it does not have the number of a submission",
                self.className(), formID);
            return;
        }

        *hash<auto> submission;
        try {
            submission = getHash(doGet("/submission/" + id).content);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "%s: error reading submission %s of a delivery for form %s: %s", self.className(),
                id, formID, http_get_masked_exception_string(ex));
            return;
        }
        if (getText(submission.id) !== id || getText(submission.form_id) !== formID) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for form %s: submission %s is not one of form %s",
                self.className(), formID, id, formID);
            return;
        }

        *hash<auto> fields = getEventFields(submission);
        if (!fields) {
            log(LoggerLevel::DEBUG, "%s: there is no event for submission %s of form %s", self.className(), id,
                formID);
            return;
        }

        notifyObservers(getName(), {
            "submissionID": id,
            "formID": formID,
            "formTitle": form_title,
            "ip": getText(submission.ip),
            "createdAt": getText(submission.created_at),
        } + fields + {
            "answers": getHash(submission.answers),
            "rawRequest": submission,
        });
    }

    #! Returns a hash as it is, and @ref nothing for any other value
    private static *hash<auto> getHash(auto value) {
        if (value.typeCode() == NT_HASH) {
            return value;
        }
    }

    #! Returns a string or a number as a string, and @ref nothing for any other value
    private static *string getText(auto value) {
        switch (value.typeCode()) {
            case NT_STRING:
            case NT_INT:
            case NT_NUMBER:
            case NT_FLOAT:
                return value.toString();
        }
    }

    #! Stops the webhook and cleans up
    private stopEventsIntern() {
        # Delete webhook from JotForm first
        if (registered) {
            try {
                deleteJotformWebhook();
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

    #! Deletes the webhook at JotForm
    /** The ID of a webhook is its place in the list of the form, so it changes when an earlier webhook is deleted: the
        triggers of this process delete their webhooks one after the other.  JotForm has no way to delete a webhook by
        its address, so a change of another client between the two requests cannot be excluded; it is noticed
        afterwards.
    */
    private deleteJotformWebhook() {
        if (deletion_lock.lock(DeletionLockTimeout)) {
            throw "JOTFORM-WEBHOOK-ERROR", "timeout waiting for other triggers that delete their webhooks";
        }
        on_exit deletion_lock.unlock();

        *string id = getWebhookId();
        if (!exists id) {
            log(LoggerLevel::WARN, "%s: JotForm no longer has the webhook for form %s", self.className(), formID);
            return;
        }
        for (int i = 0; i < DeletionTries; ++i) {
            doDelete(sprintf("/form/%s/webhooks/%s", formID, id));
            id = getWebhookId();
            # "0" is an ID
            if (!exists id) {
                log(LoggerLevel::INFO, "%s: deleted the JotForm webhook for form %s", self.className(), formID);
                return;
            }
            log(LoggerLevel::ERROR, "%s: another client changed the webhooks of form %s at the same time; a webhook "
                "that is not the trigger's own may have been deleted", self.className(), formID);
        }
        log(LoggerLevel::ERROR, "%s: JotForm still has the webhook for form %s", self.className(), formID);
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
