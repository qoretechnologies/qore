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

    An infrastructure with a queue for deliveries answers JotForm at once and reads the submission then, again later if
    it cannot be read for a moment.

    @since JotformDataProvider 1.7
*/
public class JotformWebhookEventDataProvider inherits JotformDataProviderBase, DataProvider::DelayedObservable {
    private {
        #! Why a delivery without the number of a submission is refused
        const NoNumber = "it does not have the number of a submission";

        #! Form ID to watch
        *string formID;

        #! The webhook, and if the trigger is started
        /** The registration is the address of the webhook, which finds it at JotForm
        */
        DataProvider::WebhookTriggerState state();

        #! The title of the form when the trigger was started
        *string form_title;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : JotformDataProviderBase(options) {
    }

    #! Creates the object with a REST client
    constructor(JotformRestClient::JotformRestClientIo rest) : JotformDataProviderBase(rest) {
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted while it starts, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        string trigger_name = self.className();
        *LoggerInterface webhook_logger = getLogger();
        *int start = started.start();
        if (!exists start) {
            # another webhook would replace the first one, which nothing would delete
            return;
        }
        try {
            startWebhook(started, start, trigger_name, webhook_logger);
        } catch (hash<ExceptionInfo> ex) {
            if (*hash<auto> webhook_info = started.fail(start)) {
                started.deleteWebhook(webhook_info, webhook_logger, trigger_name);
            }
            rethrow;
        }
    }

    #! Makes the webhook of the trigger and registers it with the service
    /** @param started the state of the trigger, which is still there if the trigger is deleted meanwhile
        @param start the number of the start
        @param trigger_name the name of the trigger for the log
        @param webhook_logger the logger of the trigger
    */
    private startWebhook(DataProvider::WebhookTriggerState started, int start, string trigger_name,
            *LoggerInterface webhook_logger) {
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

        # this is still there if the trigger is deleted meanwhile
        JotformFormWebhooks webhooks(rest, formID, trigger_name, webhook_logger);
        # what the error of a registration must not have
        list<auto> hidden = DataProvider::WebhookDelivery::getClientCredentials(rest);

        # Create local webhook endpoint
        hash<auto> webhook_info = DataProvider::DataProviderWebhook::createWebhook({
            "method": "POST",
            # a delivery to the webhook of an earlier start has no event
            "callback": auto sub (auto payload) { handleWebhookEvent(payload, start); },
            # for an infrastructure that answers the service at once; a delivery that waits belongs to the next start of
            # the trigger, too, so only "accept" looks at the start
            "delivery_queue": {
                "accept": *string sub (auto payload) {
                    return started.isCurrent(start) ? checkDelivery(payload) : "the trigger was stopped";
                },
                "read": auto sub (auto payload) { return readDelivery(payload); },
                "process": sub (auto payload, auto data) { processDelivery(payload, data); },
            },
        });
        # a delivery can come before the answer to the registration
        if (!started.setWebhook(start, webhook_info)) {
            started.deleteWebhook(webhook_info, webhook_logger, trigger_name);
            return;
        }

        # Register webhook with JotForm
        string url = webhook_info.url;
        bool requested = False;

        try {
            *string title = getText(webhooks.getForm().title);
            if (!started.isCurrent(start)) {
                # the stop deleted the webhook, which is not registered yet
                return;
            }

            form_title = title;
            requested = True;
            webhooks.registerWebhook(url);
        } catch (hash<ExceptionInfo> ex) {
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden + url, started.fail(start),
                requested, started);
        }

        if (!started.setRegistration(start, url)) {
            # stopped while the webhook was registered, so the stop did not know of it
            started.unregisterWebhook(\webhooks.deleteWebhook(), url, webhook_logger, trigger_name);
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
    /** @param payload the body of the delivery
        @param start the number of the start that made the webhook
    */
    private handleWebhookEvent(auto payload, int start) {
        if (!state.isCurrent(start)) {
            log(LoggerLevel::INFO, "%s: dropping a delivery for form %s: the trigger was stopped", self.className(),
                formID);
            return;
        }

        *string id = getSubmissionId(payload);
        if (!exists id) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for form %s: %s", self.className(), formID, NoNumber);
            return;
        }

        *hash<auto> submission;
        try {
            submission = readSubmission(id);
        } catch (hash<ExceptionInfo> ex) {
            # an answer that is too large for the memory limit is so each time, so that is an error of the submission
            if (DataProvider::WebhookDelivery::isStop(ex) && ex.err != "SANDBOX-MEMORY-LIMIT") {
                rethrow;
            }
            # without anything of the answer
            log(LoggerLevel::ERROR, "%s: error reading submission %s of a delivery for form %s: %s", self.className(),
                id, formID, getReadError(ex));
            if (DataProvider::WebhookDelivery::isTemporaryError(ex)) {
                # the service gets no success for the delivery, so that it can send it again
                throw "JOTFORM-WEBHOOK-ERROR", "the submission of a delivery could not be read from the JotForm API";
            }
            return;
        }
        if (!isSubmission(submission, id)) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery for form %s: submission %s is not one of form %s",
                self.className(), formID, id, formID);
            return;
        }

