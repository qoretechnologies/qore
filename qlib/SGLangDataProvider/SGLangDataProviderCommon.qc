# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SGLangDataProvider module definition

/* SGLangDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SGLangDataProvider module
public namespace SGLangDataProvider {
#! The SGLang data provider common base class
/** Uses RestClientIo for async-capable multiplexed HTTP connections.

    The \c model option is required — SGLang serves exactly one model per
    instance and the connection must know which model is served.
*/
public class SGLangDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        #! The default SGLang server URL
        const DefaultSGLangUrl = "http://localhost:30000";

        #! The default OpenAI-compatible API version segment
        const DefaultSGLangApiVersion = "v1";

        #! Constructor options
        const ConstructorOptions = {
            "model": <DataProviderOptionInfo>{
                "display_name": "Model name",
                "short_desc": "Name of the model served by the target SGLang instance",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The model served by the target SGLang instance.  SGLang serves exactly "
                    "one model per server, so this option is required; it is forwarded to the "
                    "REST client and exposed at runtime.",
                "required": True,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "SGLang API key",
                "short_desc": "Optional API key for SGLang servers with authentication enabled",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "API key for SGLang deployments that enable authentication; sent as the "
                    "`Authorization: Bearer` header.  Local deployments typically do not require "
                    "a key.",
                "sensitive": True,
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "Server URL",
                "short_desc": "The URL of the SGLang server",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The URL of the target SGLang server.",
                "default_value": DefaultSGLangUrl,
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
                "desc": "Options to the RestClientIo constructor; only used if a RestClientIo "
                    "object is created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "api": <DataProviderOptionInfo>{
                "display_name": "OpenAI-compatible API version",
                "short_desc": "OpenAI-compatible API version segment",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The OpenAI-compatible API version segment used for `/v1/*` routing.",
                "default_value": DefaultSGLangApiVersion,
            },
        };

        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;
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
            if (!copts.model.val()) {
                throw "CONSTRUCTOR-ERROR",
                    "missing required 'model' argument for SGLang API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "url": copts.url,
                "api": copts.api,
                "model": copts.model,
            };
            if (copts.apikey.val()) {
                opts.apikey = copts.apikey;
            }
            rest = new SGLangRestClient::SGLangRestClientIo(opts);
        }
    }

    #! Makes a REST call below the API root and returns the response; handles rate limit and I/O errors
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        return doRestTarget(method, <RestClient::RestRequestTarget>{"path": path}, body, hdr);
    }

    #! Calls an endpoint of SGLang's native API, which is at the root of the server and not below \c /v1
    private hash<auto> doNativeCommand(string method, string endpoint, auto body, *hash<auto> hdr) {
        return doRestTarget(method, SGLangRestClient::SGLangRestClientBase::getNativeTarget(rest, endpoint), body,
            hdr);
    }

    #! Makes a REST call and returns the response; handles rate limit and I/O errors
    private:internal hash<auto> doRestTarget(string method, hash<RestClient::RestRequestTarget> target, auto body,
            *hash<auto> hdr) {
        string path = target.path;
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y body: %s", method, http_mask_url(path), http_get_value_summary(body));
                }
                return rest.restDoRequestTarget(method, target, body, hdr);
            } catch (hash<ExceptionInfo> ex) {
                if (retry(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, sprintf("%s (request path: %y)", ex.desc,
                    get_exception_arg_hash(ex.arg).request_path ?? path), ex.arg;
            }
        }
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(string method, hash<ExceptionInfo> ex, reference<int> retries) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        # retry on I/O errors
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        # retry on rate limit (429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : (1 << retries);
            warn("Rate limited (429); waiting %d second(s) before retry %d", wait_secs, retries);
            sleep(wait_secs);
            return True;
        }
        return False;
    }

    #! Returns the model name configured on the underlying REST client
    string getModel() {
        if (rest && rest instanceof SGLangRestClient::SGLangRestClientBase) {
            return cast<SGLangRestClient::SGLangRestClientBase>(rest).getModel();
        }
        throw "SGLANG-CONFIG-ERROR", "no SGLang REST client is configured";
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
}
}
