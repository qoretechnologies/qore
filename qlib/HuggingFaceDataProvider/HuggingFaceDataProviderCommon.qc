# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore HuggingFaceDataProvider module definition

/* HuggingFaceDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the HuggingFaceDataProvider module
public namespace HuggingFaceDataProvider {
#! The Hugging Face data provider common base class
/** Uses RestClientIo for async-capable multiplexed HTTP connections.
*/
public class HuggingFaceDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        #! The default Hugging Face URL
        const DefaultHuggingFaceUrl = "https://huggingface.co/";

        #! The default Hugging Face API path
        const DefaultHuggingFaceApiPath = "api";

        #! Constructor options
        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "Hugging Face API token",
                "short_desc": "The API token required to communicate with Hugging Face",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The Hugging Face API token used for authentication; sent as the "
                    "`Authorization: Bearer` header",
                "sensitive": True,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The REST client object to use",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the RestClientIo constructor; only used if a RestClientIo object is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "api": <DataProviderOptionInfo>{
                "display_name": "API path",
                "short_desc": "The API base path to use",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API base path to use",
                "default_value": DefaultHuggingFaceApiPath,
            },
        };

        #! The connection manager already handles closed sockets and HTTP transport errors.
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
        };

        #! Max retries
        const MaxIoRetries = 5;

        #! Max redirects to follow
        const MaxRedirects = 5;
    }

    private {
        #! The REST client object for API calls (async-capable)
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }

        if (!rest) {
            if (!copts.apikey) {
                throw "CONSTRUCTOR-ERROR", "missing 'apikey' argument for Hugging Face API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "api": copts.api,
                "apikey": copts.apikey,
            };
            rest = new HuggingFaceRestClient::HuggingFaceRestClientIo(opts);
        }
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise; a client that was given to the data provider gets the logger too, for all of its users

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the owner check, then the REST client (read once here), which gets the logger only if the caller may give it
        # to it, and the logger of the provider, which its child providers get: all or nothing
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "models": True,
            "datasets": True,
            "spaces": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "models": return getReferenceModels();
            case "datasets": return getReferenceDatasets();
            case "spaces": return getReferenceSpaces();
        }
    }

    #! Returns available models for reference data dropdowns
    private *list<hash<AllowedValueInfo>> getReferenceModels() {
        list<hash<AllowedValueInfo>> rv;
        try {
            foreach hash<auto> model in (doRestCommand("GET",
                    "models?limit=50&sort=downloads&direction=-1").body) {
                string display = model.id;
                if (model.pipeline_tag) {
                    display = sprintf("%s (%s)", model.id, model.pipeline_tag);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": display,
                    "desc": display,
                    "value": string(model.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceModels: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available datasets for reference data dropdowns
    /** @param client the client for the request, if not the data provider's own
    */
    private *list<hash<AllowedValueInfo>> getReferenceDatasets(*RestClientIo::RestClientIo client) {
        list<hash<AllowedValueInfo>> rv;
        try {
            foreach hash<auto> dataset in (doRestCommand("GET",
                    "datasets?limit=50&sort=downloads&direction=-1", NOTHING, NOTHING, client).body) {
                string display = dataset.id;
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": display,
                    "desc": display,
                    "value": string(dataset.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceDatasets: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available spaces for reference data dropdowns
    /** @param client the client for the request, if not the data provider's own
    */
    private *list<hash<AllowedValueInfo>> getReferenceSpaces(*RestClientIo::RestClientIo client) {
        list<hash<AllowedValueInfo>> rv;
        try {
            foreach hash<auto> space in (doRestCommand("GET",
                    "spaces?limit=50&sort=likes&direction=-1", NOTHING, NOTHING, client).body) {
                string display = space.id;
                if (space.sdk) {
                    display = sprintf("%s (%s)", space.id, space.sdk);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": display,
                    "desc": display,
                    "value": string(space.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceSpaces: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Builds the delete body, splitting repo_id into name and organization
    static hash<auto> makeDeleteBody(string type, string repo_id) {
        hash<auto> body = {"type": type};
        int slash = repo_id.find("/");
        if (slash >= 0) {
            body.organization = repo_id.substr(0, slash);
            body.name = repo_id.substr(slash + 1);
        } else {
            body.name = repo_id;
        }
        return body;
    }

    #! Makes a REST call and returns the response; handles redirects, rate limits, and I/O errors
    /** @param method the HTTP method
        @param path the request path
        @param body the request body
        @param hdr additional request headers
        @param client the client for the request and its retries, if not the data provider's own
    */
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr,
            *RestClientIo::RestClientIo client) {
        if (!client) {
            client = rest;
        }
        bool write = method =~ /^(POST|PUT|PATCH|DELETE)$/i;
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y body: %s", method, http_mask_url(path), http_get_value_summary(body));
                }
                if (write) {
                    # The inference endpoint and callers can supply a generic client. Stop its redirect follower
                    # as well, even when the caller normally asks to receive errors as responses.
                    return client.restDoRequestWithOptions(method, path, body, hdr,
                        {"redirect_passthru": True, "error_passthru": False, "isolate_remote_errors": True});
                }
                return method.upr() == "GET" ? client.restGet(path, hdr) : client.restDoRequest(method, path, body, hdr);
            } catch (hash<ExceptionInfo> ex) {
                if (write && ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code >= 300
                        && ex.arg.status_code < 400) {
                    throw "REST-RESPONSE-ERROR", sprintf("HTTP %d redirect refused. The app may have acted.",
                        ex.arg.status_code), {"status_code": ex.arg.status_code};
                }
                *string redirect_path;
                if (retry(method, ex, \retries, \redirect_path)) {
                    if (redirect_path) {
                        path = redirect_path;
                    }
                    continue;
                }
                rethrow ex.err, sprintf("%s (request path: %y)", ex.desc,
                    get_exception_arg_hash(ex.arg).request_path ?? path), ex.arg;
            }
        }
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(string method, hash<ExceptionInfo> ex, reference<int> retries,
            reference<*string> redirect_path) {
        # A bare TLS error can occur after submission. Only an explicit false proves the write never left.
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                && (method =~ /^(GET|HEAD|PUT|DELETE)$/i || get_exception_arg_hash(ex.arg).request_sent === False)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        # follow redirects (301, 302, 307, 308)
        if (ex.err == "REST-RESPONSE-ERROR" && (ex.arg.status_code >= 301 && ex.arg.status_code <= 308)
                && ex.arg.headers.location) {
            if (++retries == MaxRedirects) {
                LoggerWrapper::error("Maximum redirects exceeded (%d)", retries);
                return False;
            }
            redirect_path = ex.arg.headers.location;
            debug("Following redirect to %y", mask_diagnostic_url(redirect_path));
            return True;
        }
        # retry on rate limit (429), unless retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429
                && !DataProviderRetryUtil::retriesSuppressed()) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            # use retry-after header if available
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : (1 << retries);
            warn("Rate limited (429); waiting %d second(s) before retry %d", wait_secs, retries);
            sleep(wait_secs);
            return True;
        }
        return False;
    }
}
}