        if (!state.isCurrent(start)) {
            log(LoggerLevel::INFO, "%s: dropping a delivery for form %s: the trigger was stopped while submission %s "
                "was read", self.className(), formID, id);
            return;
        }
        raiseEvent(id, submission);
    }

    #! Returns the number of the submission of a delivery, if it has one
    private static *string getSubmissionId(auto payload) {
        if (payload.typeCode() == NT_HASH) {
            auto number = payload.submissionID ?? payload.submission_id;
            if (number.typeCode() == NT_STRING && regex(number, "^[0-9]{1,32}\\z")) {
                return number;
            }
        }
    }

    #! Returns @ref True if this is the submission with the given number, and one of the form of the trigger
    private bool isSubmission(*hash<auto> submission, string id) {
        return getText(submission.id) === id && getText(submission.form_id) === formID;
    }

    #! Checks a delivery before it is stored in the queue of the infrastructure
    /** @param payload the body of the delivery

        @return the reason if it is refused
    */
    private *string checkDelivery(auto payload) {
        return exists getSubmissionId(payload) ? NOTHING : NoNumber;
    }

    #! Reads the submission of a delivery from the queue of the infrastructure
    /** This makes one request that reads, starts no thread and raises no event, so it can be called again.

        @param payload the body of a delivery that checkDelivery() accepted

        @return the submission

        @throw WEBHOOK-READ-RETRY the submission could not be read, but can be there later
        @throw WEBHOOK-READ-ERROR the submission cannot be read, or it is not one of the form of the trigger
    */
    private hash<auto> readDelivery(auto payload) {
        *string id = getSubmissionId(payload);
        if (!exists id) {
            throw "WEBHOOK-READ-ERROR", sprintf("a delivery for form %s: %s", formID, NoNumber);
        }
        DataProvider::WebhookReadLimit limit();
        *hash<auto> submission;
        try {
            submission = DataProvider::DataProviderRetryUtil::runWithoutRetries(*hash<auto> sub () {
                return readSubmission(id, limit.getRequestOptions());
            });
        } catch (hash<ExceptionInfo> ex) {
            DataProvider::WebhookDelivery::throwReadError(ex, sprintf("submission %s of a delivery for form %s could "
                "not be read from the JotForm API: %s", id, formID, getReadError(ex)),
                ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("headers") && ex.arg.headers.typeCode() == NT_HASH
                    ? ex.arg.headers
                    : NOTHING);
        }
        if (!isSubmission(submission, id)) {
            throw "WEBHOOK-READ-ERROR", sprintf("submission %s of a delivery is not one of form %s", id, formID);
        }
        return submission;
    }

    #! Raises the event of a delivery from the queue of the infrastructure
    /** @param payload the body of the delivery
        @param submission what readDelivery() returned
    */
    private processDelivery(auto payload, auto submission) {
        raiseEvent(getSubmissionId(payload), submission);
    }

    #! Returns the error of the request for a submission without anything of the answer
    private string getReadError(hash<ExceptionInfo> ex) {
        return ex.err == "JOTFORM-WEBHOOK-ERROR" ? log_get_masked_exception_desc(ex)
            : log_get_masked_exception_code(ex);
    }

    #! Raises the event for a submission, if there is one
    private raiseEvent(string id, hash<auto> submission) {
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

    #! Returns a submission from the API
    /** @param id the number of the submission
        @param limits options for the request, from WebhookReadLimit::getRequestOptions()

        @return the submission, or @ref nothing if the answer has none

        @throw JOTFORM-WEBHOOK-ERROR the answer is an error; the argument has the \c status_code and the \c headers
    */
    private *hash<auto> readSubmission(string id, *hash<auto> limits) {
        hash<auto> response = rest.restDoRequestWithOptions("GET", "/submission/" + id, NOTHING, NOTHING, {
            # the client would raise an error that is in the body of the answer, without the status
            "error_passthru": True,
            "allow_any_response": True,
        } + limits);
        *hash<auto> body = getHash(response.body);
        int status = response.status_code;
        # the API also gives the status in the body
        if (status < 300 && (*string code = getText(body.responseCode))) {
            status = code.toInt();
        }
        if (status >= 300) {
            throw "JOTFORM-WEBHOOK-ERROR", sprintf("the answer has the status %d", status),
                {"status_code": status, "headers": response.headers};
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
    /** @param last if @ref True, the trigger cannot be started again
    */
    private stopEventsIntern(bool last = False) {
        # another thread can delete the trigger at any time, so all that is needed is read first; nothing that can fail
        # comes before the stop, which deletes the webhook of the infrastructure also if the client is gone
        DataProvider::WebhookTriggerState stopping = state;
        auto client = rest;
        auto form = formID;
        string owner = self.className();
        *LoggerInterface webhook_logger = getLogger();
        stopping.stopWebhook(sub (string id) {
            new JotformFormWebhooks(client, form, owner, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, owner);
    }
}

#! Registers and deletes the webhook of a trigger at JotForm
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook

    @since JotformDataProvider 1.7
*/
public class JotformFormWebhooks inherits Logger::LoggerWrapper {
    private:internal {
        #! The REST client
        JotformRestClient::JotformRestClientIo rest;

        #! The number of the form
        string form;

        #! The name of the class of the trigger, for the log
        string owner;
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

    #! Creates the object
    /** @param rest the REST client
        @param form the number of the form
        @param owner the name of the class of the trigger
        @param logger the logger of the trigger
    */
    constructor(JotformRestClient::JotformRestClientIo rest, string form, string owner, *LoggerInterface logger) {
        self.rest = rest;
        self.form = form;
        self.owner = owner;
        # not with setLogger(): this object is made for its trigger, also if a sandbox calls the trigger, and
        # setLogger() allows no logger of the host then
        self.logger = logger;
    }

    #! Returns the form
    *hash<auto> getForm() {
        auto content = checkResponse(rest.restGet("/form/" + form)).content;
        return content.typeCode() == NT_HASH ? content : NOTHING;
    }

    #! Registers a webhook with JotForm
    /** @param url the address of the webhook
    */
    registerWebhook(string url) {
        # the API takes the address as a form field
        checkResponse(rest.restDoRawRequest("POST", sprintf("/form/%s/webhooks", form),
            "webhookURL=" + encode_url(url, True), {"Content-Type": "application/x-www-form-urlencoded"}));
        # raises nothing, as the state of the trigger must learn of the webhook
        DataProvider::WebhookDelivery::logRegistration(logger, owner, url, NOTHING, "form " + form);
    }

    #! Deletes the webhook at JotForm; an error of the service is only logged
    deleteWebhook(string url) {
        try {
            deleteWebhookIntern(url);
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            log(LoggerLevel::ERROR, "%s: error deleting JotForm webhook: %s", owner,
                http_get_masked_exception_string(ex));
        }
    }

    #! Deletes the webhook at JotForm
    /** The ID of a webhook is its place in the list of the form, so it changes when an earlier webhook is deleted: the
        triggers of this process delete the webhooks of a form one after the other.  JotForm has no way to delete a
        webhook by its address, so a change of another client at the same time cannot be excluded: the lists before and
        after the deletion are compared, and it is an error in the log if the form lost any other webhook.

        @param url the address of the webhook
    */
    private deleteWebhookIntern(string url) {
        JotformFormLock form_lock = getFormLock(form);
        on_exit releaseFormLock(form);
        if (form_lock.lock(DeletionLockTimeout)) {
            throw "JOTFORM-WEBHOOK-ERROR", "timeout waiting for other triggers that delete their webhooks";
        }
        on_exit form_lock.unlock();

        hash<auto> hooks = getWebhooks() ?? {};
        *string id = getWebhookId(hooks, url);
        if (!exists id) {
            log(LoggerLevel::WARN, "%s: JotForm no longer has the webhook for form %s", owner, form);
            return;
        }
        *hash<ExceptionInfo> error;
        for (int i = 0; i < DeletionTries; ++i) {
            try {
                checkResponse(rest.restDel(sprintf("/form/%s/webhooks/%s", form, id), NOTHING));
            } catch (hash<ExceptionInfo> ex) {
                if (DataProvider::WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
                # the webhook can have been deleted all the same, if only the answer was lost
                error = ex;
            }
            *hash<auto> left;
            try {
                left = getWebhooks();
            } catch (hash<ExceptionInfo> ex) {
                if (DataProvider::WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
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
            if (*list<auto> lost = getLostWebhooks(hooks, left, url)) {
                log(LoggerLevel::ERROR, "%s: form %s lost webhooks that are not the trigger's own while the trigger "
                    "deleted its webhook: %y; another client changed the webhooks at the same time, or the request was "
                    "sent twice; check the webhooks in the settings of the form", owner, form,
                    (map $1.typeCode() == NT_STRING ? DataProviderWebhook::getMaskedUrl($1) : $1.type(), lost));
            }
            id = getWebhookId(left, url);
            # "0" is an ID
            if (!exists id) {
                log(LoggerLevel::INFO, "%s: deleted the JotForm webhook for form %s", owner, form);
                return;
            }
            # the request was refused, or can take effect later: another one could then delete another webhook
            if (error || left == hooks) {
                break;
            }
            hooks = left;
        }
        log(LoggerLevel::ERROR, "%s: JotForm still has the webhook for form %s, or did not confirm its deletion; its "
            "address is no longer valid: delete it in the settings of the form if it is there%s", owner,
            form,
            error ? ": " + http_get_masked_exception_string(error) : "");
    }

    #! Returns the addresses of the webhooks of the form by their IDs
    /** The API has them as a list or as a hash; the ID of a webhook is its place there.

        @return the addresses, or @ref nothing if the answer has neither a list nor a hash
    */
    private *hash<auto> getWebhooks() {
        auto hooks = checkResponse(rest.restGet(sprintf("/form/%s/webhooks", form))).content;
        switch (hooks.typeCode()) {
            case NT_LIST:
                return map {$#.toString(): $1}, hooks;
            case NT_HASH:
                return hooks;
        }
    }

    #! Returns the ID of the trigger's webhook, or @ref nothing if it is not there
    private *string getWebhookId(hash<auto> hooks, string url) {
        foreach hash<auto> i in (hooks.pairIterator()) {
            if (i.value === url) {
                return i.key;
            }
        }
    }

    #! Returns the addresses other than the trigger's own that are missing in the second one of two lists
    private *list<auto> getLostWebhooks(hash<auto> before, hash<auto> after, string url) {
        list<auto> left = after.values();
        list<auto> rv = new list<auto>();
        foreach auto address in (before.values()) {
            if (address === url) {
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

    #! Returns the body of an answer, and raises an exception if it has an error
    private static hash<auto> checkResponse(hash<auto> response) {
        auto body = response.body;
        # the API gives the status in the body, too; a client can also return an answer that is an error
        if (body.typeCode() != NT_HASH || response.status_code >= 300
            || (body.responseCode.val() && body.responseCode != 200)) {
            *string message = body.typeCode() == NT_HASH && body.message.typeCode() == NT_STRING
                ? body.message
                : NOTHING;
            hash<auto!> arg = {"body": body};
            # the status in the body can be a text
            *string status = body.typeCode() == NT_HASH && body.responseCode.typeCode() != NT_HASH
                    && body.responseCode.typeCode() != NT_LIST
                ? (body.responseCode.toString() =~ x/^([0-9]{3})\z/)[0]
                : NOTHING;
            if (status && status != "200") {
                arg.status_code = status.toInt();
            } else if (body.typeCode() != NT_HASH || response.status_code >= 300) {
                arg.status_code = response.status_code;
            }
            throw "JOTFORM-API-ERROR", message ?? "Unknown JotForm API error", arg;
        }
        return body;
    }
}

#! The lock of a form for the deletion of webhooks
class JotformFormLock inherits Mutex {
    public {
        #! The number of threads that use or wait for the lock; protected by JotformFormWebhooks
        int users = 0;
    }
}

} # namespace JotformDataProvider
