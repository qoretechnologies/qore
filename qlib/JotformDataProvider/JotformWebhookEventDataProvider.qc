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

        #! True from the stop of the trigger, or from a start that failed, until it is started again
        bool stopped = False;

        #! The number of times that the trigger was stopped; a delivery that is being processed ends when it changes
        int stop_count = 0;
    }

    private:internal {
        #! For each form with a trigger that deletes its webhook: the lock, and the number of its users
        /** Used only in static synchronized methods: a cancelled thread can still remove its entry there, while it
            could not lock a @ref Qore::Thread::Mutex "Mutex" any more
        */
        static hash<string, JotformFormLock> form_locks = {};

        #! The time to wait for the lock of a form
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

        # a delivery can come before the answer to the registration
        stopped = False;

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
            stopped = True;
            ++stop_count;
            list<auto> hidden = (webhook_info.url,);
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden, remove webhook_info);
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
        # read before the flag: a stop and a new start after it are seen, too
        int stops = stop_count;
        if (stopped) {
            log(LoggerLevel::INFO, "%s: dropping a delivery for form %s: the trigger was stopped", self.className(),
                formID);
            return;
        }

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
            submission = readSubmission(id);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # without anything of the answer
            log(LoggerLevel::ERROR, "%s: error reading submission %s of a delivery for form %s: %s", self.className(),
                id, formID, ex.err == "JOTFORM-WEBHOOK-ERROR" ? log_get_masked_exception_desc(ex)
                : log_get_masked_exception_code(ex));
            if (DataProvider::WebhookDelivery::isTemporaryError(ex)) {
                # the service gets no success for the delivery, so that it can send it again
                throw "JOTFORM-WEBHOOK-ERROR", "the submission of a delivery could not be read from the JotForm API";
            }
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

        if (stop_count != stops) {
            log(LoggerLevel::INFO, "%s: dropping a delivery for form %s: the trigger was stopped while submission %s "
                "was read", self.className(), formID, id);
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

    #! Returns a submission from the API
    /** @param id the number of the submission

        @return the submission, or @ref nothing if the answer has none

        @throw JOTFORM-WEBHOOK-ERROR the answer is an error; the argument has the \c status_code
    */
    private *hash<auto> readSubmission(string id) {
        hash<auto> response = rest.restDoRequestWithOptions("GET", "/submission/" + id, NOTHING, NOTHING, {
            # the client would raise an error that is in the body of the answer, without the status
            "error_passthru": True,
            "allow_any_response": True,
        });
        *hash<auto> body = getHash(response.body);
        int status = response.status_code;
        # the API also gives the status in the body
        if (status < 300 && (*string code = getText(body.responseCode))) {
            status = code.toInt();
        }
        if (status >= 300) {
            throw "JOTFORM-WEBHOOK-ERROR", sprintf("the answer has the status %d", status), {"status_code": status};
        }
        return getHash(body.content);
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
        # first of all, as deliveries can come until the webhook is deleted
        stopped = True;
        ++stop_count;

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
        triggers of this process delete the webhooks of a form one after the other.  JotForm has no way to delete a
        webhook by its address, so a change of another client at the same time cannot be excluded: the lists before and
        after the deletion are compared, and it is an error in the log if the form lost any other webhook.
    */
    private deleteJotformWebhook() {
        JotformFormLock form_lock = getFormLock(formID);
        on_exit releaseFormLock(formID);
        if (form_lock.lock(DeletionLockTimeout)) {
            throw "JOTFORM-WEBHOOK-ERROR", "timeout waiting for other triggers that delete their webhooks";
        }
        on_exit form_lock.unlock();

        hash<auto> hooks = getWebhooks() ?? {};
        *string id = getWebhookId(hooks);
        if (!exists id) {
            log(LoggerLevel::WARN, "%s: JotForm no longer has the webhook for form %s", self.className(), formID);
            return;
        }
        *hash<ExceptionInfo> error;
        for (int i = 0; i < DeletionTries; ++i) {
            try {
                doDelete(sprintf("/form/%s/webhooks/%s", formID, id));
            } catch (hash<ExceptionInfo> ex) {
                # the webhook can have been deleted all the same, if only the answer was lost
                error = ex;
            }
            *hash<auto> left;
            try {
                left = getWebhooks();
            } catch (hash<ExceptionInfo> ex) {
                error = error ?? ex;
            }
            if (!exists left) {
                # JotForm does not document its answer for a form without webhooks
                if (!error && hooks.size() == 1) {
                    left = {};
                } else {
                    break;
                }
            }
            if (*list<auto> lost = getLostWebhooks(hooks, left)) {
                log(LoggerLevel::ERROR, "%s: form %s lost webhooks that are not the trigger's own while the trigger "
                    "deleted its webhook: %y; another client changed the webhooks at the same time, or the request was "
                    "sent twice; check the webhooks in the settings of the form", self.className(), formID,
                    (map $1.typeCode() == NT_STRING ? DataProviderWebhook::getMaskedUrl($1) : $1.type(), lost));
            }
            id = getWebhookId(left);
            # "0" is an ID
            if (!exists id) {
                log(LoggerLevel::INFO, "%s: deleted the JotForm webhook for form %s", self.className(), formID);
                return;
            }
            # the request was refused, or can take effect later: another one could then delete another webhook
            if (error || left == hooks) {
                break;
            }
            hooks = left;
        }
        log(LoggerLevel::ERROR, "%s: JotForm still has the webhook for form %s, or did not confirm its deletion; its "
            "address is no longer valid: delete it in the settings of the form if it is there%s", self.className(),
            formID,
            error ? ": " + http_get_masked_exception_string(error) : "");
    }

    #! Returns the addresses of the webhooks of the form by their IDs
    /** The API has them as a list or as a hash; the ID of a webhook is its place there.

        @return the addresses, or @ref nothing if the answer has neither a list nor a hash
    */
    private *hash<auto> getWebhooks() {
        auto hooks = doGet(sprintf("/form/%s/webhooks", formID)).content;
        switch (hooks.typeCode()) {
            case NT_LIST:
                return map {$#.toString(): $1}, hooks;
            case NT_HASH:
                return hooks;
        }
    }

    #! Returns the ID of the trigger's webhook, or @ref nothing if it is not there
    private *string getWebhookId(hash<auto> hooks) {
        foreach hash<auto> i in (hooks.pairIterator()) {
            if (i.value === webhook_info.url) {
                return i.key;
            }
        }
    }

    #! Returns the addresses other than the trigger's own that are missing in the second one of two lists
    private *list<auto> getLostWebhooks(hash<auto> before, hash<auto> after) {
        list<auto> left = after.values();
        list<auto> rv = new list<auto>();
        foreach auto address in (before.values()) {
            if (address === webhook_info.url) {
                continue;
            }
            bool found = False;
            # an address can be there more than once
            for (int i = 0; i < left.size(); ++i) {
                if (left[i] === address) {
                    splice left, i, 1;
                    found = True;
                    break;
                }
            }
            if (!found) {
                push rv, address;
            }
        }
        return rv ? rv : NOTHING;
    }

    #! Returns the lock of a form for one more user
    private static synchronized JotformFormLock getFormLock(string form) {
        if (!form_locks{form}) {
            form_locks{form} = new JotformFormLock();
        }
        ++form_locks{form}.users;
        return form_locks{form};
    }

    #! Called when a user of the lock of a form no longer needs it
    private static synchronized releaseFormLock(string form) {
        if (!--form_locks{form}.users) {
            remove form_locks{form};
        }
    }
}

#! The lock of a form for the deletion of webhooks
class JotformFormLock inherits Mutex {
    public {
        #! The number of threads that use or wait for the lock; protected by JotformWebhookEventDataProvider
        int users = 0;
    }
}

} # namespace JotformDataProvider
