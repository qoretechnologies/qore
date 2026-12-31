# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpenApi3RequestDataProvider module definition

/* OpenApi3RequestDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OpenApi3DataProvider module
public namespace OpenApi3DataProvider {
# Preserves raw string parameter values across AbstractDataProvider::doRequest() type coercion (qore#9982)
thread_local *list<*hash<string, auto>> oa3_raw_req_stack;

#! The OpenAPI 3 request data provider class; one instance per REST operation
public class OpenApi3RequestDataProvider inherits OpenApi3DataProviderBase {
    public {
        #! The current URI path
        string uri_path;

        #! The URI needs dynamic resolution
        bool resolve_uri;

        #! The path item object for the operation
        PathItemObject pio;

        #! The operation object
        OperationObject op;

        #! The request type
        AbstractDataProviderType request_type;

        #! The response type
        AbstractDataProviderType response_type;

        #! The success response code, if any
        string success_response;

        #! Any headers to return in the response
        *list<string> response_headers;

        #! If the request supports a list of hashes in the response and therefore the record API
        *hash<string, AbstractDataField> record_type;
    }

    private {
        #! Disable checking the request type
        bool disable_request_type_check;

        #! The path parameters that a request gives in its \c path field, as the URI path leaves them open
        /** They are the path parameters of the operation whose segment of the URI path is the template segment
            itself (\c "{id}"), or the wildcard \c "*" of the data provider's path for a segment that is just a
            template (\c "/orders/*" for \c "/orders/{id}")
        */
        *hash<string, bool> request_path_params;
    }

    #! Creates the object from the arguments
    constructor(OpenApi3Schema schema, *AbstractRestClient rest, string uri_path, PathItemObject pio,
            OperationObject op) : OpenApi3DataProviderBase(rest) {
        self.schema = schema;
        self.uri_path = uri_path;
        self.pio := pio;
        self.op := op;

        resolve_uri = valueNeedsResolution(uri_path);
        if (!resolve_uri) {
            setupPathParams();
        }

        # check for any successful response data structure
        foreach hash<auto> i in (op.responses.responses.pairIterator()) {
            if (i.key =~ /^2/ && i.value) {
                success_response = i.key;
                break;
            }
        }

        # eagerly derive the record type so that getStaticInfoImpl() can report
        # has_record correctly on the first call (hasRecord() reads the static
        # info before getRecordType() is called)
        # a provider that a sandboxed caller creates does not keep a type that it built for the callers that it is
        # shared with (qore#7104); getRecordTypeImpl() builds it for them
        if (DataProvider::mayRegisterShared()) {
            *hash<string, AbstractDataField> rt = getRecordTypeIntern();
            if (prepareCachedType(rt)) {
                record_type = rt;
            }
        }
    }

    #! Copies the object without its cached request, response, or record types
    /** A copy of a shared provider is an ordinary unshared object (qore#7667); resetting the guarded caches
        ensures the copy rebuilds its own caches rather than keeping shared state.
    */
    copy() {
        remove request_type;
        remove response_type;
        remove response_headers;
        remove record_type;
        if (schema && !schema.isTypeBuildActive() && DataProvider::mayRegisterShared()) {
            *hash<string, AbstractDataField> rt = getRecordTypeIntern();
            if (prepareCachedType(rt)) {
                record_type = rt;
            }
        }
    }

    #! Finds the path parameters that the URI path leaves open, and gives their segments the template's form
    /** A segment of the data provider's path that is the wildcard \c "*", where the operation's path has a segment
        that is just a template (\c "{id}"), is replaced with that segment, so that a request can give its value
    */
    private setupPathParams() {
        list<string> tsegs = OpenApi3::PathComponent::splitPath(op.path);
        list<string> usegs = OpenApi3::PathComponent::splitPath(uri_path);
        if (tsegs.size() != usegs.size()) {
            return;
        }
        bool changed;
        foreach string tseg in (tsegs) {
            if (index(tseg, "{") < 0) {
                continue;
            }
            int i = $#;
            if (usegs[i] == "*" && tseg =~ /^\{[^{}]+\}$/) {
                usegs[i] = tseg;
                changed = True;
            }
            if (usegs[i] != tseg) {
                continue;
            }
            foreach string name in (tseg =~ x/\{([^{}]+)\}/g) {
                *ParameterObject param = op.parameters{name} ?? pio.parameters{name};
                if (param && param.inLoc == "path") {
                    request_path_params{name} = True;
                }
            }
        }
        if (changed) {
            uri_path = usegs.join("/");
        }
    }

    #! Returns the data provider name
    string getName() {
        return op.method.upr();
    }

    #! Returns the OpenAPI 3 operation object
    OperationObject getOperation() {
        return op;
    }

    #! Returns the data provider description
    *string getDesc() {
        string url = rest ? rest.getSafeUrl() : "(no REST client)";
        return sprintf("OpenAPI 3 data provider for URL `%s`, URI path `%s`, and HTTP method `%s`.\n\n"
            "## Summary\n\n%s\n\n## Description\n\n%s",
            url, uri_path, op.method.upr(), op.summary, op.desc);
    }

    #! Returns data provider info
    hash<DataProviderInfo> getInfo() {
        hash<DataProviderInfo> rv({
            "name": getName(),
        });
        rv += getStaticInfoImpl();
        return rv;
    }

    #! Disable the request type check
    disableRequestTypeCheck() {
        disable_request_type_check = True;
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw INVALID-REQUEST the request argument provided do not match the expected request type
    */
    auto doRequest(auto req, *hash<auto> request_options) {
        if (!disable_request_type_check) {
            push oa3_raw_req_stack, extractRawParamStrings(req);
            on_exit pop oa3_raw_req_stack;
            return AbstractDataProvider::doRequest(req, request_options);
        }
        return doRequestImpl(req, validateRequestOptions(request_options));
    }

    private static *hash<string, auto> extractRawParamStrings(auto req) {
        if (req.typeCode() != NT_HASH) {
            return;
        }
        *hash<string, auto> rv;
        foreach string section in (("path", "query")) {
            if (req{section}.typeCode() == NT_HASH) {
                foreach hash<auto> i in (req{section}.pairIterator()) {
                    if (i.value.typeCode() == NT_STRING
                        || ((i.value.typeCode() == NT_LIST || i.value.typeCode() == NT_HASH) && i.value)) {
                        rv{section}{i.key} = i.value;
                    }
                }
            }
        }
        return rv;
    }

    private static auto preserveRawParamValue(auto v, auto raw_v) {
        if (!exists raw_v) {
            return v;
        }
        if (raw_v.typeCode() == NT_STRING) {
            return raw_v;
        }
        if (raw_v.typeCode() == NT_LIST && v.typeCode() == NT_LIST && raw_v.size() == v.size()) {
            list<auto> rv = ();
            for (int idx = 0; idx < v.size(); ++idx) {
                push rv, raw_v[idx].typeCode() == NT_STRING ? raw_v[idx] : v[idx];
            }
            return rv;
        }
        return v;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the description of a successful request message, if any
    private *AbstractDataProviderType getRequestTypeImpl() {
        if (request_type) {
            return request_type;
        }
        # the schema's own fields are built in a type build of the schema, without the defaults of the REST client,
        # so that a schema that is shared by every Program keeps them for every caller; the type with the defaults is
        # then made from them outside the build (qore#6843)
        AbstractDataProviderType rt = schema.runTypeBuild(AbstractDataProviderType sub () {
            return buildRequestType();
        });
        if (rest) {
            rt = schema.runCallerBuild(AbstractDataProviderType sub () {
                return buildRequestType(rest);
            });
        }
        # a provider instance can be shared between tenants: a type that a sandboxed caller builds is private to
        # that caller and is not kept in the instance for the others (qore#7104); cached types are frozen and, when
        # the provider or its schema is published, published via DataProvider::freezePublishedObjects() (qore#6947,
        # qore#8245)
        if (prepareCachedType(rt)) {
            request_type = rt;
        }
        return rt;
    }

    #! Freezes and, when the provider or its schema is published, publishes a type or field map before caching it
    private bool prepareCachedType(auto val) {
        if (!DataProvider::mayRegisterShared()) {
            return False;
        }
        bool published = (SandboxManager::isRegisteredObject(self) && SandboxManager::isSharedObject(self))
            || (schema && SandboxManager::isRegisteredObject(schema) && SandboxManager::isSharedObject(schema));
        if (published && SandboxManager::isSandboxed()) {
            return False;
        }
        if (val instanceof AbstractDataProviderType) {
            val.freeze();
        } else if (val.typeCode() == NT_HASH) {
            map $1.freeze(), val.iterator();
        }
        if (published && exists val) {
            DataProvider::freezePublishedObjects(val);
        }
        return True;
    }

    #! Builds the type of a request, with the request body defaults of the given REST client, if any
    private AbstractDataProviderType buildRequestType(*AbstractRestClient rest_client) {
        HashDataType rv(getName() + ": request");
        bool required = False;
        # pio.parameters and op.parameters are hash<string, ParameterObject>; ParameterObject
        # inherits ParameterBase, which addFieldsFromParameters() accepts
        *hash<string, ParameterBase> params = pio.parameters + op.parameters;
        if (params) {
            schema.addFieldsFromParameters(rv, params, \required, request_path_params);
        }
        # OpenAPI 3 requestBody is injected as a synthetic ParameterObject named "body"
        # by OperationObject::constructor (qlib/OpenApi3.qm). pio.body is the path-level
        # fallback. Because ParameterObject.schema is directly a SchemaObject there is no
        # need for a Swagger-style cast<BodyParameter>.
        *ParameterObject body = op.body ?? pio.body;
        if (body) {
            AbstractDataField body_field = schema.getFieldFromSchema("body", "REST request body argument",
                body.schema, body.required ?? False, rest_client);
            rv.addField(body_field);
            if (!required && body.required) {
                required = True;
            }
        }
        if (op.formData) {
            HashDataType formData(getName() + ": request formData");
            foreach hash<auto> i in (op.formData.pairIterator()) {
                ParameterObject fp = i.value;
                formData.addField(schema.getFieldFromSchema(i.key, "formData." + i.key, fp.schema,
                    fp.required ?? False, rest_client));
                if (!required && fp.required) {
                    required = True;
                }
            }
            rv.addField(new QoreDataField("formData", "REST request form data", formData));
        }
        return required ? rv : rv.getOrNothingType();
    }

    # process-wide registry getter (qore#8245)
    #! Returns the description of the record type, if any
    /** Returns the record type description for any successful response
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        if (!record_type) {
            *hash<string, AbstractDataField> rt = getRecordTypeIntern();
            # a provider instance can be shared between tenants: a type that a sandboxed caller builds is private to
            # that caller and is not kept in the instance for the others (qore#7104)
            if (!prepareCachedType(rt)) {
                return rt;
            }
            record_type = rt;
        }
        return record_type;
    }

    private *hash<string, AbstractDataField> getRecordTypeIntern() {
        # the schema's own fields are built in a type build of the schema (qore#6843)
        return schema.runTypeBuild(*hash<string, AbstractDataField> sub () { return buildRecordType(); });
    }

    private *hash<string, AbstractDataField> buildRecordType() {
        *ResponseObject response = getSuccessResponse();
        if (response.schema) {
            AbstractDataField response_field = schema.getResponseFieldFromSchema("body", "REST response body argument",
                response.schema);
            AbstractDataProviderType type = response_field.getType();
            *hash<string, AbstractDataField> rv = type.getFields();
            # if we have a list of hashes, then return the list element type
            if (type.getBaseTypeCode() == NT_LIST) {
                rv = type.getElementType().getFields();
            }
            return rv;
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the description of a successful response message, if any
    private *AbstractDataProviderType getResponseTypeImpl() {
        if (response_type) {
            return response_type;
        }

        *ResponseObject response = getSuccessResponse();
        if (response) {
            AbstractDataProviderType rt = getResponseTypeIntern(response, "success");
            # a provider instance can be shared between tenants: a type that a sandboxed caller builds is private to
            # that caller and is not kept in the instance for the others (qore#7104)
            if (prepareCachedType(rt)) {
                response_type = rt;
            }
            return rt;
        }
    }

    #! Returns a hash of error responses, if any
    private *hash<string, AbstractDataProviderType> getErrorResponseTypesImpl() {
        *hash<string, AbstractDataProviderType> rv = map {$1.key: getResponseTypeIntern($1.value,
            ($1.key =~ /^2/ ? "success" : "error") + sprintf(" (%s)", $1.key))},
            op.responses.responses.pairIterator(), $1.key != success_response;
        if (op.responses.defaultResp) {
            rv."default" = getResponseTypeIntern(op.responses.defaultResp, "default");
        }
        return rv;
    }

    #! Returns the type for the given error code
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return the type for the given error code

        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known
    */
    private AbstractDataProviderType getErrorResponseTypeImpl(string error_code) {
        *ResponseObject resp = op.responses.responses{error_code};
        if (!resp && error_code == "default" && op.responses.defaultResp) {
            resp = op.responses.defaultResp;
        }
        if (!resp) {
            throw "UNKNOWN-ERROR-RESPONSE", sprintf("error code %y is unknown; known error codes: %y", error_code,
                keys op.responses.responses + (op.responses.defaultResp ? ("default",) : ()));
        }
        return getResponseTypeIntern(resp, error_code);
    }

    #! Returns a data provider type object for an OpenAPI 3 response
    private AbstractDataProviderType getResponseTypeIntern(ResponseObject response, string label) {
        # the schema's own fields are built in a type build of the schema (qore#6843)
        return schema.runTypeBuild(AbstractDataProviderType sub () { return buildResponseType(response, label); });
    }

    #! Builds a data provider type object for an OpenAPI 3 response
    private AbstractDataProviderType buildResponseType(ResponseObject response, string label) {
        label += " response";
        HashDataType rv();
        if (response.schema) {
            rv.addField(schema.getResponseFieldFromSchema("body", "REST " + label + " body argument", response.schema));
        }
        if (response.headers) {
            rv.addField(schema.getFieldForHeaders("headers", response.headers));
            response_headers = keys response.headers;
        }
        return rv;
    }

    #! Returns the schema for the first successful response message found
    private *ResponseObject getSuccessResponse() {
        return success_response
            ? op.responses.responses{success_response}
            : op.responses.defaultResp;
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRequestIntern(req, request_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        This will execute the request and perform a default search on any record(s) returned

        @throw OPENAPI3-SEARCH-ERROR the response type exists but is not list or hash and therefore does not support
        searching
    */
    private AbstractDataProviderRecordIterator<hash<auto>> requestSearchRecordsImpl(auto req,
            *hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        hash<auto> resp = doRequestIntern(req, search_options);
        return makeRecordIterator(resp, where_cond, search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> requestSearchRecordsImpl(auto req, *hash<auto> where_cond,
            *hash<auto> search_options) {
        hash<auto> resp = doRequestIntern(req, search_options);
        return makeRecordIterator(resp, where_cond, search_options);
    }

    #! Wraps an HTTP response body into a record iterator
    private AbstractDataProviderRecordIterator<hash<auto>> makeRecordIterator(hash<auto> resp, auto where_cond,
            *hash<auto> search_options) {
        AbstractIterator<hash<auto>> i;
        switch (resp.body.typeCode()) {
            case NT_HASH:
                i = new SingleValueIterator<hash<auto>>(resp.body);
                break;
            case NT_NOTHING:
                i = new ListHashIterator(());
                break;
            case NT_LIST: {
                list<hash<auto>> records = ();
                int index = 0;
                foreach auto record in (resp.body) {
                    if (record.typeCode() != NT_HASH) {
                        throw "OPENAPI3-SEARCH-ERROR", sprintf("the response body list cannot be searched because "
                            "element %d has type %y; expected every list element to be a hash record", index,
                            record.type());
                    }
                    records += record;
                    ++index;
                }
                i = new ListHashIterator(records);
                break;
            }
            default:
                throw "OPENAPI3-SEARCH-ERROR", sprintf("the response body has type %y, which cannot be searched; "
                    "expected a hash record, a list of hash records, or NOTHING", resp.body.type());
        }
        return new DefaultRecordIterator<hash<auto>>(i, where_cond, search_options, record_type);
    }

    #! Makes a REST request and returns the response
    private *hash<auto> doRequestIntern(auto req, *hash<auto> options) {
        AbstractRestClient rest = getRestClient();
        # make URI path with any query args
        string uri_path = getUriPath();
        *hash<string, auto> raw_req = oa3_raw_req_stack ? oa3_raw_req_stack.last() : NOTHING;
        # the path parameters that the URI path leaves open; each is one segment, so every reserved character in a
        # value is escaped
        bool had_path_subst = False;
        if (exists req.path) {
            had_path_subst = True;
            foreach hash<auto> i in (req.path.pairIterator()) {
                if (!request_path_params{i.key}) {
                    throw "INVALID-REQUEST", sprintf("%s %s: %y is not a path parameter that the URI path leaves "
                        "open; path parameters of the request: %y", op.method.upr(), self.uri_path, i.key,
                        keys request_path_params);
                }
                uri_path = replace(uri_path, "{" + i.key + "}", getUriPathArg(i.key, i.value, raw_req.path{i.key}));
            }
            remove req.path;
        }
        if (options.path_vars) {
            had_path_subst = True;
            foreach hash<auto> i in (options.path_vars.pairIterator()) {
                *ParameterObject param = op.parameters{i.key} ?? pio.parameters{i.key};
                string encoded = (param.style && param.style != "simple")
                    ? i.value.toString()
                    : getUriPathArg(i.key, i.value, NOTHING);
                uri_path = replace(uri_path, "{" + i.key + "}", encoded);
            }
        }
        if (had_path_subst) {
            checkPathDotSegments(uri_path, op.method);
        }
        # a request without the value of an open path parameter would be sent to the template's path
        foreach string name in (keys request_path_params) {
            if (uri_path.find("{" + name + "}") >= 0) {
                throw "INVALID-REQUEST", sprintf("%s %s: missing a value for path parameter %y; give it in the "
                    "\"path\" field of the request or in the \"path_vars\" request option", op.method.upr(),
                    self.uri_path, name);
            }
        }
        # Keep the original query separate. Exploded objects add keys that are not parameter names.
        hash<UriQueryInfo> uri_info = parse_uri_query(uri_path);
        if (req.query) {
            hash<string, string> qparts = {};
            foreach hash<auto> i in (req.query.pairIterator()) {
                string part = getUriQueryArg(i.key, i.value, raw_req.query{i.key});
                if (part.val()) {
                    qparts{i.key} = part;
                } else if ((op.parameters{i.key} ?? pio.parameters{i.key}).required) {
                    throw "INVALID-REQUEST", sprintf("%s %s: required query parameter %y would not be sent: the list "
                        "is empty", op.method.upr(), self.uri_path, i.key);
                }
            }
            op.checkQueryNames(schema, pio, req.query, qparts);
            if (qparts) {
                uri_path += "?" + join("&", (map $1.value, qparts.pairIterator()));
            }
        }

        # setup headers
        *hash<auto> hdr = req.header + options.hdr;

        # set up Accept header
        *softlist<string> content_types = MimeContentTypes;
        PathItemObject pio = schema.paths.match(uri_path, op.method);

        if (req.cookie) {
            op.addSerializedCookies(pio, req.cookie, \hdr);
        }

        # perform validation
        hash<string, bool> mime_types;
        # Validate the original typed values: re-parsing serialized arrays or allowReserved values loses separators.
        if (req.query) {
            uri_info.params = (uri_info.params ?? {}) + req.query;
            remove req.query;
        }
        auto req_body = req.body ?? req.formData;
        op.validateRequest(True, pio, \uri_info, \req_body, \hdr, \mime_types, disable_request_type_check);

        # make the call — restDoRawRequest skips the client-side validator's
        # processRequest() step because the data provider has already validated
        # and serialized the body via op.validateRequest() / op.getRequestBody()
        # above; the response is still validated via buildResponse's parseResponse
        hash<RestClient::RestResponseInfo> info;
        try {
            *data body = op.getRequestBody(pio, req_body, \hdr, disable_request_type_check);

            # accept the media types of the operation's responses, in order of preference; without an Accept header
            # the REST client's default one is sent, which can make the server answer in a type that the operation
            # does not declare and so that the response validation rejects; an Accept header of the request (any
            # case of the name) or of the client's default headers is kept
            if (exists (*string accept = rest.getOperationAcceptHeader(hdr, op.getResponseContentTypes()))) {
                hdr.Accept = accept;
            }

            # The schema owns the namespace; compose it once before explicit absolute dispatch.
            uri_path = RestClient::rest_request_path(<RestClient::RestRequestTarget>{"path": uri_path},
                options.base_path ?? rest.getValidatorBasePath(schema));
            info = rest.restDoRawRequestTarget(op.method, <RestClient::RestRequestTarget>{
                "mode": RestClient::RestPathMode::OriginAbsolute, "path": uri_path}, body, hdr);
            *hash<auto> rv;
            if (info.body.val()) {
                rv.body = info.body;
            }
            if (options.include_response_headers) {
                rv += {
                    "headers": info.headers,
                    "headers-raw": info.headers,
                };
            } else if (response_headers) {
                rv.headers = map {$1: info.headers{$1.lwr()}}, response_headers;
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            # the request target, the headers and the bodies can hold credentials, also in the argument of the
            # exception, which has the response headers and body of a failed request (qore#9192)
            *hash<RestClient::RestResponseInfo> log_info = info;
            if (log_info.request_path) {
                log_info.request_path = http_mask_url(log_info.request_path);
            }
            LoggerWrapper::error("%s info: %y", http_get_masked_exception_string(ex), http_mask_value(log_info));
            # when the REST request itself fails, "info" was never assigned and holds
            # only default values (status_code 0); the original exception argument
            # carries the real HTTP response context (status code, body, headers), so
            # preserve it and fall back to "info" only when there is no original arg
            rethrow ex.err, ex.desc, ex.arg ?? info;
        }
    }

    #! Returns the declared wire format for an OpenAPI 3 schema object
    private *string getSchemaFormat(*SchemaObject s) {
        if (!s) {
            return NOTHING;
        }
        if (s.format.val()) {
            return s.format;
        }
        list<SchemaObject> branches = s.oneOf + s.anyOf;
        if (branches) {
            *string rv;
            foreach SchemaObject branch in (branches) {
                if (branch.nullType) {
                    continue;
                }
                *string bf = getSchemaFormat(branch);
                if (!bf.val()) {
                    return NOTHING;
                }
                if (exists rv && rv != bf) {
                    return NOTHING;
                }
                rv = bf;
            }
            return rv;
        }
        return NOTHING;
    }

    #! Returns the declared wire format for a parameter (or its array items)
    private *string getParamFormat(*ParameterObject param, bool array_item = False) {
        *SchemaObject s = param.schema;
        if (array_item) {
            s = s.items;
        }
        return getSchemaFormat(s);
    }

    #! Formats a path parameter value declared with format \c "date" or \c "date-time" as one escaped URI segment
    /** A date given as a string is sent unchanged regardless of the process time zone and \c utc_dates.
        For a real date value the value's own zone decides the day; with \c utc_dates it is converted to UTC first.
        \c query_date_format never applies to path parameters.
    */
    private string formatPathDateValue(auto v, string fmt) {
        if (v.typeCode() == NT_STRING) {
            return encode_url(v, True);
        }
        if (v.typeCode() == NT_DATE) {
            if (schema.getUtcDates()) {
                TimeZone utc(0);
                v = utc.date(v);
            }
            return encode_url(v.format(fmt == "date" ? "YYYY-MM-DD" : "IF"), True);
        }
        return encode_url(v.toString(), True);
    }

    #! Rejects dot segments ("." or "..", including percent-encoded forms) produced by path parameter substitution
    private checkPathDotSegments(string uri_path, string method) {
        int qpos = uri_path.find("?");
        string path_only = qpos >= 0 ? uri_path.substr(0, qpos) : uri_path;
        foreach string seg in (path_only.split("/")) {
            string decoded = decode_url(seg);
            if (seg == "." || seg == ".." || decoded == "." || decoded == "..") {
                throw "INVALID-REQUEST", sprintf("%s %s: path parameter value resolves to dot segment %y, which "
                    "would alter the request path", method.upr(), self.uri_path, seg);
            }
        }
    }

    #! Escapes a single path value, including any dot that could separate label items
    private string pathItem(auto value, auto raw_value, *string fmt, bool label) {
        string part = fmt == "date" || fmt == "date-time"
            ? formatPathDateValue(preserveRawParamValue(value, raw_value), fmt)
            : encode_url(value.typeCode() == NT_BOOLEAN ? (value ? "true" : "false") : value.toString(), True);
        return label ? replace(part, ".", "%2E") : part;
    }

    #! Returns a path parameter in its declared style
    /** A parameter with \c content is serialized in its media type. For \c simple, \c label and \c matrix,
        each value and property name is escaped before the style's delimiters are inserted.

        Parameters declared with \c format: \c "date" serialize Qore date values as \c "YYYY-MM-DD" and parameters
        with \c format: \c "date-time" serialize Qore date values as ISO 8601, both in one escaped segment without
        applying \c query_date_format. For a real date value the value's own zone decides the day; with \c utc_dates it
        is converted to UTC first. A date given as a string is sent unchanged regardless of the process time zone and
        \c utc_dates.

        A string in the \c path_vars request option is already serialized and is inserted verbatim.
    */
    private string getUriPathArg(string name, auto value, auto raw_value) {
        *ParameterObject param = op.parameters{name} ?? pio.parameters{name};
        if (param.content) {
            return encode_url(param.serializeContent(value), True);
        }
        bool label = param.style == "label";
        bool matrix = param.style == "matrix";
        bool obj = value.typeCode() == NT_HASH;
        string prefix = label ? "." : matrix ? ";" : "";
        if (matrix && !(obj && param.explode)) {
            prefix += encode_url(name, True) + "=";
        }
        string sep = param.explode ? (label ? "." : matrix ? (obj ? ";" : prefix) : ",") : ",";
        list<string> parts = ();
        if (obj) {
            foreach hash<auto> i in (value.pairIterator()) {
                if (!exists i.value || i.value.typeCode() == NT_LIST || i.value.typeCode() == NT_HASH) {
                    throw "INVALID-REQUEST", sprintf("Path parameter %y requires a non-null scalar for property %y",
                        name, i.key);
                }
                string key = pathItem(i.key, NOTHING, NOTHING, label);
                *string fmt = getSchemaFormat(param.schema.properties{i.key});
                string part = pathItem(i.value, raw_value{i.key}, fmt, label);
                parts += key + (param.explode ? "=" : ",") + part;
            }
        } else if (value.typeCode() == NT_LIST) {
            *string fmt = getParamFormat(param, True);
            foreach auto item in (value) {
                parts += pathItem(item, raw_value[$#], fmt, label);
            }
        } else {
            return prefix + pathItem(value, raw_value, getParamFormat(param), False);
        }
        if (!prefix && !parts) {
            throw "INVALID-REQUEST", sprintf("Path parameter %y would produce an empty path segment", name);
        }
        return prefix + parts.join(sep);
    }

    #! Serializes a query parameter using the content, allowReserved, or array style declared by its schema
    private string getUriQueryArg(string name, auto value, auto raw_value) {
        string encoded_name = encode_url(name, True);
        *ParameterObject param = op.parameters{name} ?? pio.parameters{name};
        if (param.content) {
            return encoded_name + "=" + encode_url(param.serializeContent(value), True);
        }
        if (param && value.typeCode() == NT_HASH) {
            return param.writeQueryObject(value, "&", string sub (string key, auto v, *SchemaObject s) {
                *string fmt = getSchemaFormat(s);
                return getUriArgValue((fmt == "date" || fmt == "date-time")
                    ? preserveRawParamValue(v, raw_value{key}) : v, fmt);
            });
        }
        bool allow_reserved = param.allowReserved ?? False;
        if (value.typeCode() != NT_LIST) {
            *string fmt = getParamFormat(param);
            auto ser_val = (fmt == "date" || fmt == "date-time") ? preserveRawParamValue(value, raw_value) : value;
            return encoded_name + "=" + getUriArgValue(ser_val, fmt, allow_reserved);
        }
        if (param) {
            param.checkQueryList(value);
        }
        bool repeated = param && param.style == "form" && param.explode;
        string delimiter = ",";
        if (param.style == "spaceDelimited") {
            delimiter = "%20";
        } else if (param.style == "pipeDelimited") {
            delimiter = "%7C";
        }
        *string item_format = getParamFormat(param, True);
        auto ser_list = (item_format == "date" || item_format == "date-time")
            ? preserveRawParamValue(value, raw_value) : value;
        list<string> parts = map getUriArgValue($1, item_format, allow_reserved), ser_list;
        if (repeated) {
            return join("&", map encoded_name + "=" + $1, parts);
        }
        return encoded_name + "=" + join(delimiter, parts);
    }

    #! Returns the URI-encoded value for a query argument
    private string getUriArgValue(auto v, *string format, bool allow_reserved = False) {
        if (v.typeCode() == NT_LIST) {
            return join(",", (map getUriArgValue($1, format, allow_reserved), v));
        }
        string raw = getUriValue(v, format);
        if (allow_reserved) {
            # A form decoder splits on ampersands and reads a plus as a space.
            return HttpClientIo::encode_http_request_target(encode_url(raw, False), False, "[]&+");
        }
        return encode_url(raw, True);
    }

    #! Returns the value for the given query argument
    /** @param v the value to format
        @param format optional schema format (for example, \c "date" formats Qore dates as \c "YYYY-MM-DD" without a
        time component, ignoring \c query_date_format). For a real date value the value's own zone decides the day;
        with \c utc_dates it is converted to UTC first. A date given as a string is sent unchanged regardless of the
        process time zone and \c utc_dates.
    */
    string getUriValue(auto v, *string format) {
        switch (v.typeCode()) {
            case NT_BOOLEAN:
                return v ? "true" : "false";
            case NT_LIST:
                return join(",", (map getUriValue($1, format), v));
            case NT_DATE: {
                if (schema.getUtcDates()) {
                    TimeZone utc(0);
                    v = utc.date(v);
                }
                if (format == "date") {
                    return v.format("YYYY-MM-DD");
                }
                if (exists (*string fmt = schema.getQueryDateFormat())) {
                    return v.format(fmt);
                }
                return v.format("IF");
            }
            default:
                return v.toString();
        }
    }

    #! Returns the URI path to use in requests
    private string getUriPath() {
        string uri_path = self.uri_path;
        if (resolve_uri) {
            uri_path = resolveValue(uri_path);
        }
        return uri_path;
    }

    #! Returns a REST client for HTTP operations
    private AbstractRestClient getRestClient() {
        if (!rest) {
            # tls-options: none - the schema's target without a client; no TLS options
            rest = new RestClientIo({
                "url": schema.getTargetUrl(),
                "validator": schema,
            });
        }
        return rest;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        hash<DataProviderInfo> rv = OpenApi3DataProvider::ProviderInfo - "constructor_options";
        rv += {
            "type": "OpenApi3RequestDataProvider",
            "supports_children": False,
            "supports_request": True,
            "supports_read": exists record_type,
            "has_record": exists record_type,
            "request_options": {
                "base_path": <DataProviderOptionInfo>{
                    "display_name": "OpenAPI 3 base path",
                    "short_desc": "Override the base URI path for the REST request",
                    "type": AbstractDataProviderTypeMap."string",
                    "required": False,
                    "desc": "Override the base URI path for the REST request",
                },
                "hdr": <DataProviderOptionInfo>{
                    "display_name": "HTTP headers",
                    "short_desc": "HTTP headers to send in each request",
                    "type": AbstractDataProviderTypeMap."hash",
                    "required": False,
                    "desc": "HTTP headers to send in each request",
                    "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
                },
                "path_vars": <DataProviderOptionInfo>{
                    "display_name": "URI path variables",
                    "short_desc": "URI path variables for generic paths",
                    "type": AbstractDataProviderTypeMap."hash",
                    "required": False,
                    "desc": "URI path variables for generic paths; for `simple` style (default) and `content` "
                        "parameters each value is percent-encoded as a single URI path segment, while for `label` "
                        "and `matrix` style parameters the caller must supply the already-serialized form, which is "
                        "inserted verbatim into the URI path; values resolving to a dot segment (\".\" or \"..\") "
                        "are rejected with `INVALID-REQUEST`",
                },
                "include_response_headers": <DataProviderOptionInfo>{
                    "display_name": "Always include response headers",
                    "short_desc": "Always returns all response headers",
                    "type": AbstractDataProviderTypeMap."bool",
                    "required": False,
                    "desc": "Always returns all response headers",
                },
            },
            "search_options": {
                "limit": <DataProviderOptionInfo>{
                    "display_name": "Limit",
                    "short_desc": "The maximum number of records to return",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "The maximum number of records to return",
                },
            },
        };
        return rv;
    }
}
}
