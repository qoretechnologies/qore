# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SwaggerRequestDataProvider module definition

/** SwaggerRequestDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SwaggerRequestDataProvider module
public namespace SwaggerDataProvider {
#! The Swagger data provider class
public class SwaggerRequestDataProvider inherits SwaggerDataProviderBase {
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
    }

    #! Creates the object from the arguments
    constructor(SwaggerSchema schema, *AbstractRestClient rest, string uri_path, PathItemObject pio, OperationObject op)
            : SwaggerDataProviderBase(rest) {
        self.schema = schema;
        self.uri_path = uri_path;
        self.pio := pio;
        self.op := op;

        resolve_uri = valueNeedsResolution(uri_path);

        # check for any successful response data structure
        foreach hash<auto> i in (op.responses.responses.pairIterator()) {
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
        return op.method.upr();
    }

    #! Returns the Swagger operation object
    OperationObject getOperation() {
        return op;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Swagger/OpenAPI data provider for URL `%s`, URI path `%s`, and HTTP method `%s`.\n\n"
            "## Summary\n\n%s\n\n## Description\n\n%s",
            rest.getSafeUrl(), uri_path, op.method.upr(), op.summary, op.desc);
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
            return AbstractDataProvider::doRequest(req, request_options);
        }
        return doRequestImpl(req, validateRequestOptions(request_options));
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
            rt = buildRequestType(rest);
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
        *hash<string, AbstractParameterObject> params = pio.parameters + op.parameters;
        if (params) {
            schema.addFieldsFromParameters(rv, params, \required);
        }
        *AbstractParameterObject body = op.body ?? pio.body;
        if (body) {
            AbstractDataField body_field = schema.getFieldFromSchema("body", "REST request body argument",
                cast<BodyParameter>(body).schema, body.required ?? False, rest_client);
            rv.addField(body_field);
            if (!required && body.required) {
                required = True;
            }
        }
        if (op.formData) {
            HashDataType formData(getName() + ": request formData");
            foreach hash<auto> i in (op.formData.pairIterator()) {
                TypedParameter formDataParam = cast<TypedParameter>(i.value);
                formData.addField(new QoreDataField(i.key, "formData." + i.key, schema.getType("/request/" + i.key,
                    i.value.type, i.value.format, i.value.items, i.value.required ?? False)));
                if (!required && i.value.required) {
                    required = True;
                }
            }
            rv.addField(new QoreDataField("formData", "REST request form data", formData));
        }
        return required ? rv : rv.getOrNothingType();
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

    #! Returns a data provider type object for a Swagger response
    private AbstractDataProviderType getResponseTypeIntern(ResponseObject response, string label) {
        # the schema's own fields are built in a type build of the schema (qore#6843)
        return schema.runTypeBuild(AbstractDataProviderType sub () { return buildResponseType(response, label); });
    }

    #! Builds a data provider type object for a Swagger response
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

    #! Makes a request and returned the response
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

        @throw SWAGGER-SEARCH-ERROR the response type exists but is not list or hash and therefore does not support
        searching
    */
    private AbstractDataProviderRecordIterator<hash<auto>> requestSearchRecordsImpl(auto req,
            *hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        hash<auto> resp = doRequestIntern(req, search_options);
        return new DefaultRecordIterator<hash<auto>>(makeSearchBodyIterator(resp.body), where_cond, search_options,
            record_type);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        This will execute the request and perform a default search on any record(s) returned

        @throw SWAGGER-SEARCH-ERROR the response type exists but is not list or hash and therefore does not support
        searching
    */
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
                        throw "SWAGGER-SEARCH-ERROR", sprintf("the response body list cannot be searched because "
                            "element %d has type %y; expected every list element to be a hash record", index,
                            record.type());
                    }
                    records += record;
                    ++index;
                }
                return new ListHashIterator(records);
            }
            default:
                throw "SWAGGER-SEARCH-ERROR", sprintf("the response body has type %y, which cannot be searched; "
                    "expected a hash record, a list of hash records, or NOTHING", body.type());
        }
    }

    #! Makes a REST request and returns the response
    private *hash<auto> doRequestIntern(auto req, *hash<auto> options) {
        AbstractRestClient rest = getRestClient();
        # make URI path with any query args
        string uri_path = getUriPath();
        map uri_path = replace(uri_path, "{" + $1.key + "}", $1.value.toString()), options.path_vars.pairIterator();
        if (req.query) {
            uri_path += "?" +
                (foldl $1 + "&" + $2,
                    (map sprintf("%s=%s", $1.key, getUriValue($1.value)), req.query.pairIterator()));
            remove req.query;
        }

        # setup headers
        *hash<auto> hdr = req.header + options.hdr;

        # set up Accept header
        *softlist<string> content_types = MimeContentTypes;
        PathItemObject pio = schema.paths.match(uri_path);

        # perform validation
        hash<string, bool> mime_types;
        hash<UriQueryInfo> uri_info = parse_uri_query(uri_path);
        auto req_body = req.body ?? req.formData;
        # Validation converts dates and bytes in place. getRequestBody needs the original typed values.
        auto original_body = req_body;
        op.validateRequest(True, pio, \uri_info, \req_body, \hdr, \mime_types, disable_request_type_check);

        # make the call — restDoRawRequest skips the client-side validator's
        # processRequest() step because the data provider has already validated
        # and serialized the body via op.validateRequest() / op.getRequestBody()
        # above; the response is still validated via buildResponse's parseResponse
        hash<RestClient::RestResponseInfo> info;
        try {
            *data body = op.getRequestBody(pio, original_body, \hdr, disable_request_type_check);

            # ensure we specify JSON for the response if possible
            if (!hdr.Accept && op.produces{MimeTypeJson}) {
                hdr.Accept = MimeTypeJson;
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

    #! Returns the value for the given query argument
    string getUriValue(auto v) {
        switch (v.typeCode()) {
            case NT_BOOLEAN:
                return v ? "true" : "false";
            case NT_LIST:
                return foldl $1 + "," + $2, (map getUriValue($1), v);
            case NT_DATE: {
                if (schema.getUtcDates()) {
                    TimeZone utc(0);
                    v = utc.date(v);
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
        hash<DataProviderInfo> rv = SwaggerDataProvider::ProviderInfo - "constructor_options";
        rv += {
            "supports_read": exists record_type,
            "supports_request": True,
            "has_record": exists record_type,
            "request_options": {
                "base_path": hash<DataProviderOptionInfo>{
                    "display_name": "Swagger base path",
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
                    "desc": "URI path variables for generic paths",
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
