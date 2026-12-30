# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DiscordDataProvider module definition

/* DiscordDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DiscordDataProvider module
public namespace DiscordDataProvider {
#! The Discord data provider base class
public class DiscordDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
            "HTTPCLIENT-CONNECT-ERROR": True,
            "HTTPCLIENT-STREAM-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;
    }

    private {
        #! The connection object used to create the REST client
        *DiscordRestConnection conn;

        #! The REST client object for API calls
        *DiscordRestClientIo rest;
    }

    #! Creates the object
    constructor() {
    }

    #! Creates the object
    /** @param rest the REST client for API calls
        @param logger an optional logger

        @since DiscordDataProvider 2.1
    */
    constructor(DiscordRestClientIo rest, *Logger::LoggerInterface logger) {
        self.rest = rest;
        if (logger) {
            setLogger(logger);
        }
    }

    #! Creates the object
    /** @param rest a synchronous REST client; API calls are made with a
        @ref DiscordRestClient::DiscordRestClientIo "DiscordRestClientIo" created from it with @ref getAsyncClient()
        @param logger an optional logger
    */
    constructor(DiscordRestClient rest, *Logger::LoggerInterface logger) {
        self.rest = DiscordDataProviderBase::getAsyncClient(rest);
        if (logger) {
            setLogger(logger);
        }
    }

    #! Creates the object
    constructor(DiscordRestConnection conn, *Logger::LoggerInterface logger) {
        self.conn = conn;
        rest = conn.getAsync();
        if (logger) {
            setLogger(logger);
        }
    }

    #! Returns the REST client for API calls
    /** @since DiscordDataProvider 2.1
    */
    *DiscordRestClientIo getRestClient() {
        return rest;
    }

    #! Returns an asynchronous REST client created with the options and the connection path of a synchronous one
    /** @param rest the synchronous REST client

        @return an asynchronous REST client created with the options and the connection path of \a rest;
        the new client masks with the URL path mask of \a rest (see
        \c RestClient::setUrlPathMask()) through the masking method of \a rest,
        so it keeps a reference to \a rest while it or a copy of it exists (qoretechnologies/qore#8810)

        @since DiscordDataProvider 2.1
    */
    static DiscordRestClientIo getAsyncClient(DiscordRestClient rest) {
        # the asynchronous client masks as the synchronous client does, from before it sends a request (qore#8810)
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        # the client of restricted calling code holds the logger in a RestrictedLogger, as the calling code could not
        # be given the logger itself (the calling code decides, not this library code)
        if (opts.logger) {
            opts.logger = Logger::LoggerWrapper::getLoggerForCaller(opts.logger, NOTHING);
        }
        DiscordRestClientIo rv(opts);
        rv.setConnectionPath(rest.getConnectionPath());
        return rv;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Sleeps on the calling thread for the given interval
    static threadWait(date wait_period) {
        usleep(wait_period);
    }

    #! Retrieves info for the given guild; must be accessible to the calling user
    private hash<auto> getGuild(string id) {
        # get guild info; note that users cannot request info for a specific guild directly (AFAIK), only bots can for
        # some reason; so we request all guilds accessible for the user and try to find the one we want; the
        # exception argument of an error response includes the response body
        *hash<auto> guilds = map {$1.id: $1}, doRestCommand("GET", "users/@me/guilds").body;

        *hash<auto> guild = guilds{id};
        if (!guild) {
            throw "GUILD-ERROR", sprintf("guild %y is not accessible to this user; accessible guilds: %y", id,
                keys guilds);
        }
        return guild;
    }

    #! Makes a REST call and returns the response; handles rate limit responses
    /** A rate-limited request is repeated when the rate limit is reset, unless
        @ref DataProvider::DataProviderRetryUtil::retriesSuppressed() "retries are suppressed" in this thread

        @param method the HTTP method
        @param path the request path
        @param body the optional request body

        @return the response

        @throw REST-RESPONSE-ERROR an error response was received; the exception argument contains the response
        @throw RATE-LIMIT-ERROR the rate limit resets more than a minute in the future
    */
    private hash<RestResponseInfo> doRestCommand(string method, string path, auto body) {
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y (%y) body: %s", method, http_mask_url(rest.getSafeUrl()), http_mask_url(path),
                        http_get_value_summary(body));
                }
                return rest.restDoRequest(method, path, body);
            } catch (hash<ExceptionInfo> ex) {
                # the status code and headers of an error response
                *hash<auto> resp;
                if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.typeCode() == NT_HASH) {
                    resp = ex.arg{"status_code", "headers"};
                }
                # handle rate limit errors immediately; nothing is retried while a data provider requests example
                # data in this thread (see DataProviderRetryUtil::runWithoutRetries())
                if (resp.status_code == 429
                    && RestClientIo::RestClientIo::canRepeatRequest(method, ex)
                    && (resp.headers."x-ratelimit-remaining" == "0")
                    && !DataProviderRetryUtil::retriesSuppressed()
                    && (*softfloat r = resp.headers."x-ratelimit-reset")) {
                    int lt = r.toInt(); softint us = (r - lt) * 1000000;
                    date reset = localtime(lt, us);
                    date diff = reset - now_us();
                    # do something if the rate limit expiry time is in the future
                    if (diff > 0s) {
                        if (diff > 1m) {
                            throw "RATE-LIMIT-ERROR", sprintf("the reset time: %y is more than 1 minute in the "
                                "future (%y)", reset, diff);
                        }
                        warn("RATE LIMIT: connection sleeping for: %y", diff);
                        threadWait(diff);
                    }
                    continue;
                }
                if (retry(ex, \retries, method)) {
                    continue;
                }
                # only append response info that is actually present; on non-response errors (ex: OAuth2 token
                # refresh failures) there is no response, so the bare exception is rethrown unchanged
                # instead of a useless "(HTTP response code: null x-ratelimit-remaining: null ...)" suffix
                list<string> parts;
                if (exists resp.status_code) {
                    parts += sprintf("HTTP response code: %y", resp.status_code);
                }
                if (exists resp.headers."x-ratelimit-remaining") {
                    parts += sprintf("x-ratelimit-remaining: %y", resp.headers."x-ratelimit-remaining");
                }
                if (exists resp.headers."x-ratelimit-reset") {
                    parts += sprintf("x-ratelimit-reset: %y", resp.headers."x-ratelimit-reset");
                }
                if (parts) {
                    rethrow ex.err, sprintf("%s (%s)", ex.desc, join(" ", parts));
                }
                rethrow;
            }
        }
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                && RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        return False;
    }
}
}
