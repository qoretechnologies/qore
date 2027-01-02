# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GitHubDataProvider module definition

/*  GitHubBaseEventDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the GitHubDataProvider module
public namespace GitHubDataProvider {
#! Base class for GitHub webhook event data providers
/** Registers a repository webhook with GitHub when observers are ready, verifies the signature on every
    delivery, and notifies observers for the one event the subclass watches.

    @section githubevent_verification Signature Verification

    A webhook endpoint is a URL anyone on the internet can post to.  Without verification it accepts whatever
    it is sent - a fabricated \c "pull request merged" or \c "release published" is enough to make an
    automation deploy code that was never written.

    So this provider creates every hook with a <b>shared secret</b>, generated per subscription from
    @ref Qore::get_random_bytes() "get_random_bytes()", and drops any delivery whose
    \c X-Hub-Signature-256 header does not verify against it.  A delivery arriving before the hook has been
    created is dropped too, because GitHub does not have the secret yet and cannot have signed it, and there is no
    option that turns the check off.

    <b>This is the part of the port that is not parity.</b> The application this module replaces registered its
    hooks with no \c config.secret at all, so GitHub sent no signature and none could be checked: every one
    of its triggers would fire on anything posted to its endpoint by anyone who learned the URL.

    @note The signature covers the <b>exact bytes</b> GitHub sent.  A body that has been parsed into a hash and
    re-serialized is a different sequence of bytes - key order, whitespace and number formatting all
    differ - so a delivery that arrives already parsed cannot be verified and is dropped with an error
    saying so, rather than being accepted unchecked.

    @section githubevent_scope The Repository Is an Option

    A GitHub webhook is registered on one repository, so \c owner and \c repo are required options rather
    than connection settings.  They are checked in
    @ref DataProvider::DelayedObservable::observersReady() "observersReady()" rather than in the
    constructor, because the provider is constructed as a <b>template</b> when the application's children are
    enumerated - before anyone has chosen a repository - and a constructor that threw then would make the
    event unlistable.

    @section githubevent_actions Which Deliveries Are Raised

    One GitHub event covers a whole family of changes: the \c issues event fires for \c opened, \c edited,
    \c closed, \c labeled and a dozen more.  An event called "New issue" that fired on all of them would be
    reporting something other than what it says, so a subclass naming an action in
    @ref getEventAction() raises only that one.  Set \c all_actions to receive every delivery of the
    underlying GitHub event instead, which is what the superseded application did.

    GitHub's own \c ping delivery - sent once when a hook is created - is always dropped: it is protocol
    noise, not an event.
*/
public class GitHubBaseEventDataProvider inherits AbstractDataProvider, DataProvider::DelayedObservable {
    public {
        #! The header carrying the HMAC-SHA256 signature
        const SignatureHeader = "x-hub-signature-256";

        #! The prefix GitHub writes before the signature digest
        const SignaturePrefix = "sha256=";

        #! The header carrying the GitHub event name
        const EventHeader = "x-github-event";

        #! The header carrying the unique delivery ID
        const DeliveryHeader = "x-github-delivery";

        #! GitHub's own "the hook was created" delivery, which is never an event
        const PingEvent = "ping";

        #! The number of random bytes in a generated webhook secret
        const SecretBytes = 32;

        #! Constructor options shared by every GitHub event provider
        const EventConstructorOptions = {
            "owner": <DataProviderOptionInfo>{
                "display_name": "Owner",
                "short_desc": "The user or organization that owns the repository",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The account the repository belongs to - a user or an organization",
                "required": True,
                "preselected": True,
                "ref_data": GitHubManifest::RefOwner,
                "allowed_values_creatable": True,
            },
            "repo": <DataProviderOptionInfo>{
                "display_name": "Repository",
                "short_desc": "The name of the repository to watch",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The repository name on its own, **not** `owner/name`",
                "required": True,
                "preselected": True,
                "ref_data": GitHubManifest::RefRepository,
                "allowed_values_creatable": True,
                "depends_on": ("owner",),
            },
            "all_actions": <DataProviderOptionInfo>{
                "display_name": "All actions",
                "short_desc": "Deliver every change the underlying GitHub event covers",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "One GitHub event covers a family of changes - the `issues` event fires for "
                    "`opened`, `edited`, `closed` and more - and this event normally raises only the one "
                    "that matches its name.\n\n"
                    "Set this to deliver every one of them instead, and read the payload's `action` "
                    "property to tell them apart. This is what the application this module replaces did.",
                "default_value": False,
            },
        };
    }

