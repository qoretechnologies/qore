# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProvider webhook support

/* WebhookSupport.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {

#! Static webhook API callbacks
/** This class provides a static API for data providers to create and delete webhooks.
    The webhook infrastructure must be registered by the runtime environment
    before data providers can use these methods.

    The callbacks are registered once per process with registerWebhookApis(); they cannot be read or replaced
    by other code afterwards.

    @par Webhook Creation Callback
    The creation callback takes a hash with the following keys:
    - \c method (string): the HTTP method for the webhook (e.g., "POST")
    - \c callback (code): a callback taking the webhook payload to generate events
    - \c auth (*int): optional authentication requirement
    - \c perms (*list&lt;string&gt;): optional list of permissions
    - \c signature_headers (*list&lt;string&gt;): the headers that the callback needs to verify a signed delivery; see
      @ref DataProvider::DataProviderWebhook::createWebhook() "createWebhook()"
    - \c delivery_queue (*hash&lt;auto&gt;): the parts of the callback for an infrastructure with a queue for
      deliveries; see @ref DataProvider::DataProviderWebhook::createWebhook() "createWebhook()"

    Returns a hash with:
    - \c url (string): the public URL for the webhook
    - \c ctx (auto): context object for webhook deletion
    - \c delivery_queue (*bool): @ref True if the infrastructure uses the parts in \c delivery_queue and not
      \c callback

    @par Webhook Deletion Callback
    The deletion callback takes a hash with \c url and \c ctx keys (as returned by the create callback).  If it
    raises an exception, it can be called again with the same webhook later (see
    @ref DataProvider::WebhookTriggerState::deleteWebhook()), so it should raise none for a webhook that is deleted
    already.  The codes \c SERVICE-WEBHOOK-ERROR and \c SERVICE-REMOVE-RESOURCE-ERROR say that the webhook or its
    resource is wrong: a webhook with such an error at a later call is given up.
*/
public class DataProviderWebhook {
    # these are process-wide and are used by the code of every interface that creates a webhook, so they must not
    # be writable outside this class: registerWebhookApis() sets them once
    private:internal {
        #! Webhook creation callback
        static *code webhookCreate;

        #! Webhook deletion callback
        static *code webhookDelete;
    }

    #! Register webhook creation and deletion APIs
    /** Called by the runtime to provide webhook infrastructure

        @param create a callback for creating webhooks; takes a hash with webhook config,
               returns a hash with \c url and \c ctx keys
        @param destroy a callback for deleting webhooks; takes the hash returned by \a create

        @throw WEBHOOK-API-ERROR the webhook APIs are already registered
        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or a sandbox governs
        it and a callback records the provenance of a sandbox or runs the code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached(); qore#7745)
    */
    static registerWebhookApis(code create, code destroy) [dom=PROCESS_CONTROL] {
        # process-wide callbacks run on the threads of every interface that creates a webhook (qore#7745)
        # checked and marked as registered: callbacks that trusted sandboxed code created in
        # Qore::SandboxManager::callDetached() are accepted if they hold nothing that a sandbox governs (qore#6948)
        if (!SandboxManager::markProcessWideRegistrationOf("register the webhook APIs", (create, destroy))) {
            throw "DATA-PROVIDER-CALLBACK-ERROR", "code that is restricted or acts for restricted code cannot "
                "register the webhook APIs, nor code that a sandbox governs callbacks that record the provenance of a "
                "sandbox: they would run on the threads of other tenants and of trusted code";
        }
        if (webhookCreate) {
            throw "WEBHOOK-API-ERROR", "Webhook APIs are already registered";
        }
        webhookCreate = create;
        webhookDelete = destroy;
    }

    #! Check if webhook infrastructure is available
    /** @return True if webhook APIs have been registered, False otherwise
    */
    static bool hasWebhookSupport() {
        return exists webhookCreate;
    }

    #! Create a webhook and return the public URL for it
    /** @param config a hash with the following keys:
        - \c method (string): the HTTP method for the webhook (e.g., "POST")
        - \c callback (code): a callback taking the webhook payload to generate events
        - \c auth (*int): optional authentication requirement (0 = none, 1 = required)
        - \c perms (*list&lt;string&gt;): optional list of permissions when auth is required
        - \c signature_headers (*list&lt;string&gt;): the names of the headers that the callback needs to verify a
          signed delivery, such as the signature and the name of the event, for a webhook without authentication; the
          infrastructure decides which headers it hands over and can refuse others
        - \c delivery_queue (*hash&lt;auto&gt;): the parts of the callback, for an infrastructure that can store a
          delivery, answer the service at once, and process the delivery later; see below

        Without \c signature_headers, the callback gets the body of the request, parsed.  With it, the callback gets a
        hash with these keys, as a signature covers the bytes that the service sent:
        - \c hdr (hash): the named headers that the request has, with their names in lower case
        - \c body (data): the body of the request, not parsed; if the request is compressed, the decompressed body

        If the callback raises an exception, the service should not get a success for the delivery; a service can send
        such a delivery again, and all of its events are then raised again, so a callback should raise an exception
        for data that it could not read before it raises the first event.

        The callback should return quickly: the infrastructure can answer the service only after the callback has
        returned, and a service that waits too long for the answer can send the same delivery again.

        An infrastructure that does not know the key ignores it, and the callback gets the parsed body; it must then
        refuse the delivery, because it cannot verify it.

        With \c delivery_queue, an infrastructure that has a queue for deliveries uses the parts of the callback there
        in place of \c callback, which is needed all the same for the others.  It has these keys:
        - \c accept (code): called with the argument of the callback before the service gets its answer; checks the
          delivery, above all its signature, and makes no request.  It returns @ref nothing if the delivery is accepted
          and is then stored, or a string with the reason for the log if it is refused; the reason has no value of the
          delivery
        - \c read (*code): called later with the argument of the callback; reads the data that the delivery does not
          have from the service and returns it.  It can be called again for the same delivery, so it makes only requests
          that can be repeated and raises no event; it must not start a thread or submit a task for another one, as the
          infrastructure could not tell a late event of such a thread from one of another delivery.  It must end within
          60 seconds; see @ref WebhookReadLimit.  No other delivery of the webhook is read until this one is
          read or has failed for good, so a part that can need more time can keep what it has for the next try; it ends
          with a final error if it gets no further.  The code \c WEBHOOK-READ-RETRY asks for another
          try; every other exception is final, and so is a call that returns @ref nothing; see
          @ref WebhookDelivery::throwReadError() "WebhookDelivery::throwReadError()"
        - \c process (code): called later with the argument of the callback and, if there is \c read, with what it
          returned as the second argument; raises the events.  The deliveries of a webhook are processed one after the
          other in the order in which they came; an exception is final.  It does not check the delivery again, also not
          if the trigger was stopped and started again since \c accept
        - \c id_header (*string): the name of the header with the ID of the delivery; one with an ID that was accepted
          already is not processed again
        - \c id_path (*list&lt;string&gt;): the keys that lead to this ID in the parsed body, in place of
          \c id_header
        - \c id_retention_secs (*int): how long such an ID is known

        The cancellation of the thread (\c THREAD-CANCELLED, \c PROGRAM-INTERRUPTED) and a used up limit of a sandbox
        (\c SANDBOX-TIMEOUT, \c SANDBOX-MEMORY-LIMIT) leave each of them unchanged: such an error says nothing about the
        delivery or the service.  The
        infrastructure can leave the login of the request out of the argument of \c read and \c process.

        @par Example:
        @code{.py}
hash<auto> info = DataProviderWebhook::createWebhook({
    "method": "POST",
    "callback": \handleDelivery(),
    "signature_headers": ("x-hub-signature-256", "x-github-event"),
});
        @endcode

        @return a hash with:
        - \c url (string): the public URL for the webhook; the infrastructure must give each webhook an address with a
          random part that cannot be guessed, as the address is the only protection of a webhook whose service does not
          sign its deliveries
        - \c ctx (auto): context object needed for webhook deletion
        - \c delivery_queue (*bool): @ref True if the infrastructure uses the parts in \c delivery_queue and not
          \c callback

        @throw WEBHOOK-API-ERROR if webhook infrastructure is not available

        @since
        - %DataProvider 3.67 \c signature_headers
        - %DataProvider 3.72 \c delivery_queue
    */
    static hash<auto> createWebhook(hash<auto> config) {
        if (!webhookCreate) {
            throw "WEBHOOK-API-ERROR", "Cannot create a webhook; no webhook infrastructure is available";
        }
        return DataProviderWebhook::webhookCreate(config);
    }

