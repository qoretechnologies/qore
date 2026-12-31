# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaRequestDataProvider module definition

/* RestSchemaRequestDataProvider.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestSchemaRequestDataProvider module
public namespace RestSchemaDataProvider {
# Preserves raw string parameter values across AbstractDataProvider::doRequest() type coercion (qore#9982)
thread_local *list<*hash<string, auto>> rs_raw_req_stack;

#! The REST schema request data provider class
public class RestSchemaRequestDataProvider inherits RestSchemaDataProviderBase {
    public {
        #! The current URI path
        string uri_path;

        #! The URI needs dynamic resolution
        bool resolve_uri;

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
        #! The path item object for the operation
        RestSchemaValidator::AbstractPathItemObject pio;

        #! The operation object
        RestSchemaValidator::AbstractOperationObject op;

        #! Disable checking the request type
        bool disable_request_type_check;
    }

    #! Creates the object from the arguments (Swagger)
    constructor(AbstractRestSchemaValidator schema, *AbstractRestClient rest, string uri_path,
            Swagger::PathItemObject pio, Swagger::OperationObject op)
            : RestSchemaDataProviderBase(rest) {
        self.schema = schema;
        self.uri_path = uri_path;
        self.pio := pio;
        self.op := op;

        resolve_uri = valueNeedsResolution(uri_path);

        # check for any successful response data structure
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        foreach hash<auto> i in (responses.getResponses().pairIterator()) {
            if (i.key =~ /^2/ && i.value) {
                success_response = i.key;
                break;
            }
        }
    }

    #! Creates the object from the arguments (OpenAPI 3.0)
    constructor(AbstractRestSchemaValidator schema, *AbstractRestClient rest, string uri_path,
            OpenApi3::PathItemObject pio, OpenApi3::OperationObject op)
            : RestSchemaDataProviderBase(rest) {
        self.schema = schema;
        self.uri_path = uri_path;
        self.pio := pio;
        self.op := op;

        resolve_uri = valueNeedsResolution(uri_path);

        # check for any successful response data structure
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        foreach hash<auto> i in (responses.getResponses().pairIterator()) {
            if (i.key =~ /^2/ && i.value) {
                success_response = i.key;
                break;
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
    }

    #! Returns the data provider name
    string getName() {
        return getMethod().upr();
    }

    #! Returns the HTTP method (in UPPER case)
    string getMethod() {
        return op.method;
    }

    #! Returns the REST schema operation object
    RestSchemaValidator::AbstractOperationObject getOperation() {
        return op;
    }

    #! Returns the consumes hash for the operation
    *hash<string, bool> getConsumes() {
        return op.consumes;
    }

    #! Sets a mime type in the consumes hash for the operation
    /** @throw SCHEMA-PUBLISHED-ERROR the operation is part of a published schema, which is immutable (qore#6947)
    */
    setConsumes(string mime_type) {
        RestSchemaValidator::AbstractRestSchemaValidator::checkNotPublished(op, "add a media type to the operation");
        op.consumes{mime_type} = True;
    }

    #! Returns the data provider description
    *string getDesc() {
        string method = getMethod();
        string summary = op.summary ?? "";
        string desc = op.desc ?? "";
        string type = isSwagger() ? "Swagger/OpenAPI 2.0" : "OpenAPI 3.0";
        return sprintf("%s data provider for URL `%s`, URI path `%s`, and HTTP method `%s`.\n\n"
            "## Summary\n\n%s\n\n## Description\n\n%s",
            type, rest.getSafeUrl(), uri_path, method.upr(), summary, desc);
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
            push rs_raw_req_stack, extractRawParamStrings(req);
            on_exit pop rs_raw_req_stack;
            return AbstractDataProvider::doRequest(req, request_options);
        }
        return doRequestImpl(req, validateRequestOptions(request_options));
    }

    private static *hash<string, auto> extractRawParamStrings(auto req) {
        if (req.typeCode() != NT_HASH) {
            return;
        }
        *hash<string, auto> rv;
        if (req.query.typeCode() == NT_HASH) {
            foreach hash<auto> i in (req.query.pairIterator()) {
                if (i.value.typeCode() == NT_STRING
                    || ((i.value.typeCode() == NT_LIST || i.value.typeCode() == NT_HASH) && i.value)) {
                    rv.query{i.key} = i.value;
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
        *RestSchemaValidator::AbstractResponseObject response = getSuccessResponse();
        if (!response) {
            return;
        }
        *RestSchemaValidator::AbstractSchemaObject response_schema = response.getSchema();
        if (response_schema) {
            AbstractDataField response_field = schema.getResponseFieldFromSchema("body", "REST response body argument",
                response_schema);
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
    #! Returns the description of a successful request message, if any
    private *AbstractDataProviderType getRequestTypeImpl() {
        if (request_type) {
            return request_type;
        }

        # the schema's own fields are built in a type build of the schema, without the defaults of the REST client,
        # so that a schema that is shared by every Program keeps them for every caller; the type with the defaults is
        # then made from them outside the build (qore#6843)
        AbstractDataProviderType rt = schema.runTypeBuild(AbstractDataProviderType sub () {
            return isSwagger() ? getSwaggerRequestType() : getOpenApi3RequestType();
        });
        if (rest) {
            rt = schema.runCallerBuild(AbstractDataProviderType sub () {
                return isSwagger() ? getSwaggerRequestType(rest) : getOpenApi3RequestType(rest);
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

    private AbstractDataProviderType getSwaggerRequestType(*AbstractRestClient rest_client) {
        SwaggerSchema swagger = cast<SwaggerSchema>(schema);
        Swagger::PathItemObject swagger_pio = cast<Swagger::PathItemObject>(pio);
        Swagger::OperationObject swagger_op = cast<Swagger::OperationObject>(op);
        HashDataType rv(getName() + ": request");
        bool required = False;
        *hash<string, Swagger::AbstractSwaggerParameterObject> params = swagger_pio.parameters + swagger_op.parameters;
        if (params) {
            swagger.addFieldsFromParameters(rv, params, \required);
        }
        *Swagger::AbstractSwaggerParameterObject body = swagger_op.body ?? swagger_pio.body;
        if (body) {
            AbstractDataField body_field = swagger.getFieldFromSchema("body", "REST request body argument",
                cast<Swagger::BodyParameter>(body).schema, body.required ?? False, rest_client);
            rv.addField(body_field);
            if (!required && body.required) {
                required = True;
            }
        }
        if (swagger_op.formData) {
            HashDataType formData(getName() + ": request formData");
            foreach hash<auto> i in (swagger_op.formData.pairIterator()) {
                formData.addField(new QoreDataField(i.key, "formData." + i.key, swagger.getType("/request/" + i.key,
                    i.value.type, i.value.format, i.value.items, i.value.required ?? False)));
                if (!required && i.value.required) {
                    required = True;
                }
            }
            rv.addField(new QoreDataField("formData", "REST request form data", formData));
        }
        return required ? rv : rv.getOrNothingType();
    }

    private AbstractDataProviderType getOpenApi3RequestType(*AbstractRestClient rest_client) {
        OpenApi3Schema openapi3 = cast<OpenApi3Schema>(schema);
        OpenApi3::PathItemObject openapi3_pio = cast<OpenApi3::PathItemObject>(pio);
        OpenApi3::OperationObject openapi3_op = cast<OpenApi3::OperationObject>(op);
        HashDataType rv(getName() + ": request");
        bool required = False;
        *hash<string, OpenApi3::ParameterBase> params = openapi3_pio.parameters + openapi3_op.parameters;
        if (params) {
            openapi3.addFieldsFromParameters(rv, params, \required);
        }
        # In OpenAPI 3.0, body is converted to a ParameterObject just like in Swagger
        *OpenApi3::ParameterObject body = openapi3_op.body ?? openapi3_pio.body;
        if (body && body.schema) {
            AbstractDataField body_field = openapi3_op.getRequestBodyField(openapi3_pio, rest_client);
            rv.addField(body_field);
            if (!required && body.required) {
                required = True;
            }
        }
        return required ? rv : rv.getOrNothingType();
    }

    # process-wide registry getter (qore#8245)
    #! Returns the description of a successful response message, if any
    private *AbstractDataProviderType getResponseTypeImpl() {
        if (response_type) {
            return response_type;
        }

        *RestSchemaValidator::AbstractResponseObject response = getSuccessResponse();
        if (response) {
            AbstractDataProviderType rt = getResponseTypeFromResponse(response, "success");
            # a provider instance can be shared between tenants: a type that a sandboxed caller builds is private
            # to that caller and is not kept in the instance for the others (qore#7104)
            if (prepareCachedType(rt)) {
                response_type = rt;
            }
            return rt;
        }
    }

    #! Returns a hash of error responses, if any
    private *hash<string, AbstractDataProviderType> getErrorResponseTypesImpl() {
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        *hash<string, RestSchemaValidator::AbstractResponseObject> resp_hash = responses.getResponses();
        *hash<string, AbstractDataProviderType> rv = map {$1.key: getResponseTypeFromResponse($1.value,
            ($1.key =~ /^2/ ? "success" : "error") + sprintf(" (%s)", $1.key))},
            resp_hash.pairIterator(), $1.key != success_response;
        *RestSchemaValidator::AbstractResponseObject default_resp = responses.getDefaultResponse();
        if (default_resp) {
            rv."default" = getResponseTypeFromResponse(default_resp, "default");
        }
        return rv;
    }

    #! Returns the type for the given error code
    private AbstractDataProviderType getErrorResponseTypeImpl(string error_code) {
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        *hash<string, RestSchemaValidator::AbstractResponseObject> resp_hash = responses.getResponses();
        *RestSchemaValidator::AbstractResponseObject resp = resp_hash{error_code};
        if (!resp && error_code == "default") {
            resp = responses.getDefaultResponse();
        }
        if (!resp) {
            throw "UNKNOWN-ERROR-RESPONSE", sprintf("error code %y is unknown; known error codes: %y", error_code,
                keys resp_hash + (responses.getDefaultResponse() ? ("default",) : ()));
        }
        return getResponseTypeFromResponse(resp, error_code);
    }

    #! Returns a data provider type object for a response using abstract types
    private AbstractDataProviderType getResponseTypeFromResponse(RestSchemaValidator::AbstractResponseObject response,
            string label) {
        # the schema's own fields are built in a type build of the schema (qore#6843)
        return schema.runTypeBuild(AbstractDataProviderType sub () { return buildResponseType(response, label); });
    }

    #! Builds a data provider type object for a response using abstract types
    private AbstractDataProviderType buildResponseType(RestSchemaValidator::AbstractResponseObject response,
            string label) {
        label += " response";
        HashDataType rv();
        *RestSchemaValidator::AbstractSchemaObject response_schema = response.getSchema();
        if (response_schema) {
            rv.addField(schema.getResponseFieldFromSchema("body", "REST " + label + " body argument", response_schema));
        }
        if (response.headers) {
            rv.addField(schema.getFieldForHeaders("headers", response.headers));
            response_headers = keys response.headers;
        }
        return rv;
    }

    #! Returns the success response using abstract types
    private *RestSchemaValidator::AbstractResponseObject getSuccessResponse() {
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        if (success_response) {
            *hash<string, RestSchemaValidator::AbstractResponseObject> resp_hash = responses.getResponses();
            return resp_hash{success_response};
        }
        return responses.getDefaultResponse();
    }

    #! Makes a request and returned the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRequestIntern(req, request_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    private AbstractDataProviderRecordIterator<hash<auto>> requestSearchRecordsImpl(auto req,
            *hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        hash<auto> resp = doRequestIntern(req, search_options);
        return new DefaultRecordIterator<hash<auto>>(makeSearchBodyIterator(resp.body), where_cond, search_options,
            record_type);
    }

    #! Returns an iterator for zero or more records matching the search options
    private AbstractDataProviderRecordIterator<hash<auto>> requestSearchRecordsImpl(auto req, *hash<auto> where_cond,
            *hash<auto> search_options) {
        hash<auto> resp = doRequestIntern(req, search_options);
        return new DefaultRecordIterator<hash<auto>>(makeSearchBodyIterator(resp.body), where_cond, search_options,
            record_type);
    }

    #! Wraps a searchable response body in a hash record iterator
    private AbstractIterator<hash<auto>> makeSearchBodyIterator(auto body) {
        switch (body.typeCode()) {
            case NT_HASH:
                return new SingleValueIterator<hash<auto>>(body);
            case NT_NOTHING:
                return new ListHashIterator(());
            case NT_LIST: {
                list<hash<auto>> records = ();
                int index = 0;
                foreach auto record in (body) {
                    if (record.typeCode() != NT_HASH) {
                        throw "REST-SCHEMA-SEARCH-ERROR", sprintf("the response body list cannot be searched "
                            "because element %d has type %y; expected every list element to be a hash record", index,
                            record.type());
                    }
                    records += record;
                    ++index;
                }
                return new ListHashIterator(records);
            }
            default:
                throw "REST-SCHEMA-SEARCH-ERROR", sprintf("the response body has type %y, which cannot be searched; "
                    "expected a hash record, a list of hash records, or NOTHING", body.type());
        }
    }

    #! Called right before the request is handed to the REST client
    /** Nothing was sent if an error is raised before this call.  This method does nothing; a subclass that has to know
        if the request can have had an effect can override it

        @since RestSchemaDataProvider 2.15
    */
    private onSend() {
    }

    #! Makes a REST request and returns the response
    private *hash<auto> doRequestIntern(auto req, *hash<auto> options) {
        # a caller that has to send this one request to a different host supplies the client to send it
        # with; everything else about the request -- the schema, the base path, the validation -- is
        # unchanged, because only the target host differs
        AbstractRestClient rest = exists options.rest_client
            ? cast<AbstractRestClient>(options.rest_client)
            : getRestClient();
        # make URI path with any query args
        string uri_path = getUriPath();
        *hash<string, auto> raw_req = rs_raw_req_stack ? rs_raw_req_stack.last() : NOTHING;
        # a path variable is one path segment, so every reserved character in it has to be escaped: a
        # branch called "release/1.0" or a file called "a b.txt" would otherwise change the path it
        # addresses, or produce a request line the server cannot parse at all
        if (options.path_vars) {
            map uri_path = replace(uri_path, "{" + $1.key + "}", getUriPathArg($1.key, $1.value)),
                options.path_vars.pairIterator();
            checkPathDotSegments(uri_path, getMethod());
        }
        # the request is checked with the values in its "query" field, not with the text made from them, where the keys
        # of an object are parameters of their own
        hash<UriQueryInfo> uri_info = parse_uri_query(uri_path);
        if (req.query) {
            hash<string, string> qparts = {};
            foreach hash<auto> i in (req.query.pairIterator()) {
                string part = getUriQueryArg(i.key, i.value, raw_req.query{i.key});
                if (part.val()) {
                    qparts{i.key} = part;
                }
            }
            if (op instanceof OpenApi3::OperationObject) {
                cast<OpenApi3::OperationObject>(op).checkQueryNames(cast<OpenApi3::OpenApi3Schema>(schema),
                    cast<OpenApi3::PathItemObject>(pio), req.query, qparts);
            }
            if (qparts) {
                uri_path += "?" + join("&", (map $1.value, qparts.pairIterator()));
            }
        }

        # setup headers
        *hash<auto> hdr = req.header + options.hdr;
        if (req.cookie && op instanceof OpenApi3::OperationObject) {
            cast<OpenApi3::OperationObject>(op).addSerializedCookies(pio, req.cookie, \hdr);
        }

        # set up Accept header
        *softlist<string> content_types = MimeContentTypes;
        string method = getMethod();

        # perform validation
        hash<string, bool> mime_types;
        if (req.query) {
            uri_info.params = (uri_info.params ?? {}) + req.query;
            remove req.query;
        }
        auto req_body = req.body ?? req.formData;
        # Validation serializes byte/date fields in place. Keep the original typed body for
        # getRequestBody(), which validates and serializes it itself, exactly once.
        auto original_body = req_body;

        # validate the request using abstract types
        op.validateRequest(True, pio, \uri_info, \req_body, \hdr, \mime_types, disable_request_type_check);

        # make the call — restDoRawRequest skips the client-side validator's
        # processRequest() step because the data provider has already validated
        # and serialized the body via op.validateRequest() / op.getRequestBody()
        # above; the response is still validated via buildResponse's parseResponse
        hash<RestClient::RestResponseInfo> info;
        try {
            *data body = op.getRequestBody(pio, original_body, \hdr, disable_request_type_check);
            if (op instanceof OpenApi3::OperationObject) {
                # accept the media types of the operation's responses, in order of preference (OpenAPI 3 declares
                # them in the content of each response, not in "produces"), unless the request (any case of the
                # name) or the client's default headers set an Accept header
                if (exists (*string accept = rest.getOperationAcceptHeader(hdr,
                        cast<OpenApi3::OperationObject>(op).getResponseContentTypes()))) {
                    hdr.Accept = accept;
                }
            } else if (!hdr.Accept && op.produces{MimeTypeJson}) {
                # ensure we specify JSON for the response if possible
                hdr.Accept = MimeTypeJson;
            }

            # The schema owns the namespace; compose it once before explicit absolute dispatch.
            uri_path = RestClient::rest_request_path(<RestClient::RestRequestTarget>{"path": uri_path},
                options.base_path ?? rest.getValidatorBasePath(schema));
            onSend();
            info = rest.restDoRawRequestTarget(method, <RestClient::RestRequestTarget>{
                "mode": RestClient::RestPathMode::OriginAbsolute, "path": uri_path}, body, hdr);
            *hash<auto> rv;
            if (exists info.body) {
                rv.body = info.body;
            }
            if (options.include_response_headers) {
                rv += {
                    "status_code": info.status_code,
                    "headers": info.headers,
                    "headers-raw": info.headers,
                };
            } else if (response_headers) {
                rv.headers = map {$1: info.headers{$1.lwr()}}, response_headers;
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            # Response bodies can contain documents, SAS URLs, and copy authorization tokens.
            LoggerWrapper::error("REST schema request failed: %s", log_get_masked_exception_code(ex));
            # when the REST request itself fails, "info" was never assigned and holds
            # only default values (status_code 0); the original exception argument
            # carries the real HTTP response context (status code, body, headers), so
            # preserve it and fall back to "info" only when there is no original arg
            rethrow ex.err, ex.desc, ex.arg ?? info;
        }
    }

    #! Returns the declared wire format for an OpenAPI 3 schema object
    private *string getSchemaFormat(*OpenApi3::SchemaObject s) {
        if (!s) {
            return NOTHING;
        }
        if (s.format.val()) {
            return s.format;
        }
        list<OpenApi3::SchemaObject> branches = s.oneOf + s.anyOf;
        if (branches) {
            *string rv;
            foreach OpenApi3::SchemaObject branch in (branches) {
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
    private *string getParamFormat(*AbstractParameterObject parameter, bool array_item = False) {
        if (parameter instanceof OpenApi3::ParameterBase) {
            *OpenApi3::SchemaObject s = cast<OpenApi3::ParameterBase>(parameter).schema;
            if (array_item) {
                s = s.items;
            }
            return getSchemaFormat(s);
        }
        if (parameter instanceof Swagger::TypedParameter) {
            Swagger::TypedParameter p = cast<Swagger::TypedParameter>(parameter);
            return array_item ? p.items.format : p.format;
        }
        return NOTHING;
    }

    #! Formats a path parameter value declared with format \c "date" or \c "date-time" as one escaped URI segment
    /** A date given as a string is sent unchanged regardless of the process time zone and \c utc_dates.
        For a real date value the value's own zone decides the day; with \c utc_dates it is converted to UTC first.
        \c query_date_format never applies to path parameters.
    */
    private string formatPathDateValue(auto v, string fmt) {
        if (v.typeCode() == NT_LIST) {
            return (map formatPathDateValue($1, fmt), v).join(",");
        }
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

    #! Serializes a path parameter as one URI segment
    /** Parameters declared with \c format: \c "date" serialize Qore date values as \c "YYYY-MM-DD" and parameters
        with \c format: \c "date-time" serialize Qore date values as ISO 8601, both in one escaped segment without
        applying \c query_date_format. For a real date value the value's own zone decides the day; with \c utc_dates it
        is converted to UTC first. Parameters without those formats use \c toString() as before.
    */
    private string getUriPathArg(string name, auto value) {
        *AbstractParameterObject parameter = op.getParameters(){name} ?? pio.getParameters(){name};
        if (parameter instanceof OpenApi3::ParameterBase) {
            OpenApi3::ParameterBase p = cast<OpenApi3::ParameterBase>(parameter);
            if (p.content) {
                return encode_url(p.serializeContent(value), True);
            }
            if (p.style && p.style != "simple") {
                return value.toString();
            }
        }
        *string fmt = getParamFormat(parameter, value.typeCode() == NT_LIST);
        if (fmt == "date" || fmt == "date-time") {
            return formatPathDateValue(value, fmt);
        }
        if (value.typeCode() == NT_LIST) {
            return (map encode_url(getUriValue($1), True), value).join(",");
        }
        return encode_url(value.toString(), True);
    }

    #! Serializes a query parameter using the content or array format declared by its schema
    private string getUriQueryArg(string name, auto value, auto raw_value) {
        string encoded_name = encode_url(name, True);
        *AbstractParameterObject parameter = op.getParameters(){name} ?? pio.getParameters(){name};
        bool allow_reserved = False;
        if (parameter instanceof OpenApi3::ParameterBase) {
            OpenApi3::ParameterBase p = cast<OpenApi3::ParameterBase>(parameter);
            if (p.content) {
                return encoded_name + "=" + encode_url(p.serializeContent(value), True);
            }
            if (value.typeCode() == NT_HASH) {
                return cast<OpenApi3::ParameterObject>(p).writeQueryObject(value, "&",
                    string sub (string key, auto v, *OpenApi3::SchemaObject s) {
                        *string fmt = getSchemaFormat(s);
                        return getUriArgValue((fmt == "date" || fmt == "date-time")
                            ? preserveRawParamValue(v, raw_value{key}) : v, fmt);
                    });
            }
            allow_reserved = p.allowReserved ?? False;
        }
        if (value.typeCode() != NT_LIST) {
            *string fmt = getParamFormat(parameter);
            auto ser_val = (fmt == "date" || fmt == "date-time") ? preserveRawParamValue(value, raw_value) : value;
            return encoded_name + "=" + getUriArgValue(ser_val, fmt, allow_reserved);
        }
        bool repeated = False;
        string delimiter = ",";
        if (parameter instanceof OpenApi3::ParameterBase) {
            OpenApi3::ParameterBase p = cast<OpenApi3::ParameterBase>(parameter);
            cast<OpenApi3::ParameterObject>(p).checkQueryList(value);
            repeated = p.style == "form" && p.explode;
            if (p.style == "spaceDelimited") {
                delimiter = "%20";
            } else if (p.style == "pipeDelimited") {
                delimiter = "%7C";
            }
        } else if (parameter instanceof Swagger::TypedParameter) {
            Swagger::TypedParameter p = cast<Swagger::TypedParameter>(parameter);
            delimiter = p.getCollectionSeparator(encoded_name);
            if (!value && p.collectionFormat == "multi") {
                return "";
            }
        }
        *string item_format = getParamFormat(parameter, True);
        auto ser_list = (item_format == "date" || item_format == "date-time")
            ? preserveRawParamValue(value, raw_value) : value;
        list<string> parts = map getUriArgValue($1, item_format, allow_reserved), ser_list;
        if (repeated) {
            return join("&", map encoded_name + "=" + $1, parts);
        }
        return encoded_name + "=" + join(delimiter, parts);
    }

    #! Returns the URI-encoded value for the given query argument
    /** Every reserved character in a query argument's <b>value</b> has to be escaped, or the value changes the
        request rather than travelling in it: a space ends the request line, an \c "&" starts another
        argument, an \c "=" or a quote corrupts the one it is in.  A GitHub search for
        \c "qore language:qore" and a Xero filter of \c "Type==\"BANK\"" are both ordinary values that say
        so.

        When \a allow_reserved is @ref True (OpenAPI 3 \c allowReserved: true), RFC 3986 reserved characters
        allowed in a query are preserved except for \c "&" and \c "+", which a form decoder reads as a field
        separator and a space. An equals sign in a value stays literal. Names are encoded separately.

        A list keeps its separating commas literal, because that is the separator itself rather than part of
        any element; each element is encoded on its own.

        @param v the value
        @param format optional schema format for date serialization
        @param allow_reserved if @ref True, preserve RFC 3986 reserved characters allowed in a query component

        @return the value, percent-encoded and ready to place after the \c "="
    */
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

        @note The value is returned as it travels, <b>not</b> URI-encoded; see @ref getUriArgValue().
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
        hash<DataProviderInfo> rv = RestSchemaDataProvider::ProviderInfo - "constructor_options";
        rv += {
            "supports_read": exists record_type,
            "supports_request": True,
            "has_record": exists record_type,
            "request_options": {
                "base_path": hash<DataProviderOptionInfo>{
                    "display_name": "Base path",
                    "short_desc": "Override the base URI path for the REST request",
                    "type": AbstractDataProviderTypeMap."string",
                    "required": False,
                    "desc": "Override the base URI path for the REST request",
                },
                "hdr": hash<DataProviderOptionInfo>{
                    "display_name": "HTTP headers",
                    "short_desc": "HTTP headers to send in each request",
                    "type": AbstractDataProviderTypeMap."hash",
                    "required": False,
                    "desc": "HTTP headers to send in each request",
                },
                "path_vars": hash<DataProviderOptionInfo>{
                    "display_name": "URI path variables",
                    "short_desc": "URI path variables for generic paths",
                    "type": AbstractDataProviderTypeMap."hash",
                    "required": False,
                    "desc": "URI path variables for generic paths; for Swagger parameters and OpenAPI 3 `simple` "
                        "style or `content` parameters each value is percent-encoded as a single URI path segment, "
                        "while for OpenAPI 3 `label` and `matrix` style parameters the caller must supply the "
                        "already-serialized form, which is inserted verbatim into the URI path; values resolving to a "
                        "dot segment (\".\" or \"..\") are rejected with `INVALID-REQUEST`",
                },
                "rest_client": hash<DataProviderOptionInfo>{
                    "display_name": "REST client override",
                    "short_desc": "The REST client to send this one request with",
                    "type": AbstractDataProviderType::get(new Type("RestClient::AbstractRestClient"), NOTHING,
                        {
                            DTT_ClientOnly: True,
                        }),
                    "required": False,
                    "desc": "The REST client to send this one request with, in place of the provider's own.\n"
                        "\n"
                        "An API whose data plane is sharded per object addresses a different host per "
                        "request, and a client's URL is immutable by design because its connection manager "
                        "pools by URL - so a request that has to go elsewhere travels on a client copied "
                        "from the connection's own with `RestClientIo::copyWithUrl()`, which keeps the "
                        "connection's credentials, headers and validator and shares its connection "
                        "manager.  Nothing else about the request changes.\n"
                        "\n"
                        "This is set by the caller that resolved the host, not by a user.",
                },
                "include_response_headers": hash<DataProviderOptionInfo>{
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