    private {
        #! The REST client used for API calls
        *GitHubRestClient::GitHubRestClientIo rest;

        #! The account owning the repository being watched
        *string owner;

        #! The repository being watched
        *string repo;

        #! Whether every delivery of the underlying GitHub event is raised
        bool all_actions = False;

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object
    /** @param rest the GitHub REST client to use for API calls
        @param options the event options; not validated here, because the provider is constructed as a
            template when the application's children are enumerated
    */
    constructor(*GitHubRestClient::GitHubRestClientIo rest, *hash<auto> options) {
        self.rest = rest;
        if (exists options.owner && options.owner.toString().val()) {
            owner = options.owner.toString();
        }
        if (exists options.repo && options.repo.toString().val()) {
            repo = options.repo.toString();
        }
        if (exists options.all_actions) {
            all_actions = parse_boolean(options.all_actions.toString());
        }
    }

    #! Returns the choices declared by this event's constructor options
    *hash<string, bool> getSupportedReferenceData() {
        return map {$1.value.ref_data: True}, getInfo().constructor_options.pairIterator(),
            $1.value.ref_data.val();
    }

    #! Use the manifest's listing action with the event's client and the current form values
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        if (rest && getSupportedReferenceData(){type}) {
            string action = GitHubManifest::ReferenceData{type}.action;
            return new GitHubDataProvider(rest).getChildProviderEx(action).getReferenceData(type, action_opts);
        }
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the data provider name
    string getName() {
        return getEventId();
    }

    #! Returns the GitHub event this provider subscribes to
    /** ex: \c "issues"
    */
    abstract string getGitHubEvent();

    #! Returns the payload \c action this event raises, or @ref nothing when the event has none
    /** \c push and \c create carry no \c action property at all, so those return @ref nothing.
    */
    abstract *string getEventAction();

    #! Returns the data provider event ID
    abstract string getEventId();

    #! Returns a description of what the event means
    abstract string getEventDesc();

    #! Returns the type of the payload this event carries
    abstract AbstractDataProviderType getEventType();

    #! Returns @ref True if the delivery is one this event reports
    /** The default accepts a delivery whose \c action matches @ref getEventAction(); an event that needs a
        different rule overrides this.
    */
    private bool acceptsDelivery(hash<auto> event) {
        if (all_actions) {
            return True;
        }
        *string action = getEventAction();
        if (!action.val()) {
            return True;
        }
        return event.action == action;
    }

    #! Called when all observers have been added to the object
    /** The options are checked here rather than in the constructor: this object is built as a template when
        the application's children are enumerated, before anyone has chosen a repository.
    */
    observersReady() {
        if (!owner.val() || !repo.val()) {
            throw "GITHUB-EVENT-ERROR", sprintf("the %y event needs both the \"owner\" and \"repo\" options "
                "to name the repository to watch", getEventId());
        }
        if (!rest) {
            throw "GITHUB-EVENT-ERROR", sprintf("cannot register a webhook for %y: no REST client is "
                "available", getEventId());
        }
        # the trigger can be deleted during its start, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        GitHubWebhooks webhooks(rest, owner, repo, getLogger());
        string event = getGitHubEvent();
        string secret = get_random_bytes(SecretBytes).toHex();
        started.startWebhook({
            "method": "POST",
            "signature_headers": (SignatureHeader, EventHeader, DeliveryHeader),
        }, sub (auto request) { handleWebhookEvent(request, secret); },
            DataProvider::WebhookDelivery::getClientCredentials(rest) + secret,
            string sub (string url) { return webhooks.registerWebhook(url, event, secret); },
            \webhooks.deleteWebhook(), getLogger(), self.className());
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns the event this provider raises, and the shape of what it carries
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventId(): <DataProviderMessageInfo>{
                "desc": getEventDesc(),
                "type": getEventType(),
            },
        };
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "name": getEventId(),
            "type": self.className(),
            "supports_observable": True,
            "constructor_options": EventConstructorOptions,
        };
    }

    #! Stops the webhook and removes the hook from the repository
    /** @param last if @ref True, the trigger cannot be started again
    */
    private stopEventsIntern(bool last = False) {
        # another thread can delete the trigger at any time, so all that is needed is read first; nothing that can fail
        # comes before the stop, which deletes the webhook of the infrastructure also if the client is gone
        DataProvider::WebhookTriggerState stopping = state;
        auto client = rest;
        *string hook_owner = owner;
        *string hook_repo = repo;
        string trigger_name = self.className();
        *LoggerInterface webhook_logger = getLogger();
        stopping.stopWebhook(sub (string id) {
            new GitHubWebhooks(client, hook_owner, hook_repo, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handles an incoming webhook delivery
    /** @param request the delivery
        @param secret the secret that the hook is registered with
    */
    private handleWebhookEvent(auto request, string secret) {
        if (request.typeCode() != NT_HASH) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery without headers: the webhook infrastructure must support "
                "\"signature_headers\"", self.className());
            return;
        }
        *hash<auto> event = verifyAndParse(request, secret);
        if (!event) {
            return;
        }
        *string delivered = getHeader(request, EventHeader);
        if (delivered == PingEvent) {
            log(LoggerLevel::DEBUG, "%s: ignoring GitHub's \"ping\" delivery %y", self.className(),
                getHeader(request, DeliveryHeader));
            return;
        }
        # a hook is created for one event, but a delivery is not trustworthy input just because it was
        # signed, and a hook can be edited in the GitHub UI to send more
        if (delivered.val() && delivered != getGitHubEvent()) {
            log(LoggerLevel::DEBUG, "%s: ignoring GitHub event %y (watching %y)", self.className(), delivered,
                getGitHubEvent());
            return;
        }
        if (!acceptsDelivery(event)) {
            log(LoggerLevel::DEBUG, "%s: ignoring a %y delivery with action %y (watching %y)",
                self.className(), getGitHubEvent(), event.action, getEventAction());
            return;
        }
        log(LoggerLevel::DEBUG, "%s: received %s delivery %y", self.className(), getGitHubEvent(),
            getHeader(request, DeliveryHeader));
        notifyObservers(getEventId(), event);
    }

    #! Verifies a delivery's signature and returns the parsed payload, or nothing if it must be dropped
    private *hash<auto> verifyAndParse(hash<auto> request, string secret) {
        # the signature covers the exact bytes GitHub sent, so a body that has already been parsed cannot be
        # verified: re-serializing it produces different bytes
        *data body = getRawBody(request);
        if (!exists body) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose raw body is not available; the signature "
                "covers the bytes as sent and cannot be checked against a re-serialized body",
                self.className());
            return;
        }

        *string sig = getHeader(request, SignatureHeader);
        if (!sig.val()) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery with no %s header", self.className(),
                SignatureHeader);
            return;
        }
        if (sig.find(SignaturePrefix) != 0) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose %s header is not an %s digest",
                self.className(), SignatureHeader, SignaturePrefix);
            return;
        }

        if (!DataProvider::WebhookSignature::verify(<DataProvider::WebhookSignatureInfo>{
            "secret": secret,
            "payload": body,
            "signatures": (sig.substr(SignaturePrefix.size()),),
        })) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose signature did not verify",
                self.className());
            return;
        }

        auto parsed;
        try {
            parsed = parse_json(binary(body).toString("UTF-8"), json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            # only a body that is not valid is dropped: a cancelled thread, for example, stops here
            if (ex.err !~ /^(JSON-PARSE-ERROR|INVALID-ENCODING)$/) {
                rethrow;
            }
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose body cannot be read: %s", self.className(),
                log_get_masked_exception_summary(ex));
            return;
        }
        if (parsed.typeCode() != NT_HASH) {
            log(LoggerLevel::ERROR, "%s: dropping a delivery whose body is not a JSON object (type %y)",
                self.className(), parsed.type());
            return;
        }
        return parsed;
    }

    #! Returns the raw body bytes of a delivery, if available
    private *data getRawBody(hash<auto> request) {
        # the webhook infrastructure may present the unparsed body under either name; a body that arrives
        # already parsed is deliberately not accepted here
        foreach string key in (("body_raw", "body-raw", "raw_body", "body")) {
            auto value = request{key};
            switch (value.typeCode()) {
                case NT_STRING:
                case NT_BINARY:
                    return value;
            }
        }
    }

    #! Returns a header of a delivery, if present
    private *string getHeader(hash<auto> request, string name) {
        *hash<auto> hdr = request.hdr ?? request.headers;
        foreach hash<auto> i in (hdr.pairIterator()) {
            if (i.key.lwr() == name) {
                return i.value.toString();
            }
        }
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

#! Creates and deletes the hook of a trigger on its repository
/** This is not done by the trigger itself, as the trigger can be deleted while its start still creates the hook
*/
class GitHubWebhooks {
    private:internal {
        #! The REST client
        GitHubRestClient::GitHubRestClientIo rest;

        #! The repository with its owner
        string repository;

        #! The path of the hooks of the repository
        string path;

        #! The logger of the trigger
        *LoggerInterface logger;
    }

    #! Creates the object
    /** @param rest the REST client
        @param owner the account that owns the repository
        @param repo the name of the repository
        @param logger the logger of the trigger
    */
    constructor(GitHubRestClient::GitHubRestClientIo rest, string owner, string repo, *LoggerInterface logger) {
        self.rest = rest;
        repository = owner + "/" + repo;
        path = sprintf("/repos/%s/hooks", repository);
        self.logger = logger;
    }

    #! Creates the hook
    /** The hook is created with the secret, so that every delivery has a signature that the trigger can check.

        @param url the address of the webhook
        @param event the GitHub event that the hook is for
        @param secret the secret

        @return the ID of the hook
    */
    string registerWebhook(string url, string event, string secret) {
        on_error rethrow $1.err, sprintf("%s (while registering a GitHub webhook on %s for %y)", $1.desc, repository,
            event);
        string id = DataProvider::WebhookDelivery::getRegistrationId(rest.restPost(path, {
            "name": "web",
            "active": True,
            "events": (event,),
            "config": {
                "url": url,
                "content_type": "json",
                "secret": secret,
                # GitHub checks the TLS certificate by default; the value makes the choice visible
                "insecure_ssl": "0",
            },
        }).body);
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "GitHubBaseEventDataProvider", url, id,
            event + " on " + repository);
        return id;
    }

    #! Deletes the hook; an error of the service is only logged
    /** @param id the ID of the hook
    */
    deleteWebhook(string id) {
        try {
            rest.restDel(path + "/" + encode_url(id, True));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            if (logger) {
                # this can also be a status of 404: GitHub gives it as well if the token may not see the hooks
                string shown = DataProvider::WebhookTriggerState::getShownRegistration(id);
                string text = http_get_masked_exception_string(ex);
                logger.warn("GitHubBaseEventDataProvider: could not delete GitHub webhook %s on %s: %s", shown,
                    repository, shown == id ? text : DataProvider::WebhookDelivery::getMaskedText(text, (id,)));
            }
        }
    }
}

}
