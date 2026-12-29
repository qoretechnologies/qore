# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProvider webhook support

/** WebhookSupport.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

    Returns a hash with:
    - \c url (string): the public URL for the webhook
    - \c ctx (auto): context object for webhook deletion

    @par Webhook Deletion Callback
    The deletion callback takes a hash with \c url and \c ctx keys (as returned by the create callback)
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

        @throw WEBHOOK-API-ERROR if webhook infrastructure is not available

        @since %DataProvider 3.67 \c signature_headers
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
    service, in local variables, and calls stop(True) in its destructor.

    @par Example:
    @code{.py}
observersReady() {
    *int start = state.start();
    if (!exists start) {
        # started already
        return;
    }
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
        DataProviderWebhook::deleteWebhook(info);
        return;
    }
    string id;
    try {
        id = register(info.url);
    } catch (hash<ExceptionInfo> ex) {
        WebhookDelivery::rethrowRegistrationError(ex, (info.url,), state.fail(start));
    }
    if (!state.setRegistration(start, id)) {
        # stopped meanwhile: the stop could not know the ID
        unregister(id);
    }
}
    @endcode

    @since %DataProvider 3.71
*/
public class WebhookTriggerState {
    private:internal {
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
        of the infrastructure, each only if there is one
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
        throw "WEBHOOK-REGISTRATION-ERROR", "the answer of the service to the registration has no ID that can be used; "
            "a webhook may be left at the service: delete it in its settings if it is there";
    }

    #! Raises the exception of a registration that failed again, without the address and the secret of the webhook
    /** The \c arg value of the exception of a REST client has the body of the request and the answer of the service,
        which can repeat it.  The new exception has only the status of the answer there.

        @par Example:
        @code{.py}
} catch (hash<ExceptionInfo> ex) {
    WebhookDelivery::rethrowRegistrationError(ex, (webhook_info.url, webhook_secret), webhook_info);
}
        @endcode

        @param ex the exception of the request that registers the webhook
        @param values the values that the error must not have, such as the address and the secret of the webhook;
        each one that is a string with text is replaced with \c "<masked>" in the description, also in the form that it
        has in a URL or in JSON text

        @param webhook_info the webhook that was made for the registration, if it must be deleted; if that fails, the
        description says so

        @throw ex.err the exception with the description and with the keys \c status, \c status_code, and
        \c status_message of the \c arg value, if it has them

        @since %DataProvider 3.71
    */
    static rethrowRegistrationError(hash<ExceptionInfo> ex, list<auto> values, *hash<auto> webhook_info) {
        string desc = WebhookDelivery::maskValues(ex.desc, values);
        if (webhook_info) {
            try {
                DataProviderWebhook::deleteWebhook(webhook_info);
            } catch (hash<ExceptionInfo> ex0) {
                # the error of the registration is the one to report
                desc += sprintf("; in addition, the webhook could not be deleted: %s: %s",
                    WebhookDelivery::maskValues(ex0.err, values), WebhookDelivery::maskValues(ex0.desc, values));
            }
        }
        # the argument can be a hash with a declared type that does not have the keys
        *hash<auto> arg = map {$1: ex.arg{$1}}, ("status", "status_code", "status_message"),
            ex.arg.typeCode() == NT_HASH && ex.arg.hasKey($1);
        if (exists arg.status_message) {
            arg.status_message = WebhookDelivery::maskValues(arg.status_message, values);
        }
        throw ex.err, desc, arg ? arg : NOTHING;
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
    if (WebhookDelivery::isTemporaryError(ex)) {
        throw "ORDER-WEBHOOK-ERROR", "the order of a delivery could not be read; the service can send it again";
    }
    return;
}
        @endcode

        @note A REST client that raises an exception for an error answer takes the error from the body, if it has the
        key \c err there, and such an exception does not have the status.  A callback should therefore ask for the
        answer as it is and look at the status itself, as in the example.

        @param ex the exception of the request
        @param status the status of the answer, if it is not in the \c status_code key of the \c arg value

        @return @ref True for an answer with the status 408, 429, or 500 and above, and @ref False for one with
        another status.  Without a status: @ref True for a timeout and for an error of the HTTP client or of its
        connection, also if a cause such as a certificate that is not accepted can last; @ref False for any other error,
        also for a wrong option, URL or header of the request and an answer that is too large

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

    #! Replaces the given values in a text
    private static string maskValues(auto text, list<auto> values) {
        string rv = text.typeCode() == NT_STRING ? text : sprintf("%y", text);
        foreach auto value in (values) {
            if (value.typeCode() != NT_STRING || value.empty()) {
                continue;
            }
            foreach string form in ((value, replace(value, "/", "\\/"), encode_url(value, True), encode_url(value))) {
                rv = replace(rv, form, "<masked>");
            }
        }
        return rv;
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
