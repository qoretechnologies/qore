# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file PdfCoDataProviderBase.qc base class for PDF.co data providers

/*  PdfCoDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the PdfCoDataProvider module
public namespace PdfCoDataProvider {

#! Base class for PDF.co data providers
public class PdfCoDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
        };

        #! Base constructor options for PDF.co data providers
        const BaseConstructorOptions = {
            "pdfcorestclient": <DataProviderOptionInfo>{
                "display_name": "PDF.co REST client",
                "short_desc": "The PdfCoRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("PdfCoRestClient::PdfCoRestClientIo")),
                "desc": "The `PdfCoRestClientIo` object to use for API calls",
            },
            "pdfcorestclient_options": <DataProviderOptionInfo>{
                "display_name": "PDF.co REST client options",
                "short_desc": "Options for creating a PdfCoRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `PdfCoRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        PdfCoRestClient::PdfCoRestClientIo rest;

        #! The connection object, if applicable
        *PdfCoRestClient::PdfCoRestConnection conn;

        #! Lazily-built REST client targeting the /v2 base for v2-only endpoints
        *PdfCoRestClient::PdfCoRestClientIo rest_v2;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(PdfCoRestClient::PdfCoRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(PdfCoRestClient::PdfCoRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.pdfcorestclient) {
            rest = copts.pdfcorestclient;
        } else {
            rest = new PdfCoRestClient::PdfCoRestClientIo(copts.pdfcorestclient_options ?? {});
        }
    }

    #! Returns the REST client
    PdfCoRestClient::PdfCoRestClientIo getRestClient() {
        return rest;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership)
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the connection, if any
    *PdfCoRestClient::PdfCoRestConnection getConnection() {
        return conn;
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
        *PdfCoRestClient::PdfCoRestClientIo cur_v2 = rest_v2;
        # the owner check, then the REST clients (read once here), which get the logger only if the caller may give it
        # to them, and the logger of the provider, which its child providers get: all or nothing (qore#9623, qore#10282)
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, cur_v2,));
        if (*PdfCoRestClient::PdfCoRestClientIo after_v2 = rest_v2) {
            if (after_v2 !== cur_v2) {
                syncLazyClientLogger(after_v2);
            }
        }
    }

    #! Returns the supported reference data types for this provider
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "document_parser_templates": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "document_parser_templates":
                return getReferenceDocumentParserTemplates();
        }
    }

    #! Returns available document parser templates as reference data
    private *list<hash<AllowedValueInfo>> getReferenceDocumentParserTemplates() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("pdf/documentparser/templates");
            if (response.templates) {
                foreach hash<auto> tpl in (response.templates) {
                    string display_name = tpl.title ?? sprintf("Template %s", tpl.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": tpl.description ?? display_name,
                        "desc": sprintf("%s (ID: %s, type: %s)", display_name, tpl.id,
                            tpl.type ?? "unknown"),
                        "value": int(tpl.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Uploads file content if provided, replacing it with a temporary URL
    /** If the request contains a \c file field (FileDataType hash with \c name, \c content,
        \c mime_type), uploads the file via the \c /file/upload/base64 endpoint and replaces
        it with the returned temporary URL in the \c url field.

        @param req the request hash
        @return the modified request hash with \c file replaced by \c url
    */
    hash<auto> uploadFileIfNeeded(hash<auto> req) {
        if (req.file) {
            # the request may be narrowed (ex: hash<string, hash<string, string>>), so the URL is added in a
            # hash<auto!> local
            hash<auto!> rv = req;
            hash<auto> upload_resp = doPost("file/upload/base64", {
                "file": rv.file.content,
                "name": rv.file.name,
            });
            rv.url = upload_resp.url;
            remove rv.file;
            return rv;
        }
        return req;
    }

    #! Parses a JSON string field into a Qore data structure if needed
    /** The PDF.co API expects \c annotations, \c images, and \c fields as JSON arrays
        in the request body. When these fields are typed as strings, the REST client
        sends them as JSON string values (double-serialized). This method parses the
        JSON string into native Qore data so it serializes correctly.

        @param val the field value (string or already-parsed data)
        @return the parsed value
    */
    static auto parseJsonField(auto val) {
        if (val.typeCode() == NT_STRING) {
            return parse_json(val);
        }
        return val;
    }

    #! Removes keys with NOTHING values from each hash in a list
    /** The PDF.co API rejects \c null values for optional string fields like \c pages.
        This method strips any keys with NOTHING values from each element.

        @param items list of hash items (annotations, images, fields, etc.)
        @return the list with nil-valued keys removed from each hash
    */
    static list<auto> stripNilFields(list<auto> items) {
        list<auto> result = ();
        foreach hash<auto> item in (items) {
            hash<auto> clean;
            foreach string key in (keys item) {
                if (exists item{key}) {
                    clean{key} = item{key};
                }
            }
            result += clean;
        }
        return result;
    }

    #! Sends a POST request and waits for a pending job unless the caller requests asynchronous processing
    /** Unless asynchronous processing was requested, a job ID without result fields triggers polling
        through \c job/check regardless of the initial status.

        @param path the API path (relative to /v1)
        @param body the request body
        @param replay_safe whether the request can safely be repeated, false by default
        @return the response body

        @throw PDFCO-API-ERROR if the response indicates an error
        @throw PDFCO-JOB-TIMEOUT if the job is still working after the last poll
        @throw PDFCO-JOB-FAILED if polling reports failure, an aborted job or an unexpected status
    */
    hash<auto> doPost(string path, *hash<auto> body, bool replay_safe = False) {
        hash<auto> response = doRestRequestWith(rest, "POST", path, body, replay_safe);
        return body."async" ? response.body : waitForJobIfNeeded(response).body;
    }

    #! Sends a conversion and validates the result outside the retry loop
    /** @param path the conversion endpoint
        @param body the conversion parameters
        @return the file result, inline output or asynchronous job acknowledgement
        @throw PDFCO-API-ERROR the API reported an error or returned no usable output or job acknowledgement
        @throw PDFCO-JOB-TIMEOUT if the job is still working after the last poll
        @throw PDFCO-JOB-FAILED if polling reports failure, an aborted job or an unexpected status
    */
    private hash<auto> doConversion(string path, hash<auto> body) {
        hash<auto> response = doRestRequestWith(rest, "POST", path, body);
        if (!body."async") {
            response = waitForJobIfNeeded(response);
        }
        hash<auto> result = response.body;
        if (body."async" && result.jobId.typeCode() == NT_STRING && result.jobId =~ /\S/) {
            return result;
        }
        # Inline text and structured results do not require a download.
        if (body."inline" && (result.body.typeCode() == NT_STRING
                || ((result.body.typeCode() == NT_HASH || result.body.typeCode() == NT_LIST)
                    && result.body.size()))) {
            return result;
        }
        int count = 0;
        if (exists result.urls) {
            if (result.urls.typeCode() == NT_LIST && result.urls.size()) {
                count = result.urls.size();
                if (!(select result.urls, !PdfCoDataProviderBase::isOutputUrl($1))) {
                    return result;
                }
            }
        } else if (exists result.url) {
            count = 1;
            if (PdfCoDataProviderBase::isOutputUrl(result.url)) {
                return result;
            }
        }
        throw "PDFCO-API-ERROR", sprintf("HTTP %d returned no usable file result (file count %d). The conversion "
            "may have completed and you may have been charged.", response.status_code, count),
            {"status_code": response.status_code, "file_count": count};
    }

    private static bool isOutputUrl(auto value) {
        return value.typeCode() == NT_STRING && value =~ /^https?:\/\/[^\/\s?#]+(?:[\/?#][^\s]*)?$/i;
    }

    #! Makes a POST request to a PDF.co \c /v2 endpoint
    /** PDF.co's primary REST client targets \c /v1; the \c /v2 base hosts only a
        handful of newer endpoints (e.g. \c pdf/compress). This helper lazily builds
        a sibling REST client rooted at \c /v2 with the same configuration and API key.

        @param path the API path (relative to /v2, without leading slash)
        @param body the request body
        @return the response body

        @throw PDFCO-API-ERROR if the response indicates an error
        @throw PDFCO-JOB-TIMEOUT if the job is still working after the last poll
        @throw PDFCO-JOB-FAILED if polling reports failure, an aborted job or an unexpected status
    */
    hash<auto> doPostV2(string path, *hash<auto> body) {
        PdfCoRestClient::PdfCoRestClientIo v2 = getRestClientV2();
        hash<auto> response = doRestRequestWith(v2, "POST", path, body);
        return body."async" ? response.body : waitForJobIfNeeded(response).body;
    }

    #! Returns (lazily creating) a REST client whose base URL targets PDF.co \c /v2
    private PdfCoRestClient::PdfCoRestClientIo getRestClientV2() {
        if (rest_v2) {
            return rest_v2;
        }
        string v1_url = rest.getUrl();
        string v2_url = regex_subst(v1_url, "/v1$", "/v2");
        if (v2_url == v1_url) {
            v2_url += (v1_url =~ /\/$/ ? "v2" : "/v2");
        }
        # the copy keeps the configuration of the v1 client, including the API key, and shares its connection manager
        PdfCoRestClient::PdfCoRestClientIo v2 = cast<PdfCoRestClient::PdfCoRestClientIo>(rest.copyWithUrl(v2_url));
        rest_v2 = v2;
        syncLazyClientLogger(v2, rest, True);
        return v2;
    }

    #! Makes a GET request to the PDF.co API
    /** @param path the API path (relative to /v1)
        @return the response body

        @throw PDFCO-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path) {
        return doRestRequest("GET", path);
    }

    #! Polls job/check if the response has a jobId but no result data
    /** PDF.co may return a \c jobId with \c status \c 200 but no result data when
        processing takes too long. This method detects incomplete responses and polls
        \c job/check until the job completes.

        @param response the initial HTTP response
        @return the original response if no polling was needed, otherwise the successful poll response

        @throw PDFCO-JOB-TIMEOUT if the job does not complete within the polling limit
        @throw PDFCO-JOB-FAILED if the job fails, is aborted or returns an unexpected status
    */
    private hash<auto> waitForJobIfNeeded(hash<auto> response) {
        hash<auto> resp = response.body;
        if (!resp.jobId) {
            return response;
        }
        # If the response already contains result data, no polling needed
        if (exists resp.body || exists resp.url || exists resp.urls
                || exists resp.info || exists resp.barcodes) {
            return response;
        }
        int attempts = 0;
        while (attempts < MaxJobPollAttempts) {
            ++attempts;
            sleep(JobPollInterval);
            hash<auto> poll = doRestRequestWith(rest, "POST", "job/check", {"jobId": resp.jobId}, True);
            hash<auto> check = poll.body;
            switch (check.status) {
                case "success":
                    return poll;
                case "working":
                    continue;
                case "failed":
                case "aborted":
                    throw "PDFCO-JOB-FAILED", check.message ?? sprintf("Job %s %s",
                        resp.jobId, check.status), check;
                default:
                    throw "PDFCO-JOB-FAILED", sprintf("unexpected job status: %y for job %s",
                        check.status, resp.jobId), check;
            }
        }
        throw "PDFCO-JOB-TIMEOUT", sprintf("job %s did not complete after %d polling attempts",
            resp.jobId, MaxJobPollAttempts);
    }

    #! Makes a REST request with retry handling on the primary v1 client
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body hash

        @throw PDFCO-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        return doRestRequestWith(rest, method, path, body).body;
    }

    #! Makes a REST request against the supplied client with retry handling
    /** @param client the REST client to use
        @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param replay_safe whether the request can safely be repeated, false by default
        @return the HTTP response with a hash body

        @throw PDFCO-ERROR if the HTTP method is unsupported
        @throw PDFCO-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequestWith(PdfCoRestClient::PdfCoRestClientIo client, string method,
            string path, auto body = NOTHING, bool replay_safe = False) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "PDFCO-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = client.restDoRequest(method, path, send_body ? body : NOTHING);

                checkResponse(response);
                if (!exists response.body || response.body.typeCode() != NT_HASH) {
                    return {"body": {}, "status_code": response.status_code};
                }
                return response;
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries, replay_safe)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries,
            bool replay_safe = False) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex, replay_safe)) {
            return False;
        }
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            ++retries;
            DataProviderRetryUtil::waitTransportRetry(pow(2, retries));
            return True;
        }
        # Retry on rate limit errors (HTTP 429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            ++retries;
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : 5;
            if (wait_secs < 1 || wait_secs > 60) {
                wait_secs = 5;
            }
            sleep(wait_secs * 1000ms);
            return True;
        }
        return False;
    }

    #! Checks the PDF.co API response for errors
    /** @param response the API response hash

        PDF.co returns \c "error": \c True when an operation fails, with error details
        in the \c "message" field.

        @throw PDFCO-API-ERROR if the response contains errors
    */
    private checkResponse(hash<auto> response) {
        if (response.body.typeCode() == NT_HASH && response.body.error == True) {
            string err_msg = response.body.message ?? "Unknown API error";
            throw "PDFCO-API-ERROR", err_msg, response.body;
        }
    }
}

} # namespace PdfCoDataProvider
