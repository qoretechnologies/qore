# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore PerplexityDataProvider module definition

/* PerplexityDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the PerplexityDataProvider module
public namespace PerplexityDataProvider {
#! The Perplexity data provider common base class
public class PerplexityDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "api_key": <DataProviderOptionInfo>{
                "display_name": "Perplexity API key",
                "short_desc": "The API key required to communicate with Perplexity AI servers",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API key required to communicate with Perplexity AI servers",
                "sensitive": True,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(new Type("RestClientIo::RestClientIo"), NOTHING, {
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
                "desc": "Options to the RestClient constructor; only used if a RestClient object is created for a "
                    "call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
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
        #! The REST client object for API calls
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object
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
            if (!copts.api_key) {
                throw "CONSTRUCTOR-ERROR", "missing 'api_key' argument for Perplexity API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "apikey": copts.api_key,
            };
            rest = new PerplexityRestClient::PerplexityRestClientIo(opts);
        }
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Makes a REST call and returns the response with I/O retry support
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y (%y) body: %s", method, http_mask_url(rest.getSafeUrl()), http_mask_url(path),
                        http_get_value_summary(body));
                }
                return rest.restDoRequest(method, path, body, hdr);
            } catch (hash<ExceptionInfo> ex) {
                if (retry(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, sprintf("%s (HTTP response code: %y)", ex.desc,
                    get_exception_arg_hash(ex.arg).status_code);
            }
        }
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(string method, hash<ExceptionInfo> ex, reference<int> retries) {
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                && RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        return False;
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
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}
}
