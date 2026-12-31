# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore EmpathicBuildingDataProvider module definition

/* EmpathicBuildingDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the EmpathicBuildingDataProvider module
public namespace EmpathicBuildingDataProvider {
#! The EmpathicBuilding data provider class
public class EmpathicBuildingDataProviderBase inherits DataProvider::AbstractDataProvider {
    private {
        #! Default headers of a synchronous REST client that are not copied by @ref getAsyncClient()
        const IgnoredHeaders = {
            "accept": True,
            "user-agent": True,
            "content-type": True,
        };
    }

    private {
        #! The REST client for API calls
        RestClientIo::RestClientIo rest;

        #! Lock protecting @ref rest and @ref account_generation
        transient Mutex rest_lock();

        #! Monotonic counter incremented when @ref rest is replaced with a client of another account
        int account_generation = 0;
    }

    #! Creates the object
    constructor() {
    }

    #! Initializes @ref rest from constructor options, preserving a supplied client's URL unless \c url is given
    private initRestConnection(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", EmpathicBuildingDataProvider::ConstructorOptions,
            options);
        if (copts.restclient && !options.url.val()) {
            # Do not replace the supplied client's URL with ConstructorOptions.url's default_value (qore#10100)
            remove copts.url;
        }
        rest = EmpathicBuildingDataProvider::getRestConnection(copts);
    }

    #! Creates the object
    /** @param rest the REST client; a synchronous @ref RestClient::RestClient "RestClient" is converted with
        @ref getAsyncClient()
        @param logger an optional logger
    */
    constructor(RestClient::AbstractRestClient rest, *Logger::LoggerInterface logger) {
        self.rest = EmpathicBuildingDataProviderBase::getAsyncClient(rest);
        if (logger) {
            setLogger(logger);
        }
    }

    #! Returns the REST client for API calls
    /** @return the REST client for API calls

        @since EmpathicBuildingDataProvider 1.2
    */
    RestClientIo::RestClientIo getRestClient() {
        AutoLock al(rest_lock);
        return rest;
    }

    #! Snapshots the current REST client and the generation of its account under @ref rest_lock
    private hash<auto> snapshotRestClient() {
        AutoLock al(rest_lock);
        return {
            "rest": rest,
            "gen": account_generation,
        };
    }

    #! Returns an asynchronous REST client for the given REST client
    /** @param rest the REST client

        @return \a rest if it is a @ref RestClientIo::RestClientIo "RestClientIo" object, otherwise an asynchronous
        client created with the constructor options, connection path, and default headers of \a rest: an
        @ref EmpathicBuildingRestClientIo for an @ref EmpathicBuildingRestClient, otherwise a
        @ref RestClientIo::RestClientIo "RestClientIo"; the new client masks with the URL path mask of \a rest (see
        \c RestClient::setUrlPathMask()) through the masking method of \a rest,
        so it keeps a reference to \a rest while it or a copy of it exists (qoretechnologies/qore#8810)

        @throw EMPATHICBUILDING-CLIENT-ERROR \a rest is neither a @ref RestClientIo::RestClientIo "RestClientIo" nor a
        @ref RestClient::RestClient "RestClient" object

        @since EmpathicBuildingDataProvider 1.2
    */
    static RestClientIo::RestClientIo getAsyncClient(RestClient::AbstractRestClient rest) {
        if (rest instanceof RestClientIo::RestClientIo) {
            return cast<RestClientIo::RestClientIo>(rest);
        }
        if (!(rest instanceof RestClient::RestClient)) {
            throw "EMPATHICBUILDING-CLIENT-ERROR", sprintf("cannot use a REST client of class %y; expecting a "
                "\"RestClientIo\" or \"RestClient\" object", rest.className());
        }
        RestClient::RestClient sync_rest = cast<RestClient::RestClient>(rest);
        # the options can have values of different types, so the hash must not take a narrower type
        hash<auto> opts = {};
        opts += sync_rest.getConstructorOptions();
        # the client of restricted calling code holds the logger in a RestrictedLogger, as the calling code could not
        # be given the logger itself (the calling code decides, not this library code)
        if (opts.logger) {
            opts.logger = Logger::LoggerWrapper::getLoggerForCaller(opts.logger, NOTHING);
        }
        # the synchronous client has already logged in if possible; its token is used
        *string token = sync_rest.getToken();
        if (token.val()) {
            opts.token = token;
            opts.token_type = sync_rest.getTokenType();
            opts.skip_login = True;
        }
        # the current default headers, including any added after the client was created, for example a gateway
        # token; they are given as an option so that copies of the client made with copyWithUrl() keep them; the
        # async client sends header names in lower case
        hash<auto> headers = {};
        foreach hash<auto> i in (sync_rest.getDefaultHeaders().pairIterator()) {
            string key = i.key.lwr();
            if (!IgnoredHeaders{key}) {
                headers{key} = i.value;
            }
        }
        if (headers) {
            opts.headers = headers;
        }
        # the asynchronous client masks as the synchronous client does, from before it sends a request (qore#8810)
        opts.url_path_mask_source = sync_rest;
        RestClientIo::RestClientIo rv = rest instanceof EmpathicBuildingRestClient
            ? new EmpathicBuildingRestClientIo(opts)
            : new RestClientIo::RestClientIo(opts);
        rv.setConnectionPath(sync_rest.getConnectionPath());
        return rv;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        bool locked = False;
        on_exit if (locked) {
            rest_lock.unlock();
        }
        rest_lock.lock();
        locked = True;
        *RestClientIo::RestClientIo cur_rest = rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (cur_rest,));
    }

    #! Replaces the REST client in place under @ref rest_lock
    private updateConnectionObjectsImpl(object conn, object connobj) {
        if (!(connobj instanceof RestClient::AbstractRestClient)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires an \"AbstractRestClient\" "
                "object; got %y instead", self.className(), connobj.className());
        }
        # the client is prepared and receives the logger outside rest_lock (issue 6842, qore#9623)
        RestClientIo::RestClientIo r =
            EmpathicBuildingDataProviderBase::getAsyncClient(cast<RestClient::AbstractRestClient>(connobj));
        *LoggerInterface l = logger;
        if (Logger::LoggerWrapper::mayGiveLoggerTo(r, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(r, l, self);
        }
        # the accounts are compared outside rest_lock, as this calls methods of the clients
        *RestClientIo::RestClientIo old = getRestClient();
        while (True) {
            bool same_account = old && isSameAccount(old, r);
            AutoLock al(rest_lock);
            # another call can have replaced the client meanwhile
            if (rest !== old) {
                old = rest;
                continue;
            }
            rest = r;
            if (!same_account) {
                ++account_generation;
            }
            break;
        }
    }

    #! Returns @ref False if the clients are known to use different accounts
    /** A client that has only a token does not tell its account, and a client with a new token is mostly made because
        the token of the same account was renewed

        @param old the current client
        @param rest the new client

        @return @ref False if the clients have different servers or different logins
    */
    private:internal bool isSameAccount(RestClientIo::RestClientIo old, RestClientIo::RestClientIo rest) {
        if (old.getSafeUrl() != rest.getSafeUrl()) {
            return False;
        }
        return !(old instanceof EmpathicBuildingRestClientIo && rest instanceof EmpathicBuildingRestClientIo)
            || !cast<EmpathicBuildingRestClientIo>(old).hasOtherLogin(cast<EmpathicBuildingRestClientIo>(rest));
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *RestClientIo::RestClientIo r;
        {
            AutoLock al(rest_lock);
            r = rest;
        }
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }

    #! Converts a Haltian ms epoch offset to a date/time value
    static date getTimestamp(int epoch_ms) {
        int epoch = epoch_ms / 1000;
        int ms = epoch_ms- epoch * 1000;
        return localtime(epoch) + milliseconds(ms);
    }

    #! Makes a REST call and returns the response
    /** Connection-level retries (socket errors, stale pooled connections, protocol fallback)
        are handled by @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager"
        with up to 3 automatic retries — no application-level retry loop is needed.
    */
    private hash<RestClient::RestResponseInfo> doRestCommand(string method, string path, auto body,
            *RestClientIo::RestClientIo client) {
        RestClientIo::RestClientIo r = client ?? getRestClient();
        # a client URL can hold a password
        if (isDebugEnabled()) {
            debug("REST %y %y (%y) body: %s", method, http_mask_url(r.getSafeUrl()), http_mask_url(path),
                http_get_value_summary(body));
        }
        return r.restDoRequest(method, path, body);
    }

    #! Map a @ref RestClient::RestResponseInfo error arg to the legacy ex arg shape
    /** The async @ref RestClientIo::RestClientIo "RestClientIo" transport throws
        \c REST-RESPONSE-ERROR with a @ref RestClient::RestResponseInfo hashdecl
        in \c ex.arg; translate to the legacy \c "request-uri" / \c "response-code" /
        \c "response-body" shape so callers do not need to change.
    */
    private static hash<auto> mapRestErrorInfo(hash<ExceptionInfo> ex) {
        if (ex.arg.typeCode() != NT_HASH) {
            return {};
        }
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        return {
            "request-uri": arg.request_path,
            "response-code": arg.status_code,
            "response-body": arg.body,
        };
    }
}
}