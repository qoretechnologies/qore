# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GoogleDataProvider module definition

/* GoogleApiDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GoogleDataProvider module
public namespace GoogleDataProvider {
#! The Google generic API data provider class
/** An \c update action (ex: \c "events/update") replaces the resource, so the resource is read first, and a member that
    is not in the request keeps its existing value; a default value is only sent for a member that is in neither of
    them.  An action that uses HTTP PATCH, such as \c "events/patch", sends only the members in the request.  A member
    that is given without a value is sent without a value in both, which clears it.

    Only an \c update action directly below a top-level resource is completed in this way.  An \c update action of a
    nested resource, which all of Gmail's are (ex: \c "users/labels/update"), sends only the members in the request
    although it replaces the resource, so the request must have every value that is to be kept.

    A path argument is given in the request or in the constructor, not in both: a request with an argument that the
    constructor has is refused.  If the request body has a member with the name of a path argument, such as \c "id" of
    \c "users/labels/update", the value in the request is the path argument, and the member is not sent.
*/
public class GoogleApiDataProvider inherits GoogleDataProviderBase {
    private {
        #! The Google API name (ex: "calendar")
        string api;

        #! resource and action (ex: "events/get")
        string resource_action;

        #! Any path args associated with this data provider
        *hash<string, softstring> path_args;

        #! The action name
        string name;

        #! Data provider description
        string desc;

        #! The resource name
        string category;

        #! Data provider type name
        string type;

        #! Normalized HTTP method from the Google Discovery contract
        string http_method;
    }

    #! Creates the object
    constructor(RestClientIo::RestClientIo rest, string api, string resource_action, *hash<auto> path_args)
            : GoogleDataProviderBase(rest) {
        self.api = api;
        # the document is fetched with the proxy of the client; all other calls for the API find it in the cache
        GoogleDataProviderBase::getSchemaInfo(api, rest.getCredentialProxyOptions().proxy);
        self.resource_action = resource_action;
        self.path_args = cast<*hash<string, softstring>>(path_args);

        (category, name) = (resource_action =~ x/([^\/]+)\/([^\/]+)/);
        desc = sprintf("Google %s %s provider for `%s`", api, resource_action, rest.getSafeUrl());
        type = sprintf("Google%s%s%sDataProvider", cap(api), cap(category), cap(name));
        http_method = getMethodForSchema(api, resource_action).upr();
    }

    #! Returns the data provider name
    string getName() {
        return name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return desc;
    }

    #! Prepares information for an API request
    private *hash<auto> prepareRequestForSchema(auto req) {
        return prepareRequestForSchema(api, resource_action, req);
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        hash<auto> req_info = prepareRequestForSchema(req);
        try {
            hash<RestClient::RestResponseInfo> resp = rest.restDoRequestTarget(http_method, <RestClient::RestRequestTarget>{
                "mode": RestClient::RestPathMode::OriginAbsolute, "path": req_info.pathstr}, req_info.body, NOTHING);
            return getResponseTypeImpl().acceptsValue(resp.body);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            # only the argument that is a hash gets the legacy members; any other one (a string from
            # ensureToken(), an object) is rethrown as it is (qore#9047)
            if (ex.arg.typeCode() == NT_HASH) {
                hash<auto> arg = get_exception_arg_hash(ex.arg);
                rethrow ex.err, ex.desc, arg + {
                    "request-uri": arg.request_path,
                    "response-code": arg.status_code,
                    "response-body": arg.response_body_raw,
                };
            }
            rethrow;
        }
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return GoogleDataProviderBase::getRequestTypeForSchemaArgs(api, resource_action, keys path_args);
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return GoogleDataProviderBase::getResponseTypeForSchema(api, resource_action);
    }

    #! If the request body should be populated with missing values
    private bool needsBackfillRequestBody() {
        return isCompletedUpdate(resource_action, http_method);
    }

    #! Used to set attributes in the request body that are not set in the request
    /** Returns the values of the existing resource, and the documented default values of the members that it does not
        have.  If the resource cannot be read, the exception is raised and the update is not sent.
    */
    private hash<auto> backfillRequestBody(auto req) {
        string get_action = category + "/get";
        hash<auto> req_info = prepareRequestForSchema(api, get_action, req, True);

        try {
            hash<auto> existing = rest.restDoRequestTarget("GET", <RestClient::RestRequestTarget>{
                "mode": RestClient::RestPathMode::OriginAbsolute, "path": req_info.pathstr}, NOTHING, NOTHING).body;
            return getRequestInfo(api){resource_action}.body_defaults + existing;
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            # only the argument that is a hash gets the legacy members; any other one (a string from
            # ensureToken(), an object) is rethrown as it is (qore#9047)
            if (ex.arg.typeCode() == NT_HASH) {
                hash<auto> arg = get_exception_arg_hash(ex.arg);
                rethrow ex.err, ex.desc, arg + {
                    "request-uri": arg.request_path,
                    "response-code": arg.status_code,
                    "response-body": arg.response_body_raw,
                };
            }
            rethrow;
        }
    }

    #! Prepares information for an API request
    private *hash<auto> prepareRequestForSchema(string api, string resource_action, auto req, *bool in_backfill) {
        hash<auto> requests = getRequestInfo(api);
        *hash<auto> info = requests{resource_action};
        if (!info) {
            throw "SCHEMA-ERROR", sprintf("Google API %y unknown request path %y requested; known request paths: %y",
                api, resource_action, keys requests);
        }

        AbstractDataProviderType request_type = path_args ? getGoogleRequestType() : info.request_type;
        if (in_backfill) {
            # the request that reads the resource takes only its own arguments, not the values of the update
            req = req{keys info.request_type.getFields()};
        }

        *hash<auto> req_info = prepareRequestIntern(request_type, req, path_args,
            in_backfill ? False : needsBackfillRequestBody());

        string path = info.path;
        foreach string var in (path =~ x/\{([^\}]*)}/g) {
            if (exists (*string value = path_args{var} ?? req_info.path{var})) {
                # RestClientIo sends the request target verbatim, so each Discovery API path parameter must be
                # percent-encoded here as a single path segment; without this a value containing a reserved
                # character (ex: the "#" in a Google holiday calendar ID) corrupts the request target
                path = replace(path, "{" + var + "}", encode_url(value, True));
            } else {
                throw "GOOGLE-REQUEST-ERROR", sprintf("%s API %s requires missing path arg %y; path args: %y",
                    api, resource_action, var, path_args);
            }
        }

        if (req_info.query) {
            path += req_info.query;
        }

        return req_info + {
            # Discovery method paths are relative to basePath, which is empty for APIs such as Gmail.
            # Compose an origin-absolute target before dispatch so the client's API root is not added again.
            "pathstr": RestClient::rest_request_path(<RestClient::RestRequestTarget>{"path": path},
                GoogleDataProviderBase::getSchemaInfo(api).basePath),
        };
    }

    #! Returns the Google request type for the operation
    private AbstractDataProviderType getGoogleRequestType() {
        return getRequestTypeImpl();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "name": name,
            "desc": desc,
            "type": type,
            "supports_request": True,
            "mutates_state": !DataProviderReadOnlyHttpMethods{http_method},
        };
    }
}
}
