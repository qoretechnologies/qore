# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore EasyPostDataProvider module definition

/*  EasyPostDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the EasyPostDataProvider module
public namespace EasyPostDataProvider {

#! Base class for EasyPost data providers (uses async RestClientIo)
public class EasyPostDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for EasyPost data providers
        const BaseConstructorOptions = {
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The async REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The async `RestClientIo` REST client object to use for API calls",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "Options for creating an EasyPost REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options for creating an EasyPost REST client if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "EasyPost API key",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The EasyPost API key for authentication (used as Basic Auth username)",
                "sensitive": True,
                "preselected": True,
            },
        };

        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;

        #! The longest wait before a rate-limited request is made again that is taken from the server's
        #! \c Retry-After header; a longer time is not honored (see @ref DefaultRateLimitWait)
        const MaxRateLimitWait = 60s;

        #! The wait before a rate-limited request is made again if the server gives no time from 1 to 60 seconds
        const DefaultRateLimitWait = 5s;
    }

    private {
        #! The REST client object for API calls (async-capable)
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with an async REST client
    constructor(*RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        } else {
            hash<auto> client_opts = copts.restclient_options ?? {};
            if (copts.apikey) {
                client_opts.apikey = copts.apikey;
            }
            rest = new EasyPostRestClient::EasyPostRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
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

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (!exists val) {
                continue;
            }
            if (val.typeCode() == NT_LIST) {
                foreach auto v in (val) {
                    parts += sprintf("%s[]=%s", key, encode_url(string(v), True));
                }
            } else if (val.typeCode() == NT_BOOLEAN) {
                parts += sprintf("%s=%s", key, val ? "true" : "false");
            } else {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Makes a GET request to the EasyPost API
    auto doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request with a wrapped body (e.g. {"address": {...}})
    auto doPostWrapped(string path, string wrapper_key, *hash<auto> inner, *hash<auto> extra) {
        hash<auto!> body = {wrapper_key: inner ?? {}};
        if (extra) {
            body += extra;
        }
        return doRestRequest("POST", path, body);
    }

    #! Makes a POST request to the EasyPost API
    auto doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the EasyPost API
    auto doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a PATCH request with a wrapped body
    auto doPatchWrapped(string path, string wrapper_key, *hash<auto> inner, *hash<auto> extra) {
        hash<auto!> body = {wrapper_key: inner ?? {}};
        if (extra) {
            body += extra;
        }
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a PATCH request to the EasyPost API
    auto doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the EasyPost API
    auto doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Makes a REST request and returns the JSON body
    /** @throw EASYPOST-API-ERROR the request failed; what stops the calling code (a cancellation of the thread or a
        reached limit of a sandbox, for example) is raised as it is
    */
    private auto doRestRequest(string method, string path, auto body = NOTHING) {
        try {
            return doRestRequestIntern(method, path, body);
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                rethrow;
            }
            throw "EASYPOST-API-ERROR", buildApiErrorDesc(ex, path), buildApiErrorArg(ex, path);
        }
    }

    #! Makes a REST request, again if it makes sense, and returns the JSON body; errors are those of the REST client
    /** @param method the HTTP method
        @param path the path of the request
        @param body the body of the request
        @param resend if @ref False, the request is not made again after a transport error: EasyPost can have processed
        it, so that a second one would create a second object
    */
    private auto doRestRequestIntern(string method, string path, auto body = NOTHING, bool resend = True) {
        int retries = 0;
        while (True) {
            try {
                hash<auto> response;
                switch (method.upr()) {
                    case "GET":
                        response = rest.restGet(path);
                        break;
                    case "POST":
                        response = rest.restPost(path, body);
                        break;
                    case "PUT":
                        response = rest.restPut(path, body);
                        break;
                    case "PATCH":
                        response = rest.restPatch(path, body);
                        break;
                    case "DELETE":
                        response = rest.restDel(path);
                        break;
                    default:
                        response = rest.restDoRequest(method, path, body);
                }
                return response.body;
            } catch (hash<ExceptionInfo> ex) {
                if ((resend || !DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet))
                    && retry(ex, \retries, method)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Builds a descriptive error message from an EasyPost API exception
    private string buildApiErrorDesc(hash<ExceptionInfo> ex, string path) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body,
            ("error.message", "error", "message"));
        if (msg.val()) {
            *string code = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body,
                ("error.code", "code"));
            if (code.val()) {
                desc = sprintf("%s: %s (code: %s)", desc, msg, code);
            } else {
                desc = sprintf("%s: %s", desc, msg);
            }
        }
        return sprintf("%s (path: %y)", desc, arg.request_path ?? path);
    }

    #! Builds the exception arg hash for an EasyPost API error
    private hash<auto> buildApiErrorArg(hash<ExceptionInfo> ex, string path) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        hash<auto> rv = {
            "status": arg.status_code,
            "path": arg.request_path ?? path,
        };
        auto err = arg.body.error;
        if (err.typeCode() == NT_HASH) {
            rv.code = err.code;
            rv.message = err.message;
            rv.field_errors = err.errors;
        }
        return rv;
    }

    #! Returns True if the error indicates that the operation should be retried
    /** A transport error in @ref RetrySet is retried at once.  A rate-limited request (HTTP 429) is retried after
        the time given by the server's \c Retry-After header in seconds, if it is from 1 second to
        @ref MaxRateLimitWait, and after @ref DefaultRateLimitWait otherwise (see @ref waitForRateLimit()).  A request
        is made at most @ref MaxIoRetries times.  Nothing is retried, and there is no wait, while
        @ref DataProvider::DataProviderRetryUtil::retriesSuppressed() "retries are suppressed".
    */
    private bool retry(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            if (++retries == MaxIoRetries) {
                return False;
            }
            return True;
        }
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            if (++retries == MaxIoRetries) {
                return False;
            }
            *string retry_after = ex.arg.headers."retry-after";
            date delay = DefaultRateLimitWait;
            if (retry_after.val()) {
                # compared as seconds, so that a huge number cannot overflow a date
                int secs = retry_after.toInt();
                if (secs >= 1 && secs <= get_duration_seconds(MaxRateLimitWait)) {
                    delay = seconds(secs);
                }
            }
            waitForRateLimit(delay);
            return True;
        }
        return False;
    }

    #! Waits before a rate-limited request is made again
    /** Called by @ref retry() after a rate-limited response (HTTP 429) before the request is made again; not called
        while @ref DataProvider::DataProviderRetryUtil::retriesSuppressed() "retries are suppressed".  A subclass can
        override it, for example a test that records the waits instead of waiting.

        @param delay the time to wait; at most @ref MaxRateLimitWait
    */
    private waitForRateLimit(date delay) {
        usleep(delay);
    }

    #! Cursor-based pagination helper
    /** Repeatedly GETs the path, using the last record's id as the after_id query param.
        Stops when has_more is False or the page is empty.
    */
    list<hash<auto>> paginate(string path, string result_key, *hash<auto> params, *int limit) {
        list<hash<auto>> results = ();
        # "auto!": a caller's literal params may be narrowed, e.g. to hash<string, int> for {"limit": 10},
        # and adding the string "after_id" key would then raise RUNTIME-TYPE-ERROR
        hash<auto!> qparams = params ?? {};
        while (True) {
            auto response = doGet(path, qparams);
            *list<auto> page = response{result_key};
            if (!page) {
                break;
            }
            results += page;
            if (limit && results.size() >= limit) {
                results = results[0..limit - 1];
                break;
            }
            # has_more is the canonical signal; some endpoints don't return it
            if (response.has_more === False) {
                break;
            }
            *string last_id = page[page.size() - 1].id;
            if (!last_id) {
                break;
            }
            qparams.after_id = last_id;
            # Some endpoints page by `before_id` (descending). Default to after_id.
        }
        return results;
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "carrier_accounts": True,
            "carrier_names": True,
            "carrier_types": True,
            "webhooks": True,
            "shipments": True,
            "pickups": True,
            "batches": True,
            "addresses": True,
            "insurances": True,
            "trackers": True,
            "refunds": True,
            "events": True,
            "event_payloads": True,
            "pickup_carriers": True,
            "order_carriers": True,
        };
    }

    #! Returns reference data of the given kind
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "carrier_accounts": return getReferenceCarrierAccounts();
            case "carrier_names": return getReferenceCarrierNames();
            case "carrier_types": return getReferenceCarrierTypes();
            case "webhooks": return getReferenceWebhooks();
            case "shipments": return getReferenceShipments();
            case "pickups": return getReferencePickups();
            case "batches": return getReferenceBatches();
            case "addresses": return getReferenceAddresses();
            case "insurances": return getReferenceInsurances();
            case "trackers": return getReferenceTrackers();
            case "refunds": return getReferenceRefunds();
            case "events": return getReferenceEvents();
            case "event_payloads": return getReferenceEventPayloads(action_opts);
            case "pickup_carriers": return getReferencePickupCarriers(action_opts);
            case "order_carriers": return getReferenceOrderCarriers(action_opts);
        }
    }

    #! Fetches the live <tt>/carrier_types</tt> list from EasyPost (returns NOTHING on error or no client)
    *list<hash<auto>> fetchCarrierTypes() {
        if (!rest) {
            return;
        }
        try {
            auto response = doGet("carrier_types");
            return response.typeCode() == NT_LIST ? response : ();
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
    }

    #! Returns available carrier names (the <tt>readable</tt> form, e.g. <tt>UPS</tt>) as reference data
    /** Distinct from <tt>carrier_types</tt> which returns the account-class name (e.g. <tt>UpsAccount</tt>).
        Use this when an API field expects the carrier *name* string used on shipments/trackers. */
    private *list<hash<AllowedValueInfo>> getReferenceCarrierNames() {
        list<hash<AllowedValueInfo>> rv = ();
        *list<hash<auto>> entries = fetchCarrierTypes();
        # de-duplicate by readable name (multiple account types can share a readable, e.g. UPS variants)
        hash<string, bool> seen = {};
        foreach hash<auto> ct in (entries) {
            *string readable = ct.readable;
            if (!readable || seen{readable}) {
                continue;
            }
            seen{readable} = True;
            rv += <AllowedValueInfo>{
                "value": readable,
                "display_name": readable,
                "short_desc": readable,
                "desc": readable,
            };
        }
        return rv;
    }

    #! Returns available carrier types as reference data
    private *list<hash<AllowedValueInfo>> getReferenceCarrierTypes() {
        list<hash<AllowedValueInfo>> rv = ();
        *list<hash<auto>> entries = fetchCarrierTypes();
        foreach hash<auto> ct in (entries) {
            rv += <AllowedValueInfo>{
                "value": string(ct.type),
                "display_name": ct.readable ?? ct.type,
                "short_desc": ct.readable ?? "",
                "desc": sprintf("%s (`%s`)", ct.readable ?? ct.type, ct.type),
            };
        }
        return rv;
    }

    #! Fetches the <tt>type</tt> (e.g. <tt>UpsAccount</tt>) of a given carrier account by ID; returns NOTHING on error
    *string fetchCarrierAccountType(string carrier_account_id) {
        if (!rest) {
            return;
        }
        try {
            auto response = doGet(sprintf("carrier_accounts/%s", carrier_account_id));
            if (response.typeCode() == NT_HASH) {
                return response."type";
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore; caller will fall back to the static request type
        }
    }

    #! Builds a typed <tt>HashDataType</tt> from a carrier_types field-spec sub-hash (<tt>credentials</tt> or <tt>test_credentials</tt>)
    /** @param type_name the carrier type name (e.g. <tt>UpsAccount</tt>)
        @param specs the field-spec hash (<tt>credentials</tt> or <tt>test_credentials</tt>); each key maps to <tt>{visibility, label}</tt>

        @return a typed HashDataType, or NOTHING if the sub-hash is empty
    */
    *AbstractDataProviderType buildCarrierCredentialsType(string type_name, *hash<auto> specs) {
        if (!specs) {
            return;
        }
        hash<string, AbstractDataField> fields = {};
        foreach string fname in (keys specs) {
            hash<auto> spec = specs{fname};
            string visibility = spec.visibility ?? "visible";
            bool sensitive = visibility == "password" || fname =~ /password|secret|key/i;
            string label = spec.label.val() ? spec.label : fname;
            fields{fname} = new QoreDataField({
                "name": fname,
                "display_name": label,
                "short_desc": label,
                "desc": sprintf("%s (visibility: `%s`)", label, visibility),
                "type": SoftStringOrNothingType,
                "sensitive": sensitive,
            });
        }
        return new HashDataType(sprintf("EasyPost%sCredentials", type_name), fields);
    }

    #! Returns available carrier accounts as reference data
    private *list<hash<AllowedValueInfo>> getReferenceCarrierAccounts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("carrier_accounts");
            list<auto> entries = response.typeCode() == NT_LIST ? response : (response.carrier_accounts ?? ());
            foreach hash<auto> ca in (entries) {
                string display_name = ca.description.val() ? ca.description : (ca.type ?? ca.id);
                rv += <AllowedValueInfo>{
                    "value": string(ca.id),
                    "display_name": display_name,
                    "short_desc": ca.type ?? "",
                    "desc": sprintf("%s (%s)", display_name, ca.type ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available webhooks as reference data
    private *list<hash<AllowedValueInfo>> getReferenceWebhooks() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("webhooks");
            list<auto> entries = response.webhooks ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> wh in (entries) {
                string display_name = wh.url ?? wh.id;
                rv += <AllowedValueInfo>{
                    "value": string(wh.id),
                    "display_name": display_name,
                    "short_desc": wh.mode ?? "",
                    "desc": sprintf("%s (%s)", display_name, wh.mode ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available shipments as reference data
    private *list<hash<AllowedValueInfo>> getReferenceShipments() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("shipments", {"page_size": MaxPageSize});
            list<auto> entries = response.shipments ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> shp in (entries) {
                string display_name = shp.tracking_code.val() ? shp.tracking_code : shp.id;
                rv += <AllowedValueInfo>{
                    "value": string(shp.id),
                    "display_name": display_name,
                    "short_desc": shp.status ?? "",
                    "desc": sprintf("%s (%s)", display_name, shp.status ?? "draft"),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available pickups as reference data
    private *list<hash<AllowedValueInfo>> getReferencePickups() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("pickups", {"page_size": MaxPageSize});
            list<auto> entries = response.pickups ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> pkp in (entries) {
                string display_name = pkp.reference.val() ? pkp.reference : pkp.id;
                rv += <AllowedValueInfo>{
                    "value": string(pkp.id),
                    "display_name": display_name,
                    "short_desc": pkp.status ?? "",
                    "desc": sprintf("%s (%s)", display_name, pkp.status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available batches as reference data
    private *list<hash<AllowedValueInfo>> getReferenceBatches() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("batches", {"page_size": MaxPageSize});
            list<auto> entries = response.batches ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> bch in (entries) {
                string display_name = bch.reference.val() ? bch.reference : bch.id;
                rv += <AllowedValueInfo>{
                    "value": string(bch.id),
                    "display_name": display_name,
                    "short_desc": bch.state ?? "",
                    "desc": sprintf("%s (%s)", display_name, bch.state ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available addresses as reference data
    private *list<hash<AllowedValueInfo>> getReferenceAddresses() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("addresses", {"page_size": MaxPageSize});
            list<auto> entries = response.addresses ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> adr in (entries) {
                string display_name;
                if (adr.name.val()) {
                    display_name = adr.name;
                } else if (adr.company.val()) {
                    display_name = adr.company;
                } else if (adr.street1.val()) {
                    display_name = adr.street1;
                } else {
                    display_name = adr.id;
                }
                string desc_short = sprintf("%s, %s %s",
                    adr.city ?? "",
                    adr.state ?? "",
                    adr.country ?? "");
                rv += <AllowedValueInfo>{
                    "value": string(adr.id),
                    "display_name": display_name,
                    "short_desc": desc_short,
                    "desc": sprintf("%s (%s)", display_name, desc_short),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available insurance records as reference data
    private *list<hash<AllowedValueInfo>> getReferenceInsurances() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("insurances", {"page_size": MaxPageSize});
            list<auto> entries = response.insurances ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> ins in (entries) {
                string display_name = ins.tracking_code.val() ? ins.tracking_code : ins.id;
                rv += <AllowedValueInfo>{
                    "value": string(ins.id),
                    "display_name": display_name,
                    "short_desc": ins.status ?? "",
                    "desc": sprintf("%s (%s)", display_name, ins.status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available trackers as reference data
    private *list<hash<AllowedValueInfo>> getReferenceTrackers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("trackers", {"page_size": MaxPageSize});
            list<auto> entries = response.trackers ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> trk in (entries) {
                string display_name = trk.tracking_code.val() ? trk.tracking_code : trk.id;
                rv += <AllowedValueInfo>{
                    "value": string(trk.id),
                    "display_name": display_name,
                    "short_desc": trk.status ?? "",
                    "desc": sprintf("%s (%s, %s)", display_name, trk.carrier ?? "", trk.status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available refunds as reference data
    private *list<hash<AllowedValueInfo>> getReferenceRefunds() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("refunds", {"page_size": MaxPageSize});
            list<auto> entries = response.refunds ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> rfn in (entries) {
                string display_name = rfn.tracking_code.val() ? rfn.tracking_code : rfn.id;
                rv += <AllowedValueInfo>{
                    "value": string(rfn.id),
                    "display_name": display_name,
                    "short_desc": rfn.status ?? "",
                    "desc": sprintf("%s (%s, %s)", display_name, rfn.carrier ?? "", rfn.status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns available events as reference data
    private *list<hash<AllowedValueInfo>> getReferenceEvents() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("events", {"page_size": MaxPageSize});
            list<auto> entries = response.events ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> evt in (entries) {
                string display_name = sprintf("%s [%s]", evt.description ?? evt.id, evt.id);
                rv += <AllowedValueInfo>{
                    "value": string(evt.id),
                    "display_name": display_name,
                    "short_desc": evt.description ?? "",
                    "desc": sprintf("%s (%s)", display_name, evt.status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns event payloads scoped to an event_id passed in action_opts
    private *list<hash<AllowedValueInfo>> getReferenceEventPayloads(*hash<auto> action_opts) {
        *string event_id = action_opts.event_id;
        if (!event_id.val()) {
            return ();
        }
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet(sprintf("events/%s/payloads", event_id));
            list<auto> entries = response.payloads ?? (response.typeCode() == NT_LIST ? response : ());
            foreach hash<auto> pl in (entries) {
                string display_name = sprintf("%s [%s]",
                    pl.request_url ?? pl.id,
                    pl.response_http_status ?? "");
                rv += <AllowedValueInfo>{
                    "value": string(pl.id),
                    "display_name": display_name,
                    "short_desc": sprintf("HTTP %s", pl.response_http_status ?? ""),
                    "desc": sprintf("%s status=%s", display_name, pl.response_http_status ?? ""),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns carrier names from a pickup's <tt>pickup_rates</tt> (cascades from <tt>pickup_id</tt>)
    private *list<hash<AllowedValueInfo>> getReferencePickupCarriers(*hash<auto> action_opts) {
        *string pickup_id = action_opts.pickup_id;
        if (!pickup_id.val()) {
            return ();
        }
        list<hash<AllowedValueInfo>> rv = ();
        hash<string, bool> seen = {};
        try {
            auto pickup = doGet(sprintf("pickups/%s", pickup_id));
            *list<auto> rates = pickup.pickup_rates;
            foreach hash<auto> r in (rates) {
                *string carrier = r.carrier;
                if (!carrier || seen{carrier}) {
                    continue;
                }
                seen{carrier} = True;
                rv += <AllowedValueInfo>{
                    "value": carrier,
                    "display_name": carrier,
                    "short_desc": carrier,
                    "desc": carrier,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    #! Returns carrier names from an order's <tt>rates</tt> (cascades from <tt>order_id</tt>)
    private *list<hash<AllowedValueInfo>> getReferenceOrderCarriers(*hash<auto> action_opts) {
        *string order_id = action_opts.order_id;
        if (!order_id.val()) {
            return ();
        }
        list<hash<AllowedValueInfo>> rv = ();
        hash<string, bool> seen = {};
        try {
            auto order = doGet(sprintf("orders/%s", order_id));
            *list<auto> rates = order.rates;
            foreach hash<auto> r in (rates) {
                *string carrier = r.carrier;
                if (!carrier || seen{carrier}) {
                    continue;
                }
                seen{carrier} = True;
                rv += <AllowedValueInfo>{
                    "value": carrier,
                    "display_name": carrier,
                    "short_desc": carrier,
                    "desc": carrier,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # silently ignore reference data fetch errors
        }
        return rv;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

} # namespace EasyPostDataProvider