    #! Returns the form of a webhook URL for the log: its origin alone (qore#9192)
    /** The public URL of a webhook is a bearer value: anyone who knows it can send events, and the infrastructure
        can put a secret in any part of it, its path, its query or its user information; the log gets the scheme,
        the host and the port, and \c "/<masked>" for the rest

        @par Example:
        @code{.py}
# "https://hooks.example.invalid/<masked>"
string str = DataProviderWebhook::getMaskedUrl("https://hooks.example.invalid/wh/7f3a9c?token=x");
        @endcode

        @param url the URL of a webhook

        @return the URL for the log; \c "<no URL>" without one, and a message giving its size for a string that is
        not a URL with a scheme

        @since DataProvider 3.15
    */
    static string getMaskedUrl(*string url) {
        if (!url.val()) {
            return "<no URL>";
        }
        # mask any password with get_masked_url() first so passwords containing whitespace, "#", or "@" cannot
        # split the origin regex and leak a prefix (qore#8885)
        string masked = get_masked_url(url);
        *string origin;
        try {
            origin = (masked =~ x/^([a-z][a-z0-9+.-]*:\/\/[^\/?#\s]*)/i)[0];
        } catch () {
            # a URL that cannot be matched, as with an invalid encoding, is not given
        }
        if (!origin) {
            return sprintf("<masked: URL of %d bytes>", url.size());
        }
        # anything after the origin is masked whole, and the user information of the origin is masked
        bool rest = masked.size() > origin.size();
        origin =~ s/^([^:]+:\/\/)[^\/?#\s]*@/$1<masked>@/;
        return rest ? origin + "/<masked>" : origin;
    }

    #! Delete a webhook
    /** @param info the hash returned by createWebhook() containing \c url and \c ctx keys

        @throw WEBHOOK-API-ERROR if webhook infrastructure is not available
    */
    static deleteWebhook(hash<auto> info) {
        if (!webhookDelete) {
            throw "WEBHOOK-API-ERROR", "Cannot delete a webhook; no webhook infrastructure is available";
        }
        DataProviderWebhook::webhookDelete(info);
    }
}

#! Describes a webhook signature to verify
/** @see @ref DataProvider::WebhookSignature "WebhookSignature"

    @since %DataProvider 3.8
*/
public hashdecl WebhookSignatureInfo {
    #! The shared secret the sender signed with
    string secret;

    #! The exact bytes that were signed
    /** This must be the payload as it arrived.  A body that has been parsed and re-serialized is not the
        same sequence of bytes -- key order, whitespace and number formatting all differ -- so a signature
        computed over it will not match, and a verifier that quietly accepted the mismatch would be no
        verifier at all.
    */
    data payload;

    #! The signatures to accept, any one of which is sufficient
    /** More than one is normal while a secret is being rotated: the sender signs with both the old and the
        new secret until every receiver has been updated.
    */
    softlist<string> signatures;

    #! The digest algorithm
    string algorithm = "sha256";

    #! How the signatures are encoded: \c "hex" or \c "base64"
    string encoding = "hex";

    #! The time the payload was signed, if the scheme carries one
    *date timestamp;

    #! How old a signed payload may be
    /** Ignored when @ref timestamp is not set.  Without this check a signature stays valid forever, so an
        attacker who captures one delivery can replay it indefinitely.
    */
    *date tolerance;
}

#! Verifies signatures on incoming webhook payloads
/** A webhook endpoint is a URL anyone on the internet can post to.  Without a signature check it will
    accept whatever it is sent, which for a payments or messaging integration means accepting forged
    events — a fabricated "payment succeeded" is enough to ship goods that were never paid for.

    Most services sign the same way, differing only in how the signature is presented, so the parts worth
    sharing are gathered here: computing the digest, comparing it without leaking timing, and rejecting a
    payload old enough to be a replay.  What each service puts in its header is parsed by its own provider.

    @par Example:
    @code{.py}
if (!WebhookSignature::verify(<WebhookSignatureInfo>{
    "secret": webhook_secret,
    "payload": sprintf("%s.%s", timestamp, raw_body),
    "signatures": signatures,
    "timestamp": signed_at,
    "tolerance": 5m,
})) {
    log(LoggerLevel::ERROR, "rejecting webhook delivery: signature verification failed");
    return;
}
    @endcode

    @since %DataProvider 3.8
*/
public class WebhookSignature {
    #! Verifies a signature
    /** @param info the signature to verify

        @return @ref True if one of the given signatures matches and the payload is not too old

        @throw WEBHOOK-SIGNATURE-ERROR the encoding is not supported
    */
    static bool verify(hash<WebhookSignatureInfo> info) {
        if (!info.secret.val() || !info.signatures) {
            return False;
        }
        if (exists info.timestamp && exists info.tolerance) {
            # a signature with no freshness check stays valid forever, so a captured delivery can be
            # replayed; the comparison is absolute in both directions, because a timestamp far in the
            # future is no more trustworthy than one far in the past
            date now = now_us();
            date age = now - info.timestamp;
            if (age < 0s) {
                age = -age;
            }
            if (age > info.tolerance) {
                return False;
            }
        }
        string expected = WebhookSignature::sign(info.secret, info.payload, info.algorithm, info.encoding);
        foreach string sig in (info.signatures) {
            if (WebhookSignature::secureCompare(expected, sig)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the signature for a payload
    /** @param secret the shared secret
        @param payload the exact bytes to sign
        @param algorithm the digest algorithm
        @param encoding how to encode the digest: \c "hex" or \c "base64"

        @return the encoded signature

        @throw WEBHOOK-SIGNATURE-ERROR the encoding is not supported
    */
    static string sign(string secret, data payload, string algorithm = "sha256", string encoding = "hex") {
        binary digest = hmac(algorithm, payload, secret);
        switch (encoding) {
            case "hex":
                return digest.toHex().lwr();
            case "base64":
                return make_base64_string(digest);
        }
        throw "WEBHOOK-SIGNATURE-ERROR", sprintf("signature encoding %y is not supported; supported "
            "encodings: \"hex\", \"base64\"", encoding);
    }

    #! Compares two signatures without leaking where they first differ
    /** @param a the first value
        @param b the second value

        @return @ref True if the values are equal

        @note Comparing signatures with \c "==" returns as soon as two bytes differ, so how long the
        comparison takes reveals how much of a guess was correct, and an attacker can rebuild a valid
        signature one byte at a time.  Every byte is compared here regardless of the result.
    */
    static bool secureCompare(string a, string b) {
        binary ba = a.toBinary();
        binary bb = b.toBinary();
        # the lengths themselves are not secret, but returning early on a length mismatch would still be a
        # separate timing signal, so a mismatch is folded into the accumulator instead
        int diff = ba.size() ^ bb.size();
        int len = ba.size() < bb.size() ? ba.size() : bb.size();
        for (int i = 0; i < len; ++i) {
            diff |= ba[i] ^ bb[i];
        }
        return diff == 0;
    }

    #! Parses a key/value signature header
    /** Several services present a signature as a list of \c "key=value" pairs, where one key carries the
        time the payload was signed and another carries the signature itself, repeated when more than one
        secret is currently valid (\c "t=1614556800,v1=5257a8...,v1=a1b2c3...").

        The separator differs between services — Stripe uses a comma, Paddle a semicolon
        (\c "ts=1614556800;h1=5257a8...") — so it is a parameter rather than an assumption.

        @param header the header value
        @param separator the character separating one pair from the next

        @return the values for each key, in the order they appeared

        @par Example:
        @code{.py}
hash<string, list<string>> parts = WebhookSignature::parseKeyValueHeader(hdr);
*string timestamp = parts.t[0];
    @endcode
    */
    static hash<string, list<string>> parseKeyValueHeader(string header, string separator = ",") {
        hash<string, list<string>> rv = {};
        foreach string part in (header.split(separator)) {
            part = trim(part);
            int pos = part.find("=");
            if (pos <= 0) {
                continue;
            }
            rv{part.substr(0, pos)} += part.substr(pos + 1);
        }
        return rv;
    }
}

#! The state of a trigger that has a webhook at a service
/** A trigger can be stopped, and started again, by another thread or by the processing of a delivery while its start
    still waits for the answer of the service.  This class makes each change of the state in one step, so that each
    webhook is deleted by exactly one of them.

    An object can also be deleted during its start; its members and methods cannot be used then.  A trigger that must
    not leave a webhook behind in this case keeps this object, and what registers and deletes the webhook at the
    service, in local variables, and calls stopWebhook() with \a last in its destructor.

    @par Example:
    @code{.py}
observersReady() {
    *int start = state.start();
    if (!exists start) {
        # started already
        return;
    }
    # these are still there if the trigger is deleted meanwhile
    string name = self.className();
    *LoggerInterface webhook_logger = getLogger();
    # the service can repeat them in its error
    list<auto> credentials = WebhookDelivery::getClientCredentials(rest);
    hash<auto> info;
    try {
        # the callback drops a delivery if isCurrent(start) is False: it came for an earlier webhook, or too late
        info = DataProviderWebhook::createWebhook({
            "method": "POST",
            "callback": auto sub (auto payload) { handleDelivery(payload, start); },
        });
    } catch (hash<ExceptionInfo> ex) {
        state.fail(start);
        rethrow;
    }
    if (!state.setWebhook(start, info)) {
        # stopped meanwhile
        state.deleteWebhook(info, webhook_logger, name);
        return;
    }
    string id;
    try {
        id = register(info.url);
    } catch (hash<ExceptionInfo> ex) {
        WebhookDelivery::rethrowRegistrationError(ex, credentials + info.url, state.fail(start), True, state);
    }
    if (!state.setRegistration(start, id)) {
        # stopped meanwhile: the stop could not know the ID; a cancelled thread leaves it to the next stop
        state.unregisterWebhook(\unregister(), id, webhook_logger, name);
    }
}

# also called by the destructor, with True
private stopTrigger(bool last = False) {
    # everything that is needed later is read first: another thread can delete the trigger at any time, and only the
    # caller of stop() can delete the webhooks then
    WebhookTriggerState stopping = state;
    auto client = rest;
    string name = self.className();
    # deletes the webhook at the service and then, whatever the service does, the one of the infrastructure; what cannot
    # be deleted is left to the next stop
    stopping.stopWebhook(sub (string id) { OrderWebhooks::unregister(client, id); }, last, getLogger(), name);
}
    @endcode

    @since %DataProvider 3.71
*/
public class WebhookTriggerState {
    private:internal {
        #! The characters of a host name
        const HostCharacters = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-.";

        #! The characters of the ID of a webhook that a text can have as it is
        const IdCharacters = HostCharacters + "_~=+";

        #! The number of the last start or stop
        int number = 0;

        #! True from a start until the trigger is stopped or the start fails
        bool started = False;

        #! True if the trigger cannot be started again
        bool ended = False;

        #! The webhook of the infrastructure
        *hash<auto> webhook_info;

        #! What finds the webhook at the service, such as its ID
        *string registration;

        #! The webhooks of the infrastructure that a stop could not delete
        list<hash<auto>> left = ();

        #! What finds the webhooks at the service that could not be deleted there, as the thread was cancelled
        list<string> left_registrations = ();
    }

    #! Starts the trigger
    /** @return the number of the start, or @ref nothing if the trigger is started already, also if that start has not
        ended yet, or if it was stopped for the last time
    */
    synchronized *int start() {
        if (started || ended) {
            return;
        }
        started = True;
        return ++number;
    }

    #! Keeps the webhook of the infrastructure that a start made, so that a stop deletes it
    /** @param start the number of the start
        @param info the webhook

        @return @ref False if the trigger was stopped since the start; the caller must delete the webhook then
    */
    synchronized bool setWebhook(int start, hash<auto> info) {
        if (!isCurrent(start)) {
            return False;
        }
        webhook_info = info;
        return True;
    }

    #! Keeps what finds the webhook at the service, so that a stop deletes it there
    /** @param start the number of the start
        @param registration the ID of the webhook, or another value that finds it

        @return @ref False if the trigger was stopped since the start; the caller must delete the webhook at the service
        then
    */
    synchronized bool setRegistration(int start, string registration) {
        if (!isCurrent(start)) {
            return False;
        }
        self.registration = registration;
        return True;
    }

    #! Ends a start that failed
    /** A start has succeeded when setRegistration() returned @ref True; it cannot fail afterwards, and this method does
        nothing then.

        @param start the number of the start

        @return the webhook of the infrastructure, which the caller must delete, or @ref nothing if there is none or if
        a stop deletes it
    */
    synchronized *hash<auto> fail(int start) {
        if (!isCurrent(start) || exists registration) {
            return;
        }
        started = False;
        ++number;
        return remove webhook_info;
    }

    #! Stops the trigger
    /** @param last @ref True in a destructor: the trigger cannot be started again

        @return what the caller must delete: \c registration, the webhook at the service, and \c webhook_info, the one
        of the infrastructure, each only if there is one; nothing else has them any more, so nothing that can fail, such
        as reading a member of the trigger, which another thread can delete, may come before the caller deletes them,
        and an error of the service must not keep the one of the infrastructure
    */
    synchronized hash<auto> stop(bool last = False) {
        started = False;
        if (last) {
            ended = True;
        }
        ++number;
        hash<auto> rv = {};
        if (exists registration) {
            rv.registration = remove registration;
        }
        if (webhook_info) {
            rv.webhook_info = remove webhook_info;
        }
        return rv;
    }

    #! Returns @ref True if the trigger was not stopped since the given start
    synchronized bool isCurrent(int start) {
        return started && number == start;
    }

    #! Deletes a webhook of the infrastructure that nothing else has any more
    /** If the webhook cannot be deleted, for example as the thread was cancelled, this object keeps it, and the next
        call, normally by the next stop or by the destructor of the trigger, tries it again.  Nothing tries it again
        after the end of the trigger: the exception is the only sign of the webhook then, and its description has the
        number of the webhooks that are left in the infrastructure.

        If the infrastructure says at such a second try that the webhook or its resource is wrong (the codes
        \c SERVICE-WEBHOOK-ERROR and \c SERVICE-REMOVE-RESOURCE-ERROR), the webhook is given up, as this stays the
        same.

        @param info the webhook, if there is one; those that are left from earlier calls are deleted in any case
        @param logger gets a line for each webhook that is given up
        @param name the name of the trigger for this line

        @throw ex.err the first error, with the description from getDeletionError(), without the address of the webhook
        and without an argument, which could have it; the other webhooks are deleted all the same, and the description
        has the number of the webhooks that could not be deleted if there are several
        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT the calling code was
        stopped; the webhooks that are not deleted yet are kept for the next call.  After the end of the trigger, this
        error goes before any other one, and its description is a fixed text, with the number of the webhooks that are
        left if there are any

        @since %DataProvider 3.71
    */
    deleteWebhook(*hash<auto> info, *LoggerInterface logger, *string name) {
        int count = countLeft();
        # a loop raises the cancellation of the thread before its first round: this one comes before the loop, and in
        # the loop a webhook is taken only when it is deleted
        *hash<ExceptionInfo> error = info ? deleteOrKeepWebhook(info) : NOTHING;
        # of the webhook that the error is for
        *string url = info.url;
        int failed = error ? 1 : 0;
        try {
            while (count-- > 0) {
                *hash<auto> webhook = takeLeft();
                if (!webhook) {
                    break;
                }
                if (*hash<ExceptionInfo> ex = tryDeletion(webhook, True)) {
                    if (WebhookTriggerState::isInfrastructureError(ex)) {
                        try {
                            if (logger) {
                                logger.warn("%s: a webhook that could not be deleted before is given up: %s",
                                    name ?? "webhook", log_get_masked_exception_code(ex));
                            }
                        } catch () {
                            # nothing would tell of it
                            keepLeft(webhook);
                            rethrow;
                        }
                        continue;
                    }
                    ++failed;
                    if (!error || (hasEnded() && !WebhookDelivery::isStop(error) && WebhookDelivery::isStop(ex))) {
                        error = ex;
                        url = webhook.url;
                    }
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # nothing else tells of the webhooks that are left after the end of the trigger
            if (!hasEnded()) {
                rethrow;
            }
            if (!error || (!WebhookDelivery::isStop(error) && WebhookDelivery::isStop(ex))) {
                error = ex;
            }
        }
        if (!error) {
            return;
        }
        *string text;
        if (!hasEnded() || !WebhookDelivery::isStop(error)) {
            try {
                text = WebhookDelivery::getMaskedText(WebhookTriggerState::getDeletionError(error), (url,));
            } catch (hash<ExceptionInfo> ex) {
                if (!hasEnded() || !WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
                error = ex;
            }
        }
        string left_text = hasEnded() ? getLeftWebhooksText(name) : "";
        if (!exists text) {
            # the code was stopped after the end of the trigger: nothing here can hide a value in a text, so the text is
            # a fixed one
            throw error.err, "the calling code was stopped" + (left_text.val()
                ? " before all webhooks were deleted" + left_text
                : ""), error.arg;
        }
        throw error.err, text + (failed > 1 ? sprintf("; %d webhooks could not be deleted", failed) : "") + left_text,
            WebhookDelivery::isStop(error) ? error.arg : NOTHING;
    }

    #! Deletes one webhook of the infrastructure that nothing else has any more
    /** This is for the end of a start that failed: unlike deleteWebhook(), it does not touch the webhooks that are left
        from earlier calls, as the error of one of them could have its address.

        @param info the webhook

        @return @ref nothing if the webhook was deleted, otherwise the exception as the infrastructure raised it; this
        object keeps the webhook then as deleteWebhook() does; the description can have the address of the webhook and
        the names of others: see getDeletionError()

        @since %DataProvider 3.71
    */
    *hash<ExceptionInfo> deleteOrKeepWebhook(hash<auto> info) {
        return tryDeletion(info, False);
    }

    #! Returns the description of an error of the infrastructure for a log or for another error
    /** @param ex the exception of the deletion of a webhook

        @return the description of the exception, or a text of its own for the codes \c SERVICE-WEBHOOK-ERROR and
        \c SERVICE-REMOVE-RESOURCE-ERROR, whose description can have the names of all webhooks of a service and so parts
        of their addresses; any other description can have the address of the webhook: see
        WebhookDelivery::getMaskedText()

        @since %DataProvider 3.71
    */
    static string getDeletionError(hash<ExceptionInfo> ex) {
        return WebhookTriggerState::isInfrastructureError(ex)
            ? "the infrastructure could not delete the webhook"
            : ex.desc;
    }

    #! Returns @ref True if the infrastructure says that a webhook or its resource is wrong
    private:internal static bool isInfrastructureError(hash<ExceptionInfo> ex) {
        return ex.err == "SERVICE-WEBHOOK-ERROR" || ex.err == "SERVICE-REMOVE-RESOURCE-ERROR";
    }

    #! Deletes one webhook of the infrastructure
    /** @param info the webhook
        @param again @ref True if this is not the first try: the webhook is not kept if the error stays the same
    */
    private:internal *hash<ExceptionInfo> tryDeletion(hash<auto> info, bool again) {
        try {
            DataProviderWebhook::deleteWebhook(info);
        } catch (hash<ExceptionInfo> ex) {
            if (!again || !WebhookTriggerState::isInfrastructureError(ex)) {
                keepLeft(info);
            }
            return ex;
        }
    }

    #! Deletes a webhook at the service that nothing else has any more
    /** This is for a webhook whose registration ended after the trigger was stopped, and for the stop itself.  An error
        of the service is only logged.  If the calling code was stopped (see @ref WebhookDelivery::isStop()), this
        object keeps \a id, and the next stop with stopWebhook(), also the one of the destructor, deletes the webhook at
        the service.  A destructor runs with the cancellation of its thread deferred, and when a limit of a sandbox was
        reached before, it has a limited time (see @ref sandbox_limit_cleanup).

        @param unregister called with \a id to delete the webhook at the service
        @param id what finds the webhook at the service
        @param logger gets a line if \a unregister raises an exception; without it, nothing tells of the webhook that
        may be left at the service; \a id is in the line, and of a URL only its origin
        @param name the name of the trigger for this line

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT the calling code was
        stopped; if the trigger has ended, so that nothing deletes the webhook later, the description says that it may
        be left at the service, with \a name and \a id, and of a URL only its origin

        @since %DataProvider 3.71
    */
    unregisterWebhook(code unregister, string id, *LoggerInterface logger, *string name) {
        try {
            unregister(id);
        } catch (hash<ExceptionInfo> ex) {
            bool stopped = WebhookDelivery::isStop(ex);
            if (stopped && keepRegistration(id)) {
                rethrow;
            }
            string shown = WebhookTriggerState::getShownRegistration(id);
            if (stopped) {
                # nothing else tells of the webhook: a line of the log would raise the same exception
                throw ex.err, ex.desc + "; " + WebhookTriggerState::getLeftText(name ?? "webhook", shown), ex.arg;
            }
            if (logger) {
                string text = log_get_masked_exception_string(ex);
                # the error can have the address in another form as well
                logger.error("%s: the webhook %s may be left at the service: %s", name ?? "webhook", shown,
                    shown == id ? text : WebhookDelivery::getMaskedText(text, (id,)));
            }
        }
    }

    #! Returns what a text can have of what finds a webhook at the service
    /** The address of a webhook lets anybody send events, so only its origin is given.  This also works when the
        calling code was stopped: a regular expression, as DataProviderWebhook::getMaskedUrl() has, is then refused as
        a request is.

        @param id the ID of the webhook, or its address if the service has no other name for it

        @return the ID as it is, or a text that shows no more than the origin of an address

        @since %DataProvider 3.74
    */
    static string getShownRegistration(string id) {
        # an ID, and not an address or a part of one
        if (trim(id, IdCharacters) == "") {
            return id;
        }
        string scheme = id.substr(0, 8).lwr();
        int start = scheme == "https://" ? 8 : scheme.substr(0, 7) == "http://" ? 7 : 0;
        int end = start ? id.find("/", start) : -1;
        # an address that is not a plain one of HTTP, that has no path, or that can have a login is not given at all
        if (end == -1 || id.find("@") != -1 || id.lwr().find("%40") != -1
            || !WebhookTriggerState::isPlainHost(id.substr(start, end - start))) {
            return "<masked: " + (start ? "URL" : "text") + " of " + id.size() + " bytes>";
        }
        return id.substr(0, end) + "/<masked>";
    }

    #! Returns @ref True if a text is a host name or an address, with or without a port, and nothing else
    /** No regular expression and no loop is used: see getShownRegistration()
    */
    private:internal static bool isPlainHost(string host) {
        int end = host.substr(0, 1) == "[" ? host.find("]") + 1 : host.find(":");
        if (end == -1) {
            end = host.size();
        }
        string name = host.substr(0, end);
        string port = host.substr(end);
        # trim() leaves nothing of a text that has only the given characters
        if (name.substr(0, 1) == "[") {
            name = name.substr(1, name.size() - 2);
            if (name == "" || trim(name, "0123456789abcdefABCDEF:.") != "") {
                return False;
            }
        } else if (name == "" || trim(name, HostCharacters) != "") {
            return False;
        }
        return port == "" || (port.substr(0, 1) == ":" && port.size() <= 6 && trim(port.substr(1), "0123456789") == "");
    }

    #! Keeps a webhook at the service for the next stop
    /** @return @ref False if there is no other stop, as the trigger has ended
    */
    private:internal synchronized bool keepRegistration(string id) {
        if (ended) {
            return False;
        }
        push left_registrations, id;
        return True;
    }

    #! Returns the number of the webhooks at the service that are left to delete
    private:internal synchronized int countRegistrations() {
        return left_registrations.size();
    }

    #! Returns the first webhook at the service that is left, which no other thread deletes then
    private:internal synchronized *string takeRegistration() {
        return shift left_registrations;
    }

    #! Returns what an error says of the webhooks at the service that are left when the trigger has ended
    /** They are not left for another try then.  No loop is used, as it ends in code that was stopped.

        @param name the name of the trigger
        @param max the largest number of webhooks to name
    */
    private:internal synchronized string takeLeftRegistrationText(string name, int max = 10) {
        if (!left_registrations) {
            return "";
        }
        if (!max) {
            int count = left_registrations.size();
            left_registrations = ();
            return "; and " + count + " more";
        }
        string shown = WebhookTriggerState::getShownRegistration(shift left_registrations);
        return "; " + WebhookTriggerState::getLeftText(name, shown) + takeLeftRegistrationText(name, max - 1);
    }

    #! Returns the text that a webhook may be left at the service
    private:internal static string getLeftText(string name, string shown) {
        return name + ": the webhook " + shown + " may be left at the service: delete it in its settings if it is "
            "there";
    }

    #! Returns @ref True if the trigger cannot be started again, so that no other stop follows
    private:internal synchronized bool hasEnded() {
        return ended;
    }

    #! Returns what an error says of the webhooks of the infrastructure that are left when the trigger has ended
    private:internal string getLeftWebhooksText(*string name) {
        int count = countLeft();
        return count
            ? "; " + (name ?? "webhook") + ": the trigger has ended, and " + count + " of its webhooks "
                + (count == 1 ? "is" : "are") + " left in the infrastructure"
            : "";
    }

    #! Returns the number of the webhooks that are left to delete
    private:internal synchronized int countLeft() {
        return left.size();
    }

    #! Returns the first webhook that is left, which no other thread deletes then
    private:internal synchronized *hash<auto> takeLeft() {
        return shift left;
    }

    #! Keeps a webhook that could not be deleted
    private:internal synchronized keepLeft(hash<auto> info) {
        push left, info;
    }

    #! Starts a trigger: makes its webhook in the infrastructure and registers it with the service
    /** This does all the steps of the example above in their order, so that nothing is left behind if the trigger is
        stopped or deleted meanwhile, or if a step fails.  It does nothing if the trigger is started already.

        The caller must have this object in a local variable, as the members of a trigger that is deleted meanwhile are
        gone.  For the same reason, \a register and \a unregister must not use the trigger.

        @par Example:
        @code{.py}
observersReady() {
    WebhookTriggerState started = state;
    OrderWebhooks webhooks(rest);
    string secret = WebhookDelivery::makeSecret();
    started.startWebhook({
        "method": "POST",
        "signature_headers": ("x-order-signature",),
    }, sub (auto request) { handleDelivery(request, secret); }, WebhookDelivery::getClientCredentials(rest) + secret,
        string sub (string url) { return webhooks.register(url, secret); }, \webhooks.unregister());
}
        @endcode

        @param config the configuration for
        @ref DataProvider::DataProviderWebhook::createWebhook() "DataProviderWebhook::createWebhook()" without the
        callback; if it has \c delivery_queue, a delivery that comes too late is refused before \c accept there
        @param callback called with the argument of the callback of the webhook for each delivery that comes before the
        trigger is stopped
        @param hidden the values that the error of a registration must not have, such as the credentials of the client
        and the secret; the address of the webhook is added to them
        @param register called with the address of the webhook to register it; returns what finds it at the service,
        such as its ID; nothing after the answer of the service may raise an exception, also not in a cancelled thread,
        or the ID is lost: see WebhookDelivery::logRegistration()
        @param unregister called with this value to delete the webhook at the service if the trigger was stopped
        meanwhile; see unregisterWebhook()
        @param logger gets a line for each delivery that comes too late, and if \a unregister raises an exception
        @param name the name of the trigger for these lines

        @return what \a register returned, or @ref nothing if the trigger was started already or stopped meanwhile

        @throw WEBHOOK-REGISTRATION-ERROR or the code of the error of \a register; see
        @ref WebhookDelivery::rethrowRegistrationError(); it is also raised if the trigger was stopped meanwhile, as
        nothing else tells the user that a webhook may be left at the service
        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT the calling code was
        stopped; see unregisterWebhook() if this was after the registration

        @since %DataProvider 3.71
    */
    *string startWebhook(hash<auto> config, code callback, list<auto> hidden, code register, code unregister,
            *LoggerInterface logger, *string name) {
        *int start_number = start();
        if (!exists start_number) {
            return;
        }
        # the infrastructure can call the webhook after the trigger was deleted, and this object is still there then
        WebhookTriggerState state = self;
        if (*code accept = config.delivery_queue.accept) {
            config.delivery_queue = config.delivery_queue + {
                "accept": *string sub (auto request) {
                    return state.isCurrent(start_number)
                        ? accept(request)
                        : "the trigger was stopped, or its start failed";
                },
            };
        }
        hash<auto> info;
        try {
            info = DataProviderWebhook::createWebhook(config + {
                "callback": auto sub (auto request) {
                    if (!state.isCurrent(start_number)) {
                        if (logger) {
                            logger.info("%s: dropping a delivery: the trigger was stopped, or its start failed",
                                name ?? "webhook");
                        }
                        return;
                    }
                    return callback(request);
                },
            });
        } catch (hash<ExceptionInfo> ex) {
            fail(start_number);
            rethrow;
        }
        # a delivery can come before the answer to the registration
        if (!setWebhook(start_number, info)) {
            deleteWebhook(info, logger, name);
            return;
        }
        string id;
        try {
            id = register(info.url);
        } catch (hash<ExceptionInfo> ex) {
            WebhookDelivery::rethrowRegistrationError(ex, hidden + info.url, fail(start_number), True, self);
        }
        if (!setRegistration(start_number, id)) {
            # the stop did not know of it
            unregisterWebhook(unregister, id, logger, name);
            return;
        }
        return id;
    }

    #! Stops a trigger: deletes its webhook at the service and then the one of the infrastructure
    /** The caller must have this object and all that \a unregister needs in local variables before this call, as
        another thread can delete the trigger at any time.  Nothing that can fail may come before this call, or the
        webhook of the infrastructure is not deleted: an object that needs the REST client, for example, which can be
        deleted already, is made in \a unregister.  If the webhook of the infrastructure cannot be deleted, the next
        stop tries it again; see deleteWebhook().

        @par Example:
        @code{.py}
private stopEventsIntern(bool last = False) {
    WebhookTriggerState stopping = state;
    auto client = rest;
    string name = self.className();
    stopping.stopWebhook(sub (string id) { new OrderWebhooks(client).unregister(id); }, last, getLogger(), name);
}
        @endcode

        @param unregister called with what \a register returned to delete the webhook at the service, if there is one,
        and for each one that an earlier stop could not delete, as its thread was cancelled, for example; it can
        therefore be called twice for a webhook, the second time also if the webhook is gone already.  Whatever it does,
        the webhook of the infrastructure is deleted; an exception that it raises is only logged, as the stop of a
        trigger must not fail because of the service; only an exception that stops the calling code is raised; see
        unregisterWebhook()
        @param last @ref True in a destructor: the trigger cannot be started again
        @param logger gets a line if \a unregister raises an exception; without it, nothing tells of the webhook that
        may be left at the service; what \a register returned is in the line, and of a URL only its origin; it also gets
        a line for a webhook of the infrastructure that is given up; see deleteWebhook()
        @param name the name of the trigger for these lines

        @throw ex.err the error of the infrastructure, if it cannot delete the webhook
        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT the calling code was stopped
        before the webhook was deleted at the service; the next stop or the end of the trigger tries it again; if
        \a last is @ref True, the description names each webhook that may be left at the service, as in
        unregisterWebhook(), up to ten of those that earlier stops left

        @since %DataProvider 3.71
    */
    stopWebhook(code unregister, bool last = False, *LoggerInterface logger, *string name) {
        hash<auto> stopped = {};
        on_exit deleteWebhook(stopped.webhook_info, logger, name);
        stopped = stop(last);
        int count = countRegistrations();
        try {
            if (exists stopped.registration) {
                unregisterWebhook(unregister, stopped.registration, logger, name);
            }
            while (count-- > 0) {
                *string id = takeRegistration();
                if (!exists id) {
                    break;
                }
                unregisterWebhook(unregister, id, logger, name);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (!last) {
                rethrow;
            }
            # nothing deletes the others later, either
            throw ex.err, ex.desc + takeLeftRegistrationText(name ?? "webhook"), ex.arg;
        }
    }
}

#! The time that a trigger has to read the data of a delivery
/** This is for the \c read part of the \c delivery_queue of a webhook; see
    @ref DataProvider::DataProviderWebhook::createWebhook() "DataProviderWebhook::createWebhook()".

    @par Example:
    @code{.py}
WebhookReadLimit limit();
hash<auto> response = rest.restDoRequestWithOptions("GET", path, NOTHING, NOTHING, limit.getRequestOptions());
    @endcode

    @since %DataProvider 3.72
*/
public class WebhookReadLimit {
    public {
        #! The time for all requests of a delivery together
        const DefaultLimit = 60s;

        #! The largest body of an answer in bytes
        const MaxBodySize = 64 * 1024 * 1024;
    }

    private:internal {
        #! The end of the time as a value of the monotonic clock in microseconds
        int end;
    }

    #! Starts the time
    constructor(timeout limit = DefaultLimit) {
        end = clock_get_monotonic_us() + limit * 1000;
    }

    #! Returns the milliseconds that are left for the next request
    /** @return the time, which is greater than 0

        @throw WEBHOOK-READ-RETRY no time is left
    */
    int getRemaining() {
        int rv = (end - clock_get_monotonic_us()) / 1000;
        if (rv <= 0) {
            throw "WEBHOOK-READ-RETRY", "the time to read the data of the delivery is over";
        }
        return rv;
    }

    #! Returns @ref True if the time is used up, so that no other request can be made
    /** The last tenth of a second counts as used up: a request that ran out of time can end a moment before the limit
    */
    bool isOver() {
        return end - clock_get_monotonic_us() < 100000;
    }

    #! Returns the options for the next request of a client of the RestClientIo module
    /** With a limit for the body, the client makes a request and the redirects that it follows as one operation, whose
        time does not start again with each redirect.  It starts again if the client answers a request for
        authentication, and with each redirect if the request is made on an I/O thread.

        The limit for the body replaces the one of the client: a larger answer is a permanent error.

        @return options for \c RestClientIo::restDoRequestWithOptions(): \c timeout and \c max_response_body_size

        @throw WEBHOOK-READ-RETRY no time is left
    */
    hash<auto> getRequestOptions() {
        return {
            "timeout": getRemaining(),
            "max_response_body_size": MaxBodySize,
        };
    }
}

#! Reads the deliveries of a webhook that is created with \c signature_headers
/** A webhook endpoint gets whatever is sent to its address, so a trigger uses a delivery only after its signature has
    been checked over the bytes that arrived.  This class has the steps that are the same for the services that sign
    the body alone with a shared secret; the caller logs why a delivery is refused.

    @par Example:
    @code{.py}
string refusal;
*hash<auto> payload = WebhookDelivery::getSignedJson(request, webhook_secret, "x-hub-signature-256", \refusal);
if (!payload) {
    log(LoggerLevel::ERROR, "dropping a delivery: %s", refusal);
    return;
}
    @endcode

    @see @ref DataProvider::DataProviderWebhook::createWebhook() "DataProviderWebhook::createWebhook()"

    @since %DataProvider 3.71
*/
public class WebhookDelivery {
    private:internal {
        #! The largest number of characters of the reason that a service gives for an error
        const MaxReasonLength = 300;

        #! The largest number of texts of an answer in the reason
        const MaxReasonTexts = 5;

        #! The largest number of levels of an answer in which a reason is looked for
        const MaxReasonLevels = 4;

        #! The smallest number of bytes of a text that is left out of the reason if the description has it already
        const MinRepeatedSize = 8;

        #! The largest number of bytes of a text of a service that is used
        const MaxTextSize = 4000;

        #! What stands for a text of a service that is not used
        const UnusableText = "<text left out: it is too long, or it can have the address or the secret of the webhook>";

        #! The number of characters of a run of a value, with a digit among them, that a text must not have
        const RunLength = 8;

        #! The smallest number of characters of a value or of a part of it that is taken as a whole if it is shorter
        const MinRunLength = 6;

        #! The number of characters of a run of a value without a digit, which can be words, that a text must not have
        const WordRunLength = 16;

        #! The smallest number of bytes of a credential of a client that is hidden
        const MinCredentialLength = 6;

        #! The largest number of errors in the argument of an error in which the reason of a connection is looked for
        const MaxErrorLevels = 4;

        #! How often a text can be encoded; one that is encoded more often is not used
        const MaxDecodings = 6;
    }

    #! Returns a new secret for a webhook
    /** The secret has 256 random bits as 64 hexadecimal digits: services that filter or decode special characters in
        the secret that they are given leave it as it is.

        @return the new secret
    */
    static string makeSecret() {
        return get_random_bytes(32).toHex();
    }

    #! Returns the ID that a service gave a webhook in its answer to the registration
    /** The service needs the ID to delete the webhook.  One service sends it as a number, another one as text, and the
        same service can change that.

        @par Example:
        @code{.py}
webhook_id = WebhookDelivery::getRegistrationId(rest.restPost("webhooks", body).body);
        @endcode

        @param answer the answer of the service, normally a hash
        @param names the names that the ID can have there; the first one with a value that can be used counts

        @return the ID as text

        @throw WEBHOOK-REGISTRATION-ERROR the answer is not a hash, or it has no ID that is an integer or a text that
        can be a part of a path; the service can have made the webhook in spite of this, so the description says that
        it may be left there

        @since %DataProvider 3.71
    */
    static string getRegistrationId(auto answer, list<string> names = ("id",)) {
        *string id;
        # nothing would delete the webhook without its ID, so a cancelled thread gets its exception later
        defer_thread_cancel(sub () { id = WebhookDelivery::findRegistrationId(answer, names); });
        if (exists id) {
            return id;
        }
        throw "WEBHOOK-REGISTRATION-ERROR", "the answer of the service to the registration has no ID that can be used; "
            "a webhook may be left at the service: delete it in its settings if it is there";
    }

    #! Returns the ID of a new webhook from the answer of the service, if there is one that can be used
    private static *string findRegistrationId(auto answer, list<string> names) {
        if (answer.typeCode() == NT_HASH) {
            foreach string name in (names) {
                # the answer can be a hash with a declared type that does not have the name
                auto id = answer.hasKey(name) ? answer{name} : NOTHING;
                if (id.typeCode() == NT_INT) {
                    return id.toString();
                }
                # a path with "." or ".." as a part is another path
                if (id.typeCode() == NT_STRING && id.val() && id != "." && id != "..") {
                    return id;
                }
            }
        }
    }

    #! Raises the exception of a registration that failed again, without the address and the secret of the webhook
    /** The \c arg value of the exception of a REST client has the body of the request and the answer of the service,
        which can repeat it.  The new exception has only the status of the answer there, and the description has the
        reason that the service gives in \c message, \c error, \c error_description, \c errors, \c title or \c detail
        of its answer, cut to 300 characters.  If the service can have made the webhook all the same, as its answer is
        missing, cannot be used or is an error of the service itself, or the thread was stopped meanwhile, the
        description says that a webhook may be left there.  A trigger should raise this error also if it was stopped
        during the registration, as nothing else tells the user of such a webhook.  The webhook of the
        infrastructure is deleted before the texts of the service are used.

        @par Example:
        @code{.py}
} catch (hash<ExceptionInfo> ex) {
    WebhookDelivery::rethrowRegistrationError(ex, (webhook_info.url, webhook_secret), webhook_info);
}
        @endcode

        @param ex the exception of the request that registers the webhook
        @param values the values that the error must not have, such as the address and the secret of the webhook;
        each one that is a string with text is replaced with \c "<masked>", and so is the path of a URL alone, if it can
        be told from other text.  A text of the service that has a part of such a value elsewhere, such as a shortened
        value or one that is encoded for a URL, for JSON or for HTML, is left out, and so is one that is longer than
        4000 bytes or not valid in its encoding; the error says so.  A part is a run of eight letters and digits with a
        digit among them, or of 16 without one, of the value or, for a URL, of one part of the path, of the query, or
        of the user name and the password before the host.  A part of a URL that has only six or seven letters and
        digits with a digit among them is found as a whole.  What is shorter, or encoded as a whole, such as with
        Base64, is not found.  The host of a URL is not hidden.  Other values that the service must not repeat, such
        as the key of the API, must be given here, too

        @param webhook_info the webhook that was made for the registration, if it must be deleted; if that fails, the
        description says so
        @param requested @ref False if the error was raised before the service was asked to make the webhook, so that
        none can be left there
        @param state the state of the trigger, if it has one: it keeps a webhook that cannot be deleted, and the next
        stop or the end of the trigger tries it again; see @ref WebhookTriggerState::deleteOrKeepWebhook()

        @throw ex.err the exception with the description and with the keys \c status and \c status_code of the
        \c arg value, if they are integers there, and \c status_message, if it is a string
        @throw WEBHOOK-REGISTRATION-ERROR as above, if the code of the exception comes from the service and has one of
        the values

        @since %DataProvider 3.71
    */
    static rethrowRegistrationError(hash<ExceptionInfo> ex, list<auto> values, *hash<auto> webhook_info,
            bool requested = True, *WebhookTriggerState state) {
        # first of all, as nothing in the texts of the service can prevent it then
        *hash<ExceptionInfo> ex0;
        if (webhook_info) {
            if (state) {
                ex0 = state.deleteOrKeepWebhook(webhook_info);
            } else {
                try {
                    DataProviderWebhook::deleteWebhook(webhook_info);
                } catch (hash<ExceptionInfo> ex1) {
                    ex0 = ex1;
                }
            }
        }
        hash<auto> error;
        # a cancelled thread could not make the text, which says what may be left at the service; the texts are short
        defer_thread_cancel(sub () { error = WebhookDelivery::getRegistrationError(ex, values, ex0, requested); });
        throw error.err, error.desc, error.arg;
    }

    #! Returns the code, the description and the argument of the exception of rethrowRegistrationError()
    private static hash<auto> getRegistrationError(hash<ExceptionInfo> ex, list<auto> values,
            *hash<ExceptionInfo> ex0, bool requested) {
        string desc = WebhookDelivery::maskValues(ex.desc, values);
        *string reason = WebhookDelivery::getErrorReason(ex.arg, ex.desc, values);
        if (reason.val()) {
            desc += ": " + reason;
        }
        if (ex0) {
            # the error of the registration is the one to report
            desc += sprintf("; in addition, the webhook could not be deleted: %s: %s",
                WebhookDelivery::maskValues(ex0.err, values),
                WebhookDelivery::maskValues(WebhookTriggerState::getDeletionError(ex0), values));
        }
        if (requested && WebhookDelivery::canBeRegistered(ex)) {
            desc += "; a webhook may be left at the service: delete it in its settings if it is there";
        }
        # the argument can be a hash with a declared type that does not have the keys, and the service can have made it
        hash<auto!> arg = {};
        if (ex.arg.typeCode() == NT_HASH) {
            foreach string key in (("status", "status_code", "status_message")) {
                auto value = ex.arg.hasKey(key) ? ex.arg{key} : NOTHING;
                if (key == "status_message") {
                    if (value.typeCode() == NT_STRING) {
                        arg{key} = WebhookDelivery::maskValues(value, values);
                    }
                } else if (value.typeCode() == NT_INT) {
                    arg{key} = value;
                }
            }
        }
        # the service can also have made the code
        string err = WebhookDelivery::maskValues(ex.err, values);
        return {
            "err": err == ex.err ? err : "WEBHOOK-REGISTRATION-ERROR",
            "desc": desc,
            "arg": arg ? arg : NOTHING,
        };
    }

    #! Returns True if a registration that raised an error can have made a webhook at the service all the same
    private static bool canBeRegistered(hash<ExceptionInfo> ex) {
        if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("status_code") && ex.arg.status_code.typeCode() == NT_INT) {
            int status = ex.arg.status_code;
            # an answer that cannot be used, or an error of the service itself; every other status is a refusal
            return (status >= 200 && status < 300) || status == 408 || status >= 500;
        }
        # there was no connection, so no request
        if (ex.err =~ /^QOREADDRINFO-|-CONNECT-(ERROR|TIMEOUT|REFUSED|UNSUPPORTED)$/
            || WebhookDelivery::isCertificateError(ex)) {
            return False;
        }
        # the answer is missing, or cannot be read, or the thread was stopped while it waited for it
        return WebhookDelivery::isStop(ex)
            || WebhookDelivery::isTemporaryError(ex)
            || ex.err =~ /^(DESERIALIZATION-ERROR|INVALID-ENCODING|.*-TOO-LARGE)$/;
    }

    #! Logs that a webhook was registered at a service
    /** This is for the time between the answer of the service and the return of its ID: an exception there, such as the
        cancellation of the thread, which every line of a log can raise, would lose the ID, and nothing would delete the
        webhook.  This method therefore raises none; a cancelled thread gets its exception at the next point that can
        raise it, when the state of the trigger has the ID.

        @par Example:
        @code{.py}
string id = WebhookDelivery::getRegistrationId(client.restPost("/webhooks", {"url": url, "event": event}).body);
WebhookDelivery::logRegistration(logger, "OrderTrigger", url, id, event);
return id;
        @endcode

        @param logger the logger, if there is one
        @param name the name of the trigger
        @param url the address of the webhook; only its origin is in the line
        @param id the ID of the webhook at the service, if it has one
        @param target what the webhook is for, such as the event

        @since %DataProvider 3.71
    */
    static logRegistration(*LoggerInterface logger, string name, *string url, *string id, auto target) {
        if (!logger) {
            return;
        }
        try {
            logger.info("%s: registered webhook %y%s for %s", name, DataProviderWebhook::getMaskedUrl(url),
                exists id ? sprintf(" (ID: %s)", WebhookTriggerState::getShownRegistration(id)) : "",
                target.typeCode() == NT_STRING ? target : sprintf("%y", target));
        } catch () {
            # a cancellation stays pending, and no other error of a log may lose the webhook
        }
    }

    #! Logs that a service did not delete a webhook
    /** If the service says that it does not have the webhook (HTTP status 404 or 410), there is normally nothing left
        to delete.  As many services also answer so if the login may not see the webhook, for example after its rights
        were changed, this is a warning with the status and both reasons; any other answer is logged as an error.

        @param logger the logger, if there is one
        @param name the name of the trigger
        @param id the ID of the webhook at the service; it must not be its address
        @param ex the exception of the request; one that stops the calling code must be raised again instead: see
        isStop()

        @return @ref True if the service says that it does not have the webhook

        @since %DataProvider 3.74
    */
    static bool logDeletionError(*LoggerInterface logger, string name, string id, hash<ExceptionInfo> ex) {
        *int status = ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("status_code")
            && ex.arg.status_code.typeCode() == NT_INT ? ex.arg.status_code : NOTHING;
        bool gone = status == 404 || status == 410;
        if (!logger) {
            return gone;
        }
        string shown = WebhookTriggerState::getShownRegistration(id);
        if (gone) {
            logger.warn("%s: the service does not have the webhook %s any more, or this login may not see it "
                "(status %d)", name, shown, status);
            return True;
        }
        string text = log_get_masked_exception_string(ex);
        logger.error("%s: error deleting the webhook %s: %s", name, shown,
            shown == id ? text : WebhookDelivery::getMaskedText(text, (id,)));
        return False;
    }

    #! Returns a text in one line without the given values
    /** @param text the text, for example the description of an exception
        @param values the values that it must not have, such as the address of a webhook

        @return the text with \c "<masked>" in place of a value; if it has parts of a value, or a value in another form,
        it is left out as a whole, with a note in its place

        @since %DataProvider 3.71
    */
    static string getMaskedText(string text, list<auto> values) {
        return WebhookDelivery::maskValues(text, values);
    }

    #! Returns the credentials that a REST client sends with its requests, for rethrowRegistrationError()
    /** A service can repeat them in its error.

        @param client the REST client, such as a @ref RestClientIo::RestClientIo "RestClientIo" object

        @return the user name, the password, the token, the secret and the assertion of the OAuth2 client, the refresh
        token, the arguments of a token request whose names are those of a secret, and the values of the default headers
        that have credentials, each also without the name of its method, such as \c "Bearer", and the user name and the
        password in a \c "Basic" value; values of less than six bytes are left out, as they can be parts of any text,
        and so are the parts of a value that is not valid in its encoding

        @since %DataProvider 3.71
    */
    static list<string> getClientCredentials(object client) {
        hash<string, bool> rv = {};
        code add = sub (auto value) {
            if (value.typeCode() == NT_STRING && value.size() >= MinCredentialLength) {
                rv{value} = True;
            }
        };
        # a service that gives the token can be asked for it during the registration
        *hash<auto> options = client.getOAuth2Options();
        map add($1), (options{"username", "password", "token", "oauth2_client_secret", "oauth2_client_assertion",
            "oauth2_refresh_token"}).iterator();
        map add($1.value), options.oauth2_token_args.pairIterator(),
            $1.key =~ /secret|password|passphrase|token|assertion|credential|key/i;
        foreach hash<auto> i in (client.getDefaultHeaders().pairIterator()) {
            if (!Qore::HttpCredentialHeaders{i.key.lwr()}
                && !regex(i.key, Qore::HttpCredentialHeaderPattern, RE_Caseless)) {
                continue;
            }
            foreach auto value in (i.value) {
                add(value);
                try {
                    *list<*string> parts = value.typeCode() == NT_STRING
                        ? (value =~ x/^\s*([^\s]+)\s+([^\s].*?)\s*$/)
                        : NOTHING;
                    if (!parts) {
                        continue;
                    }
                    add(parts[1]);
                    if (parts[0].lwr() == "basic") {
                        *list<*string> login = (parse_base64_string_to_string(parts[1]) =~ x/^([^:]*):(.*)$/s);
                        map add($1), login;
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (WebhookDelivery::isStop(ex)) {
                        rethrow;
                    }
                    # the value is not valid in its encoding, or no login
                }
            }
        }
        return keys rv;
    }

    #! Returns @ref True if a request that failed can succeed when it is made again later
    /** Some services send only the number of a record, which the callback then reads.  If this fails for a moment, the
        callback raises an error, so that the service gets no success for the delivery and can send it again; an error
        that stays the same would only be repeated.

        @par Example:
        @code{.py}
try {
    hash<auto> response = rest.restDoRequestWithOptions("GET", "orders/" + id, NOTHING, NOTHING, {
        "error_passthru": True,
        "allow_any_response": True,
    });
    if (response.status_code >= 300) {
        throw "ORDER-ERROR", "the order cannot be read", {"status_code": response.status_code};
    }
    order = response.body;
} catch (hash<ExceptionInfo> ex) {
    # the end of the thread is no error of the service
    if (WebhookDelivery::isStop(ex)) {
        rethrow;
    }
    if (WebhookDelivery::isTemporaryError(ex)) {
        throw "ORDER-WEBHOOK-ERROR", "the order of a delivery could not be read; the service can send it again";
    }
    return;
}
        @endcode

        @note A REST client that raises an exception for an error answer can take the error from the body, if it has
        the key \c err there, and such an exception does not have the status.  A callback should therefore ask for the
        answer as it is and look at the status itself, as in the example.

        @param ex the exception of the request
        @param status the status of the answer, if it is not in the \c status_code key of the \c arg value

        @return @ref True for an answer with the status 408, 429, or 500 and above, and @ref False for one with
        another status.  Without a status: @ref True for a timeout and for an error of the HTTP client or of its
        connection, also if the certificate of the server is refused (a renewed certificate or a corrected clock ends
        this, and a delivery that gets a success is not sent again); @ref False for any other error, also for a wrong
        option, URL or header of the request, and for an answer that is too large

        @since %DataProvider 3.71
    */
    static bool isTemporaryError(hash<ExceptionInfo> ex, *int status) {
        if (!exists status && ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("status_code")
            && ex.arg.status_code.typeCode() == NT_INT) {
            status = ex.arg.status_code;
        }
        if (exists status) {
            return status == 408 || status == 429 || status >= 500;
        }
        # these stay the same
        if (ex.err =~ /(-OPTION-ERROR|-URL-ERROR|-TOO-LARGE|-REQUEST-HEADER-ERROR|-CREDENTIAL-ORIGIN-ERROR)$/) {
            return False;
        }
        # the errors of the HTTP client, of its connections, of the I/O thread, and of the name of the server
        return ex.err =~ /^(HTTP|READ-HTTP-|SOCKET-|SSL-|QUIC-|ASYNC-IO-|QOREADDRINFO-)/;
    }

    #! Raises the exception of a request that could not read the data of a delivery
    /** This is for the \c read part of the \c delivery_queue of a webhook; see
        @ref DataProvider::DataProviderWebhook::createWebhook() "DataProviderWebhook::createWebhook()".

        @param ex the exception of the request; if the service gave an answer, its status must be in the
        \c status_code key of the \c arg value: see the note of isTemporaryError()
        @param desc the description of the new exception, without the address of the request, without a value of the
        delivery or of the answer but the ID of a record
        @param headers the headers of the answer, if there is one

        @throw WEBHOOK-READ-RETRY the request can succeed later: isTemporaryError() returns @ref True, the status is not
        above 599, the certificate of the server was not refused, and the server did not send the request on to a place
        where it cannot go; the \c arg value has \c retry_after, the seconds that the service asks to wait, without a
        limit, after an answer with the status 429 that says so
        @throw WEBHOOK-READ-ERROR the error stays the same
        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED the thread or the Program was stopped: the exception is raised as
        it is
        @throw SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT a limit of a sandbox is used up: the exception is raised as it is

        @since %DataProvider 3.74
    */
    static throwReadError(hash<ExceptionInfo> ex, string desc, *hash<auto> headers) {
        if (WebhookDelivery::isStop(ex) || ex.err == "WEBHOOK-READ-RETRY") {
            throw ex.err, ex.desc, ex.arg;
        }
        auto status = ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("status_code") ? ex.arg.status_code : NOTHING;
        # a person must look at a certificate or at a redirect that cannot be followed, and can process the delivery
        # again then; a service can have a number in its answer that is no HTTP status
        if (!WebhookDelivery::isTemporaryError(ex) || WebhookDelivery::isCertificateError(ex)
            || ex.err =~ /^HTTP-CLIENT-(MAXIMUM-REDIRECTS-EXCEEDED|REDIRECT-ERROR|UNKNOWN-PROTOCOL)$/
            || (status.typeCode() == NT_INT && status > 599)) {
            throw "WEBHOOK-READ-ERROR", desc;
        }
        *int secs = status === 429 ? WebhookDelivery::getRetrySeconds(headers) : NOTHING;
        throw "WEBHOOK-READ-RETRY", desc, exists secs ? {"retry_after": secs} : NOTHING;
    }

    #! Returns the seconds of a \c Retry-After header, which are a number or a date
    private static *int getRetrySeconds(*hash<auto> headers) {
        *string value = headers ? WebhookDelivery::getHeader({"hdr": headers}, "retry-after") : NOTHING;
        if (!value.val()) {
            return;
        }
        value = trim(value);
        if (regex(value, "^[0-9]{1,9}\\z")) {
            return value.toInt();
        }
        try {
            # at least one second for a date that is almost there
            int secs = (date(value) - now_us()).durationSeconds();
            return secs < 0 ? 0 : secs + 1;
        } catch (hash<ExceptionInfo> ex) {
            if (WebhookDelivery::isStop(ex)) {
                rethrow;
            }
        }
    }

    #! Returns @ref True if the certificate of a server was refused
    private static bool isCertificateError(hash<ExceptionInfo> ex) {
        # a client gives the error of its connection in the argument
        auto error = ex.arg;
        for (int i = 0; i < MaxErrorLevels && error.typeCode() == NT_HASH; ++i) {
            if (error.hasKey("ssl_verify_error") && error.ssl_verify_error.typeCode() == NT_INT
                && error.ssl_verify_error) {
                return True;
            }
            error = error.hasKey("arg") ? error.arg : NOTHING;
        }
        return False;
    }

    #! Returns the body of a delivery as it arrived
    /** @param request the argument of the callback of the webhook

        @return the body, or @ref nothing if there is only a parsed body, whose signature cannot be checked
    */
    static *data getRawBody(hash<auto> request) {
        # the infrastructure may present the unparsed body under either name
        foreach string key in (("body_raw", "body-raw", "raw_body", "body")) {
            auto value = request{key};
            switch (value.typeCode()) {
                case NT_STRING:
                case NT_BINARY:
                    return value;
            }
        }
    }

    #! Returns a header of a delivery
    /** @param request the argument of the callback of the webhook
        @param name the name of the header; upper and lower case are the same

        @return the value of the header, or @ref nothing if the request does not have it, or has it more than once
    */
    static *string getHeader(hash<auto> request, string name) {
        auto hdr = request.hdr ?? request.headers;
        if (hdr.typeCode() != NT_HASH) {
            return;
        }
        name = name.lwr();
        *string rv;
        foreach hash<auto> i in (hdr.pairIterator()) {
            if (i.key.lwr() == name) {
                if (exists rv || i.value.typeCode() != NT_STRING) {
                    return;
                }
                rv = i.value;
            }
        }
        return rv;
    }

    #! Returns the JSON object of a delivery whose body is signed with a shared secret
    /** The body is parsed only if its signature is right.

        @param request the argument of the callback of the webhook
        @param secret the secret that the service signs with, or @ref nothing if the webhook is not registered yet; no
        delivery can be verified then
        @param header the name of the header with the signature
        @param refusal the reason, if the delivery is refused; it has no value of the delivery and not the secret
        @param encoding the encoding of the signature: \c "hex" or \c "base64"
        @param prefix a text that the service writes before the signature, such as \c "sha256="; a signature without it
        is refused
        @param algorithm the digest algorithm

        @return the object, which has at least one key, or @ref nothing if the delivery is refused
    */
    static *hash<auto> getSignedJson(auto request, *string secret, string header, reference<string> refusal,
            string encoding = "hex", string prefix = "", string algorithm = "sha256") {
        if (!secret.val()) {
            refusal = "it was received while the webhook was not registered, so it cannot be verified";
            return;
        }
        # a callback gets the parsed body alone from an infrastructure without "signature_headers"
        *data body = request.typeCode() == NT_HASH ? WebhookDelivery::getRawBody(request) : NOTHING;
        if (!exists body) {
            refusal = "its raw body is not available; the signature covers the bytes as sent and cannot be checked "
                "against a parsed body: the webhook infrastructure must support \"signature_headers\"";
            return;
        }
        *string signature = WebhookDelivery::getHeader(request, header);
        if (!signature.val()) {
            refusal = sprintf("it does not have one %y header with a signature", header);
            return;
        }
        if (prefix && !signature.equalPartial(prefix)) {
            refusal = sprintf("its %y header does not have the form of a signature of the service", header);
            return;
        }
        if (!WebhookSignature::verify(<WebhookSignatureInfo>{
            "secret": secret,
            "payload": body,
            "signatures": signature.substr(prefix.size()),
            "algorithm": algorithm,
            "encoding": encoding,
        })) {
            refusal = sprintf("the signature in its %y header is not right", header);
            return;
        }
        return WebhookDelivery::parseObject(body, \refusal);
    }

    #! Returns the JSON object of a delivery that was checked before
    /** This is for the \c read and \c process parts of the \c delivery_queue of a webhook, whose \c accept part checked
        the delivery with getSignedJson() or getJsonWithSecret(); it checks neither a signature nor a secret.

        @param request the argument of the callback of the webhook
        @param refusal the reason, if there is no such object; it has no value of the delivery

        @return the object, which has at least one key, or @ref nothing if the raw body is missing or is no such object

        @since %DataProvider 3.74
    */
    static *hash<auto> getCheckedJson(auto request, reference<string> refusal) {
        *data body = request.typeCode() == NT_HASH ? WebhookDelivery::getRawBody(request) : NOTHING;
        if (!exists body) {
            refusal = "its raw body is not available";
            return;
        }
        return WebhookDelivery::parseObject(body, \refusal);
    }

    #! Returns the JSON object of a delivery that has a shared secret in a header
    /** For services that do not sign, but send a header of the receiver's choice with each delivery.  The body is
        parsed only if the secret is right.

        @param request the argument of the callback of the webhook
        @param secret the secret that the service was given, or @ref nothing if the webhook is not registered yet; no
        delivery is accepted then
        @param header the name of the header with the secret
        @param refusal the reason, if the delivery is refused; it has no value of the delivery and not the secret

        @return the object, which has at least one key, or @ref nothing if the delivery is refused

        @since %DataProvider 3.71
    */
    static *hash<auto> getJsonWithSecret(auto request, *string secret, string header,
            reference<string> refusal) {
        if (!secret.val()) {
            refusal = "it was received while the webhook was not registered, so it cannot be verified";
            return;
        }
        if (request.typeCode() != NT_HASH
            || !WebhookDelivery::isSecret(WebhookDelivery::getHeader(request, header), secret)) {
            refusal = sprintf("it does not have the secret of the webhook in one %y header; the webhook infrastructure "
                "must support \"signature_headers\"", header);
            return;
        }
        *data body = WebhookDelivery::getRawBody(request);
        if (!exists body) {
            refusal = "its raw body is not available: the webhook infrastructure must support \"signature_headers\"";
            return;
        }
        return WebhookDelivery::parseObject(body, \refusal);
    }

    #! Returns @ref True if a value of a delivery is the secret of the webhook
    /** The time that the comparison takes does not depend on where the values differ.

        @param received the value from the delivery, which can have any type
        @param secret the secret that the service was given

        @return @ref True if both are the same string; @ref False if there is no secret or if it is empty

        @since %DataProvider 3.71
    */
    static bool isSecret(auto received, *string secret) {
        return secret.val() && received.typeCode() == NT_STRING && WebhookSignature::secureCompare(received, secret);
    }

    #! Returns the reason that a service gives in its answer to a request that failed
    /** @param arg the \c arg value of the exception of a REST client
        @param desc the description of the exception; a text that it has is not given again
        @param values the values that the text must not have

        @return the text in one line, without the values, or @ref nothing if the answer has none
    */
    private static *string getErrorReason(auto arg, auto desc, list<auto> values) {
        if (arg.typeCode() != NT_HASH) {
            return;
        }
        # a hash with a declared type does not have each key
        foreach string key in (("deserialized_body", "body")) {
            auto answer = arg.hasKey(key) ? arg{key} : NOTHING;
            if (answer.typeCode() != NT_HASH && !WebhookDelivery::isPlainText(answer)) {
                continue;
            }
            list<string> texts();
            try {
                WebhookDelivery::addErrorTexts(answer, \texts, 0);
            } catch (hash<ExceptionInfo> ex) {
                if (WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
                # a key that is not valid in its encoding; the error that is reported must not get lost
                push texts, UnusableText;
            }
            if (desc.typeCode() == NT_STRING && WebhookDelivery::maskValues(desc, values) != UnusableText) {
                # a short text can be in the description by chance: "4" is in "HTTP 400"
                texts = select texts, $1.size() < MinRepeatedSize || !WebhookDelivery::hasBytes(desc, $1);
            }
            # one by one, as a text that is not used does not make the others useless, and before the reason is cut, as
            # a part of a value could not be found
            list<string> parts();
            foreach string text in (texts) {
                string part = WebhookDelivery::maskValues(text, values);
                if (part != UnusableText || !inlist(part, parts)) {
                    push parts, part;
                }
            }
            if (!parts) {
                return;
            }
            string rv = parts.join("; ");
            return rv.length() > MaxReasonLength ? rv.substr(0, MaxReasonLength) + "..." : rv;
        }
    }

    #! Returns @ref True if an answer is a text for a person: not a page, and not data that could not be read
    private static bool isPlainText(auto answer) {
        # as bytes, as the text does not have to be valid in its encoding; the start is enough, after a byte order mark
        return answer.typeCode() == NT_STRING
            && binary(answer).substr(0, 100).toHex()
                =~ /^(efbbbf)?(09|0a|0d|20)*(?!3c|7b|5b|09|0a|0d|20|efbbbf)../;
    }

    #! Returns @ref True if an exception stops the calling code: the thread, the Program or a call in a sandbox
    /** Code that only logs an error, such as that of the deletion of a webhook, must raise such an exception again: it
        says nothing about the service.

        @param ex the exception

        @return @ref True if the thread was cancelled, the Program was stopped, or a limit of its sandbox for the time
        or the memory was reached: \c THREAD-CANCELLED, \c PROGRAM-INTERRUPTED, \c SANDBOX-TIMEOUT or
        \c SANDBOX-MEMORY-LIMIT

        @since %DataProvider 3.71
    */
    static bool isStop(hash<ExceptionInfo> ex) {
        return ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED" || ex.err == "SANDBOX-TIMEOUT"
            || ex.err == "SANDBOX-MEMORY-LIMIT";
    }

    #! Returns @ref True if a text has the bytes of another one
    private static bool hasBytes(string text, string part) {
        return binary(text).find(binary(part)) >= 0;
    }

    #! Adds the texts of an error in the answer of a service to a list
    private static addErrorTexts(auto value, reference<list<string>> texts, int level) {
        if (texts.size() >= MaxReasonTexts) {
            return;
        }
        switch (value.typeCode()) {
            case NT_STRING:
                if (value.val() && !inlist(value, texts)) {
                    push texts, value;
                }
                break;
            case NT_LIST:
                if (level < MaxReasonLevels) {
                    foreach auto element in (value) {
                        if (texts.size() >= MaxReasonTexts) {
                            break;
                        }
                        WebhookDelivery::addErrorTexts(element, \texts, level + 1);
                    }
                }
                break;
            case NT_HASH:
                if (level < MaxReasonLevels) {
                    foreach string key in (keys value) {
                        if (key =~ /^(message|errors?|error_description|title|detail)$/i) {
                            # an error for each field of the request, with the name of the field as the key
                            if (key =~ /^errors$/i && value{key}.typeCode() == NT_HASH) {
                                hash<auto> errors = value{key};
                                *hash<auto> others = map {$1.key: $1.value}, errors.pairIterator(),
                                    !WebhookDelivery::isFieldError($1.key, $1.value);
                                WebhookDelivery::addErrorTexts(others, \texts, level + 1);
                                WebhookDelivery::addFieldErrors(errors, \texts);
                            } else {
                                WebhookDelivery::addErrorTexts(value{key}, \texts, level + 1);
                            }
                        }
                    }
                }
                break;
        }
    }

    #! Returns @ref True if a key of a hash with errors is the name of a field of the request
    /** \c "title" and \c "detail" are names of fields, too, if they have only texts
    */
    private static bool isFieldError(string key, auto value) {
        if (key =~ /^(title|detail)$/i) {
            foreach auto text in (value) {
                if (text.typeCode() != NT_STRING) {
                    return False;
                }
            }
            return True;
        }
        return key !~ /^(message|errors?|error_description)$/i;
    }

    #! Adds the errors of the fields of a request to a list
    private static addFieldErrors(hash<auto> errors, reference<list<string>> texts) {
        foreach hash<auto> i in (errors.pairIterator()) {
            # the others are added already
            if (!WebhookDelivery::isFieldError(i.key, i.value)) {
                continue;
            }
            foreach auto text in (i.value) {
                if (texts.size() >= MaxReasonTexts) {
                    return;
                }
                if (text.typeCode() == NT_STRING && text.val()) {
                    push texts, sprintf("%s: %s", i.key, text);
                }
            }
        }
    }

    #! Returns a text in one line without the given values
    /** A value is replaced where the text has it as it is.  The text of a service can also have a part of it, or have
        it in another form, for example encoded for a URL, for JSON or for HTML, once or more often; there are too many
        forms to find each one, so the whole text is left out if it still has a run of characters of one of the values
        after all encodings are undone.
    */
    private static string maskValues(auto text, list<auto> values) {
        if (text.typeCode() != NT_STRING) {
            return exists text ? UnusableText : "";
        }
        if (text.size() > MaxTextSize) {
            return UnusableText;
        }
        try {
            string rv = convert_encoding(text, "UTF-8");
            hash<string, bool> runs;
            hash<string, bool> hidden = WebhookDelivery::getHiddenTexts(values, \runs);
            # a value can be a part of another one, which is longer
            foreach string value in (reverse(sort(keys hidden, int sub (string l, string r) {
                return l.size() <=> r.size();
            }))) {
                rv = replace(rv, value, "<masked>");
            }
            # each step of the decoding, as a character of a value can look like a part of an encoded one: "%7f3a9c12"
            string plain;
            WebhookDelivery::getPlainText(rv, \plain);
            foreach string run in (keys runs) {
                if (plain.find(run) >= 0) {
                    return UnusableText;
                }
            }
            return trim(regex_subst(rv, "[\\x00-\\x20\\x7f]+", " ", RE_Global));
        } catch (hash<ExceptionInfo> ex) {
            if (WebhookDelivery::isStop(ex)) {
                rethrow;
            }
            # a text or a value that is not valid in its encoding, or that is encoded too often; the error that is
            # reported must not get lost
            return UnusableText;
        }
    }

    #! Returns the texts that are replaced in an error: the values, and the path of a URL
    /** @param values the values
        @param runs the runs of letters and digits that must not be left in the error
    */
    private static hash<string, bool> getHiddenTexts(list<auto> values, reference<hash<string, bool>> runs) {
        hash<string, bool> rv;
        foreach auto value in (values) {
            if (value.typeCode() != NT_STRING || value.empty()) {
                continue;
            }
            string text = convert_encoding(value, "UTF-8");
            rv{text} = True;
            # the whole value, also if it is short
            if (*string plain = WebhookDelivery::getPlainText(text)) {
                runs{plain} = True;
            }
            *list<*string> url = regex_extract(text, "^[a-z]+://(?:([^/?#]*)@)?[^/?#@]+(.*)$",
                RE_Caseless|RE_DotAll);
            if (!url) {
                WebhookDelivery::addRuns(text, \runs);
                continue;
            }
            rv{text.split("?")[0]} = True;
            # each part alone, as the service can write any text between them; the scheme and the host are no secret,
            # a user name and a password before the host are
            foreach string part in (regex_extract((url[0] ?? "") + "/" + url[1], "([^/?&=#:]+)", RE_Global) ?? ()) {
                WebhookDelivery::addRuns(part, \runs);
            }
            foreach string path in ((url[1], url[1].split("?")[0])) {
                # the path of "https://example.com/webhook" is a word that any text can have
                if (WebhookDelivery::addRuns(path, \runs, True)) {
                    rv{path} = True;
                }
            }
        }
        return rv;
    }

    #! Adds the runs of letters and digits of a value that a text must not have
    /** @param value the value
        @param runs the runs are added here
        @param whole if @ref True, only the value as a whole is added, if it is not shorter than a run

        @return @ref True if the value can be told from other text: it is not short, and it has a digit or is long
    */
    private static bool addRuns(string value, reference<hash<string, bool>> runs, bool whole = False) {
        string plain = WebhookDelivery::getPlainText(value);
        int size = plain.length();
        if (size < (whole ? RunLength : MinRunLength) || (size < WordRunLength && plain !~ /\p{N}/)) {
            return False;
        }
        if (whole || size <= RunLength) {
            runs{plain} = True;
            return True;
        }
        for (int i = 0; i <= size - RunLength; ++i) {
            string run = plain.substr(i, RunLength);
            if (run =~ /\p{N}/) {
                runs{run} = True;
            } else if (i <= size - WordRunLength) {
                runs{plain.substr(i, WordRunLength)} = True;
            }
        }
        return True;
    }

    #! Returns only the letters and digits of a text, in lower case, after all encodings for URLs, JSON, and HTML
    /** @param text the text
        @param steps the same for the text as it is and after each step of the decoding, one after the other with a line
        feed between them

        @throw WEBHOOK-TEXT-ERROR the text is encoded too often
    */
    private static string getPlainText(string text, *reference<string> steps) {
        list<string> all = ();
        for (int i = 0; i < MaxDecodings; ++i) {
            string plain = regex_subst(text.lwr(), "[^\\p{L}\\p{N}]+", "", RE_Global);
            push all, plain;
            string decoded = WebhookDelivery::decodeCharacters(replace(text, "&amp;", "&"));
            if (decoded == text) {
                steps = all.join("\n");
                return plain;
            }
            text = decoded;
        }
        throw "WEBHOOK-TEXT-ERROR", "the text is encoded too often";
    }

    #! Decodes the characters that a text has as numbers: "%2F", "\u002f", "&#x2F;" and "&#47;"
    private static string decodeCharacters(string text) {
        binary rv;
        int start = 0;
        foreach string code in (regex_extract(text,
                "(%[0-9a-f]{2}|\\\\+u[0-9a-f]{4}|&#x[0-9a-f]{1,6};?|&#[0-9]{1,7};?)", RE_Global|RE_Caseless) ?? ()) {
            int pos = text.find(code, start);
            rv += binary(text.substr(start, pos - start));
            start = pos + code.length();
            if (code[0] == "%") {
                # one byte of a character
                rv += parse_hex_string(code.substr(1));
                continue;
            }
            int number = code[0] != "&" ? code.substr(-4).toInt(16)
                : code[2].lwr() == "x" ? code.substr(3).toInt(16) : code.substr(2).toInt();
            # a number that is no character, or a half of one, is left out
            if (number > 0 && number <= 0x10ffff && (number < 0xd800 || number > 0xdfff)) {
                rv += binary(convert_encoding(parse_hex_string(sprintf("%08x", number)).toString("UTF-32BE"),
                    "UTF-8"));
            }
        }
        rv += binary(text.substr(start));
        return rv.toString("UTF-8");
    }

    #! Parses the body of a delivery that was accepted
    private static *hash<auto> parseObject(data body, reference<string> refusal) {
        auto parsed;
        try {
            # JSON is always UTF-8; the encoding of a string comes from the content type of the request, if it has one
            parsed = parse_json(binary(body).toString("UTF-8"), json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            # only a body that is not valid is refused: a cancelled thread, for example, stops here
            if (ex.err !~ /^(JSON-PARSE-ERROR|INVALID-ENCODING)$/) {
                rethrow;
            }
            refusal = "its body is not valid JSON";
            return;
        }
        if (parsed.typeCode() != NT_HASH) {
            refusal = sprintf("its body is not a JSON object (type %y)", parsed.type());
            return;
        }
        if (!parsed) {
            refusal = "its body is an empty JSON object";
            return;
        }
        return parsed;
    }
}

} # namespace DataProvider
