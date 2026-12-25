# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GoogleDataProvider module definition

/** GoogleDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! The Google data provider base class
public class GoogleDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Discovery URL base
        const DiscoveryUrlBase = "https://discovery.googleapis.com/discovery/v1/apis";

        #! Initialization I/O timeout
        const InitTimeout = 10s;
    }

    private {
        #! The REST client object for API calls
        *RestClientIo::RestClientIo rest;
    }

    # the caches are shared by every caller of the module: only this class reaches them, so that a subclass cannot
    # change the document or the types that other callers build their requests from (qore#6838)
    private:internal {
        #! API -> URL map
        static hash<string, string> api_map = {};

        #! Schema info: API -> info
        static hash<string, hash<auto>> info_map = {};

        #! input schema cache; API -> schema name -> type
        static hash<string, hash<string, AbstractDataProviderType>> input_schema_map = {};

        #! output schema cache; API -> schema name -> type
        static hash<string, hash<string, AbstractDataProviderType>> output_schema_map = {};

        #! schema cache; API -> request path ->
        #   {request_type -> type, response_type -> type, http_method -> string, path -> string}
        static hash<string, hash<auto>> request_map = {};

        #! schema cache lock
        static Mutex m();

        #! Why the capabilities could not be created, if they could not (see initBuild())
        static *string build_error;

        #! The capabilities that build the type caches as trusted library code, for any caller (qore#8971)
        /** Created when the module is initialized, before any caller's code runs; see DataProvider::runLibraryBuild()
            and initBuild(); \c build_error is why they could not be created, if they could not
        */
        static *code request_build = GoogleDataProviderBase::initBuild(\GoogleDataProviderBase::buildRequestInfo());
        static *code input_schema_build = GoogleDataProviderBase::initBuild(
            \GoogleDataProviderBase::buildInputSchemas());
        static *code output_schema_build = GoogleDataProviderBase::initBuild(
            \GoogleDataProviderBase::buildOutputSchemas());
    }

    #! Creates the object
    constructor() {
    }

    #! Creates the object
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
    }

    #! Prepares a request with a request type created from the Discovery API
    /** @param req The incoming request data
        @param implicit_path_args any implicit path args
        @param backfill_request_body if @ref True, fills missing request body values

        @return a hash with the following keys:
        - \c body: a hash of body params
        - \c path: a hash of path params
        - \c query: a string of query params prefixed by "?"
    */
    *hash<auto> prepareRequest(auto req, *hash<string, softstring> implicit_path_args, *bool backfill_request_body) {
        AbstractDataProviderType request_type = getRequestTypeImpl();

        return prepareRequestIntern(request_type, req, implicit_path_args, backfill_request_body);
    }

    #! Update any connection used by the data provider
    /** @param conn the new AbstractConnection object
        @param connobj the new connection object itself (ex: RestClient for a "rest" connection)

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
    */
    updateConnectionObjects(object conn, object connobj) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the connection of");
        if (!(connobj instanceof RestClientIo::RestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a \"RestClientIo\" object; got "
                "%y instead", self.className(), connobj.className());
        }
        rest = cast<RestClientIo::RestClientIo>(connobj);
        rest.setConnectionPath("/");
    }

    #! Override REST client
    /** The client makes the requests of every user of the provider, so code that is sandboxed, or that acts for
        sandboxed code, sets it only for a provider that its sandbox created.

        @param rest the new client

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
    */
    setRestClient(RestClientIo::RestClientIo rest) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the REST client of");
        self.rest = rest;
    }

    RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! If the request body should be populated with missing values
    private bool needsBackfillRequestBody() {
        return False;
    }

    #! Prepares a request with a request type created from the Discovery API
    /** @param request_type the request type from the Discovery API
        @param req0 The incoming request data
        @param implicit_path_args any implicit path args
        @param backfill_request_body if @ref True, fills missing request body values

        @return a hash with the following keys:
        - \c body: a hash of body params
        - \c path: a hash of path params
        - \c query: a string of query params prefixed by "?"
    */
    *hash<auto> prepareRequestIntern(AbstractDataProviderType request_type, auto req0,
            *hash<string, softstring> implicit_path_args, *bool backfill_request_body) {
        hash<auto> rv;
        hash<string, bool> body_keys;
        auto req = req0;
        foreach AbstractDataField field in (request_type.getFields().values()) {
            string name = field.getName();
            *string loc = field.getAttributes().location;
            if (loc == "query") {
                if (req.hasKey(name)) {
                    auto val = remove req{name};
                    if (exists val) {
                        # this handles list key values by repeating the expression in the output
                        map (rv.query += ((rv.query ? "&" : "?")
                            + sprintf("%s=%s", name, getQueryValue(name, field.getType(), $1)))), val;
                    }
                }
            } else if (loc == "path") {
                auto val = (remove req{name});
                if (val.typeCode() != NT_STRING) {
                    throw "GOOGLE-REQUEST-ERROR", sprintf("path argument %y is missing from the request", name);
                }
                rv.path{name} = val;
            } else {
                if (backfill_request_body) {
                    body_keys{name} = True;
                }
                if (req.hasKey(name)) {
                    rv.body{name} = remove req{name};
                }
            }
        }
        if (implicit_path_args) {
            rv.path += implicit_path_args;
        }
        if (req) {
            throw "GOOGLE-REQUEST-ERROR", sprintf("%s request has invalid keys: %y; known keys: %y",
                request_type.getName(), req, keys request_type.getFields());
        }
        if (backfill_request_body && rv.body.size() < body_keys.size()) {
            map rv.body{$1.key} = $1.value, backfillRequestBody(req0).pairIterator(), !rv.body.hasKey($1.key);
        }

        return rv;
    }

    #! Serializes one Google Discovery API query value for a request target
    /** @param key query argument name, used in validation errors
        @param type declared Discovery API field type
        @param val value to serialize and percent-encode

        @return the serialized query value, percent-encoded exactly once

        @throw QUERY-ERROR if val cannot be serialized as required by
            a type

        @par Example
        A natural-language Calendar argument remains one query value even when
        it contains spaces and a delimiter:
        @code{.qore}
        string value = provider.getQueryValue("text",
            AbstractDataProviderTypeMap."string", "Lunch at A&B");
        # value == "Lunch%20at%20A%26B"
        @endcode
    */
    string getQueryValue(string key, AbstractDataProviderType type, auto val) {
        if (val.typeCode() == NT_DATE) {
            # Google APIs take timestamps in query arguments as RFC 3339 strings (ex: timeMin / timeMax /
            # updatedMin in Calendar events.list); the default date-to-string conversion would send an
            # unparseable digit string instead
            return encode_url(val.format("YYYY-MM-DDTHH:mm:SSZ"), True);
        }
        switch (type.getBaseTypeCode()) {
            case NT_BOOLEAN:
                return val ? "true" : "false";
            default:
                if (!val.strp()) {
                    throw "QUERY-ERROR", sprintf("query arg %y cannot be serialized to a string from type %y; arg "
                        "requires type %y", key, val.fullType(), type.getName());
                }
        }
        return encode_url(val.toString(), True);
    }

    #! Returns the given word capitalized
    static string cap(string word) {
        return word[0].upr() + word[1..];
    }

    #! Used to set attributes in the request body that are not set in the request
    private hash<auto> backfillRequestBody(auto req) {
        throw "UNIMPLEMENTED", sprintf("must be overridden in class %y", self.className());
    }

    #! Returns a GoogleRestClientIo connection from the options
    static RestClientIo::RestClientIo getRestConnection(*hash<auto> options) {
        GoogleRestClientIo rest;
        if (options.restclient) {
            rest = options.restclient;
        } else {
            if (!options.oauth2_client_id) {
                throw "CONSTRUCTOR-ERROR", "no 'restclient' or 'oauth2_client_id' option passed; "
                    "cannot create REST client to Google without authentication information";
            }
            if (!options.oauth2_client_secret) {
                throw "CONSTRUCTOR-ERROR", "no 'restclient', 'oauth2_client_secret' option passed; "
                    "cannot create REST client to Google without authentication information";
            }
            if (!options.token) {
                throw "CONSTRUCTOR-ERROR", "no 'restclient', 'token' option passed; "
                    "cannot create REST client to Google without authentication information";
            }

            hash<auto> opts;
            opts += options.restclient_options + options{
                "oauth2_client_id",
                "oauth2_client_secret",
                "token",
                "oauth2_refresh_token",
            };
            rest = new GoogleRestClientIo(opts);
        }
        rest.setConnectionPath("/");
        return rest;
    }

    static hash<auto> getRequestInfoForResource(string api, string resource) {
        hash<auto> requests = GoogleDataProviderBase::getRequestInfo(api);
        *hash<auto> info = requests{resource};
        if (!info) {
            throw "SCHEMA-ERROR", sprintf("Google API %y unknown request path %y requested; known request paths: %y",
                api, resource, keys requests);
        }
        return info;
    }

    #! Returns the path for the given API
    static string getPathForSchema(string api, string resource) {
        return GoogleDataProviderBase::getRequestInfoForResource(api, resource).path;
    }

    #! Returns the HTTP method for the given API
    static string getMethodForSchema(string api, string path) {
        return GoogleDataProviderBase::getRequestInfoForResource(api, path).http_method;
    }

    #! Returns a response data type for the given API
    static DataProvider::AbstractDataProviderType getResponseTypeForSchema(string api, string resource) {
        return GoogleDataProviderBase::getRequestInfoForResource(api, resource).response_type
            ?? AbstractDataProviderTypeMap."nothing";
    }

    #! Returns a request data type for the given API
    static DataProvider::AbstractDataProviderType getRequestTypeForSchema(string api, string resource, ...) {
        return GoogleDataProviderBase::getRequestTypeForSchemaArgs(api, resource, argv);
    }

    #! Check the given path for resources
    static checkResource(string api, list<string> resource_path) {
        GoogleDataProviderBase::getRequestInfo(api);
        hash<auto> h = GoogleDataProviderBase::getSchemaInfo(api).resources;
        foreach string seg in (resource_path) {
            if (!h{seg}) {
                throw "GOOGLE-API-ERROR", sprintf("API %y resource %y is invalid at %y; known resources at "
                    "this level: %y", api, resource_path.join("/"), seg, keys h);
            }
            if ($# != resource_path.size() - 1) {
                h = h{seg}.resources;
            }
        }
    }

    #! Returns a hash of all non-subscription methods for the given resource
    static *hash<string, bool> getMethodsForResource(string api, list<string> resource_path, *hash<auto> path_args) {
        # make sure that the types of the API can be built
        GoogleDataProviderBase::getRequestInfo(api);
        hash<auto> h = GoogleDataProviderBase::getSchemaInfo(api).resources;
        int size = resource_path.size();
        if (size > 1) {
            map h = h{$1}.resources, resource_path[0..(size - 2)];
        }
        return map {$1.key: True}, h{resource_path.last()}.methods.pairIterator(),
            ($1.value.response."$ref" != "Channel") && (!path_args
                || ($1.value.parameterOrder && ((keys path_args) ==
                    $1.value.parameterOrder[0..path_args.size() - 1])));
    }

    #! Returns a data type for the given request
    static DataProvider::AbstractDataProviderType getRequestTypeForSchemaArgs(string api, string path,
            *list<auto> args) {
        hash<auto> requests = GoogleDataProviderBase::getRequestInfo(api);

        string rpath = path;
        if (args) {
            rpath += "-" + (foldl $1 + "-" + $2, args);
        }
        if (*AbstractDataProviderType rv = requests{rpath}.request_type) {
            return rv;
        }
        # create new type without implicit / path args; it is the caller's own, so it is not kept in the cache, whose
        # keys the caller would choose otherwise (qore#6863)
        if (args && (*AbstractDataProviderType rv = requests{path}.request_type)) {
            HashDataType nt(rv.getValueType(), rv.getName(), rv.getFields() - args);
            nt.checkConvertOrNothing();
            return nt;
        }
        throw "SCHEMA-ERROR", sprintf("Google API %y unknown request path %y requested; known request paths: %y", api,
            path, keys requests);
    }

    #! Returns a data type for the given Google schema
    static DataProvider::AbstractDataProviderType getTypeForSchema(string api, string schema) {
        hash<string, AbstractDataProviderType> api_schemas = GoogleDataProviderBase::getApi(api);
        if (*AbstractDataProviderType rv = api_schemas{schema}) {
            return rv;
        }
        throw "SCHEMA-ERROR", sprintf("Unknown schema %y requested from Google API %y; known schemas: %y", schema,
            api, keys api_schemas);
    }

    #! Returns an input / inbound data type for the given Google schema
    static DataProvider::AbstractDataProviderType getInputTypeForSchema(string api, string schema) {
        hash<string, AbstractDataProviderType> input_schemas = GoogleDataProviderBase::getInputSchemasForApi(api);
        if (*AbstractDataProviderType rv = input_schemas{schema}) {
            return rv;
        }
        throw "SCHEMA-ERROR", sprintf("Unknown schema %y requested from Google API %y; known schemas: %y", schema,
            api, keys input_schemas);
    }

    #! Returns all request types for the given API
    static hash<auto> getRequestInfo(string api) {
        # Resolve metadata before taking the type-cache lock: runtime discovery for another API
        # must never hold this lock while waiting for the network.
        hash<auto> doc = GoogleDataProviderBase::readSchemaInfo(api);
        if (!doc.kept) {
            return GoogleDataProviderBase::makeRequestInfo(api, doc.info);
        }
        *hash<auto> rv;
        if (rv = request_map{api}) {
            return rv;
        }
        # the types depend only on the module's own metadata (the Discovery document of the API, which is in the
        # cache now), not on the caller: they are built as library code, so that a caller that a sandbox with an
        # isolation domain governs does not own them, and freeze() accepts them (qore#8971)
        return DataProvider::runLibraryBuild(request_build,
            \GoogleDataProviderBase::buildRequestInfo(), (api,), build_error);
    }

    #! Builds and caches the request types of an API from its cached Discovery document
    /** Runs as library code (see DataProvider::runLibraryBuild()): its only input is the name of
        the API, which it looks up in the cache of Discovery documents; the types are built into local variables, and
        are published, frozen, in one store under the lock, which keeps the first value that a thread stored
    */
    private:internal static hash<auto> buildRequestInfo(string api) {
        hash<auto> api_info = GoogleDataProviderBase::getCachedSchemaInfo(api);

        AutoLock al(m);
        # check again in the lock
        if (*hash<auto> rv = request_map{api}) {
            return rv;
        }

        hash<string, AbstractDataProviderType> input_schema = input_schema_map{api}
            ?? GoogleDataProviderBase::getInputSchemaMap(api, api_info);
        hash<string, AbstractDataProviderType> output_schema = output_schema_map{api}
            ?? GoogleDataProviderBase::getOutputSchemaMap(api, api_info);

        hash<auto> requests = GoogleDataProviderBase::makeRequestTypes(api, api_info, {api: input_schema},
            {api: output_schema});

        # the types are shared by every caller of the module, which cannot change them (qore#6843, qore#6863)
        GoogleDataProviderBase::freezeTypes(requests);

        # save the schema info
        return request_map{api} = requests;
    }

    #! Creates the request types of an API from the types of its schemas
    private:internal static hash<auto> makeRequestTypes(string api, hash<auto> api_info,
            hash<string, hash<string, AbstractDataProviderType>> input_schemas,
            hash<string, hash<string, AbstractDataProviderType>> output_schemas) {
        # create types from the schema
        TypeResolverHelper unresolved();
        hash<auto> requests = foldl $1 + $2, (
            map GoogleDataProviderBase::processRequests($1.key, $1.value, unresolved),
                api_info.resources.pairIterator()
        );
        # resolve all unresolved types
        return unresolved.resolveRequests(api, requests, input_schemas, output_schemas);
    }

    #! Creates the request types of an API from a Discovery document that is not kept
    /** The types are the caller's own: they are neither cached nor shared with other callers
    */
    private:internal static hash<auto> makeRequestInfo(string api, hash<auto> api_info) {
        return GoogleDataProviderBase::makeRequestTypes(api, api_info,
            {api: GoogleDataProviderBase::makeSchemaTypes(api_info, True)},
            {api: GoogleDataProviderBase::makeSchemaTypes(api_info)});
    }

    #! Returns the Discovery document of an API that is in the cache; a build of the type caches reads its input here
    /** @throw GOOGLE-SCHEMA-UNAVAILABLE the document of the API has not been cached (getSchemaInfo() caches it first)
    */
    private:internal static hash<auto> getCachedSchemaInfo(string api) {
        if (*hash<auto> info = info_map{api}) {
            return info;
        }
        throw "GOOGLE-SCHEMA-UNAVAILABLE", sprintf("no Discovery document is cached for Google API %y", api);
    }

    #! Creates the capability that runs a build of a type cache as library code; records why if it cannot be created
    /** The method is called by name, so that the module can be loaded by any %Program; the capability can only be
        created by code that no restricting sandbox governs.  If it cannot be created (the code that loaded the
        module first cannot create one), the reason is kept in \c build_error, and a domain tenant's or a restricted
        caller's first fill of a cache fails with \c DATA-PROVIDER-LIBRARY-BUILD-ERROR that names it (see
        DataProvider::runLibraryBuild()), instead of with the error of \c freeze().

        The memory of the types that the builds keep for the life of the process is charged to no caller; a caller
        can start a build for each API whose Discovery document it fetches (under its own network policy), so the
        total is bounded by the catalog of Google's Discovery APIs.

        @param callback the build, which takes the name of the API and no code or object of the caller
    */
    private:internal static *code initBuild(code callback) {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall", callback);
        } catch (hash<ExceptionInfo> ex) {
            # no capability: recorded, so that the failure of a later fill names it
            build_error = sprintf("%s: %s", ex.err, ex.desc);
        }
    }

    #! Process requests
    static private hash<auto> processRequests(string api, hash<auto> h, TypeResolverHelper unresolved) {
        hash<auto> rv;
        foreach hash<auto> i in (h.methods.pairIterator()) {
            string api_path = api + "/" + i.key;
            rv{api_path} = GoogleDataProviderBase::processRequest(api_path, i.value, unresolved);
        }
        if (h.resources) {
            foreach hash<auto> i in (h.resources.pairIterator()) {
                string api_path = api + "/" + i.key;
                rv += GoogleDataProviderBase::processRequests(api_path, i.value, unresolved);
            }
        }
        return rv;
    }

    #! Returns a hash from a Google schema description
    static hash<auto> processRequest(string key, hash<auto> info, TypeResolverHelper unresolved) {
        HashDataType request_type(AutoHashType, key);
        map request_type.addField(GoogleDataProviderBase::makeFieldFromProperty(request_type, $1.key, $1.value,
            unresolved, True)), info.parameters.pairIterator(), !$1.value."deprecated";
        if (*string ref = info.request."$ref") {
            unresolved.addRequestTypeReference(key, ref, info.required);
        } else {
            request_type.checkConvertOrNothing();
        }
        if (*string ref = info.response."$ref") {
            unresolved.addResponseTypeReference(key, ref, info.required);
        }
        return {
            "request_type": request_type,
            "http_method": info.httpMethod,
            "path": info.path,
        };
    }

    #! Returns all output schemas for the given API
    static hash<string, AbstractDataProviderType> getApi(string api) {
        hash<auto> doc = GoogleDataProviderBase::readSchemaInfo(api);
        if (!doc.kept) {
            return GoogleDataProviderBase::makeSchemaTypes(doc.info);
        }
        *hash<string, AbstractDataProviderType> rv;
        if (rv = output_schema_map{api}) {
            return rv;
        }
        # built as library code for any caller, as the request types are (qore#8971)
        return DataProvider::runLibraryBuild(output_schema_build,
            \GoogleDataProviderBase::buildOutputSchemas(), (api,), build_error);
    }

    #! Builds and caches the output schemas of an API from its cached Discovery document (see buildRequestInfo())
    private:internal static hash<string, AbstractDataProviderType> buildOutputSchemas(string api) {
        hash<auto> api_info = GoogleDataProviderBase::getCachedSchemaInfo(api);

        AutoLock al(m);
        # check again in the lock
        if (*hash<string, AbstractDataProviderType> rv = output_schema_map{api}) {
            return rv;
        }

        return GoogleDataProviderBase::getOutputSchemaMap(api, api_info);
    }

    #! Returns all input schemas for the given API
    static hash<string, AbstractDataProviderType> getInputSchemasForApi(string api) {
        hash<auto> doc = GoogleDataProviderBase::readSchemaInfo(api);
        if (!doc.kept) {
            return GoogleDataProviderBase::makeSchemaTypes(doc.info, True);
        }
        *hash<string, AbstractDataProviderType> rv;
        if (rv = input_schema_map{api}) {
            return rv;
        }
        # built as library code for any caller, as the request types are (qore#8971)
        return DataProvider::runLibraryBuild(input_schema_build,
            \GoogleDataProviderBase::buildInputSchemas(), (api,), build_error);
    }

    #! Builds and caches the input schemas of an API from its cached Discovery document (see buildRequestInfo())
    private:internal static hash<string, AbstractDataProviderType> buildInputSchemas(string api) {
        hash<auto> api_info = GoogleDataProviderBase::getCachedSchemaInfo(api);

        AutoLock al(m);
        # check again in the lock
        if (*hash<string, AbstractDataProviderType> rv = input_schema_map{api}) {
            return rv;
        }

        return GoogleDataProviderBase::getInputSchemaMap(api, api_info);
    }

    #! Creates the types of the schemas of a Discovery document
    private:internal static hash<string, AbstractDataProviderType> makeSchemaTypes(hash<auto> api_info,
            *bool for_input) {
        # create types from the schema
        TypeResolverHelper unresolved();
        hash<string, AbstractDataProviderType> schema = map {
            $1.key: GoogleDataProviderBase::makeTypeFromSchemaInfo($1.key, $1.value, unresolved, for_input)
        }, api_info.schemas.pairIterator();

        # resolve all unresolved types
        unresolved.resolve(schema);
        return schema;
    }

    #! Creates the input schema map for the given API (process-wide: only this class's code changes it, issue #6838)
    private:internal static hash<string, AbstractDataProviderType> getInputSchemaMap(string api,
            hash<auto> api_info) {
        hash<string, AbstractDataProviderType> schema = GoogleDataProviderBase::makeSchemaTypes(api_info, True);

        # the types are shared by every caller of the module, which cannot change them (qore#6843, qore#6863)
        GoogleDataProviderBase::freezeTypes(schema);

        # save and return the schema info
        return input_schema_map{api} = schema;
    }

    #! Creates the output schema map for the given API (process-wide: only this class's code changes it, issue #6838)
    private:internal static hash<string, AbstractDataProviderType> getOutputSchemaMap(string api,
            hash<auto> api_info) {
        hash<string, AbstractDataProviderType> schema = GoogleDataProviderBase::makeSchemaTypes(api_info);

        # the types are shared by every caller of the module, which cannot change them (qore#6843, qore#6863)
        GoogleDataProviderBase::freezeTypes(schema);

        # save and return the schema info
        return output_schema_map{api} = schema;
    }

    #! Returns the complete Discovery document for an API
    /** Calendar and Gmail use the versioned documents shipped with this module. Other APIs use live discovery
        only outside static metadata collection; unversioned runtime cache entries cannot qualify an index.

        A document is kept for the process, for every caller, if every server on the way to it was reached over HTTPS:
        those of the list of APIs, of the document, and of each redirect.  Any other document is given to the caller
        and requested again by each later call that needs it, and the list of APIs too if it did not come over HTTPS all
        the way; a data provider needs the document more than once.  Such an API is slower, and two calls can get
        different documents if the server's answer changes.

        @param api Google API name
        @return the complete Discovery document
        @throw GOOGLE-SCHEMA-UNAVAILABLE no pinned document exists during static metadata collection
        @par Example
        @code{.py}
hash<auto> calendar = GoogleDataProviderBase::getSchemaInfo("calendar");
        @endcode
    */
    static hash<auto> getSchemaInfo(string api) {
        return GoogleDataProviderBase::readSchemaInfo(api).info;
    }

    #! Returns the Discovery document of an API and tells if it is kept
    /** @return a hash with the keys \c info, the document, and \c kept, @ref True if the document is in the cache

        @throw GOOGLE-SCHEMA-UNAVAILABLE no pinned document exists during static metadata collection
    */
    private:internal static hash<auto> readSchemaInfo(string api) {
        if (DataProviderStaticMetadataHelper::get() && !Priv::ShippedGoogleSchemas.hasKey(api)) {
            throw "GOOGLE-SCHEMA-UNAVAILABLE", sprintf("no pinned Discovery document for Google API %y; "
                "live discovery is disabled during static metadata collection", api);
        }
        if (*hash<auto> info = info_map{api}) {
            return {"info": info, "kept": True};
        }
        if (*hash<auto> info = Priv::ShippedGoogleSchemas{api}) {
            AutoLock al(m);
            return {"info": info_map{api} ?? (info_map{api} = info), "kept": True};
        }

        hash<auto> location = GoogleDataProviderBase::readUrlForApi(api);
        string disc_url = location.url;
        hash<UrlInfo> url_info = parse_url(disc_url);
        # the TLS certificate and host name of a server are verified with the system's CA certificates in every
        # process-wide TLS verification mode; an answer that did not come over HTTPS all the way is not kept
        # tls-options: none - the Discovery service, verified with the system's CAs
        RestClientIo::RestClientIo rest(RestClient::rest_service_tls_options({
            # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
            "url": sprintf("%s://%s%s", url_info.protocol, format_url_host(url_info.host),
                exists url_info.port ? sprintf(":%d", url_info.port) : ""),
            "timeout": InitTimeout,
            "connect_timeout": InitTimeout,
        }, NOTHING, True));

        # otherwise load it
        hash<auto> response;
        {
            on_error rethrow $1.err, sprintf("%s (url: %y)", $1.desc, disc_url);
            response = rest.restGet(url_info.path);
        }
        hash<auto> api_info = response.body;
        bool keep = location.kept && FileLocationHandler::isHttpsOnly(response.effective_url,
            response.redirects);

        # Another caller may have completed discovery while this request was in flight. Keep the first
        # published document, so its already-resolved types and request paths retain the same revision.
        AutoLock al(m);
        if (*hash<auto> info = info_map{api}) {
            return {"info": info, "kept": True};
        }
        if (keep) {
            info_map{api} = api_info;
        }
        return {"info": api_info, "kept": keep};
    }

    #! Publishes the Discovery document of an API in the process-wide cache
    /** For a subclass that has the document without fetching it, such as a test fixture with a synthetic API.  The
        first document published for an API is kept, as with getSchemaInfo(), so that the types and request paths
        already built from it stay consistent; the document is then used for every caller of the module.

        @param api the Google API name
        @param info the Discovery document of the API

        @return the document of the API in the cache: \a info, or the document published for it before

        @throw SANDBOX-REGISTRATION-ERROR code that is restricted or acts for restricted code cannot publish a document,
        as the cache is process-wide (see @ref sandbox_process_wide_registries); code that a sandbox governs registers
        only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())

        @since GoogleDataProvider 2.2
    */
    private static hash<auto> registerSchemaInfo(string api, hash<auto> info) {
        SandboxManager::checkProcessWideRegistrationOf("publish a Google API Discovery document", info);
        AutoLock al(m);
        return info_map{api} ?? (info_map{api} = info);
    }

    #! Returns a type from a Google schema description
    private static AbstractDataProviderType makeTypeFromSchemaInfo(HashDataType type, hash<auto> info,
            TypeResolverHelper unresolved, *bool for_input) {
        if (*string ref = info."$ref") {
            return unresolved.addReference(type, ref, info.required);
        }
        return GoogleDataProviderBase::makeTypeFromSchemaInfo("Additional Properties", info, unresolved, for_input);
    }

    #! Returns a type from a Google schema description
    private static AbstractDataProviderType makeTypeFromSchemaInfo(ListDataType type, string key, hash<auto> info,
            TypeResolverHelper unresolved, *bool for_input) {
        if (*string ref = info."$ref") {
            return unresolved.addReference(type, ref);
        }
        return GoogleDataProviderBase::makeTypeFromSchemaInfo(key, info, unresolved, for_input);
    }

    #! Returns a type from a Google schema description
    private static AbstractDataProviderType makeTypeFromSchemaInfo(QoreDataField field, hash<auto> info,
            TypeResolverHelper unresolved, *bool for_input) {
        if (*string ref = info."$ref") {
            return unresolved.addReference(field, ref);
        }
        return GoogleDataProviderBase::makeTypeFromSchemaInfo(field.getName(), info, unresolved, for_input);
    }

    #! Returns a type from a Google schema description
    private static AbstractDataProviderType makeTypeFromSchemaInfo(string key, hash<auto> info,
            TypeResolverHelper unresolved, *bool for_input) {
        switch (info.type) {
            case "object":
                return GoogleDataProviderBase::makeHashFromSchemaInfo(key, info, unresolved, for_input);

            case "array":
                return GoogleDataProviderBase::makeListFromSchemaInfo(key, info, unresolved, for_input);

            case "string": {
                switch (info.format) {
                    case "int64":
                    case "uint64":
                        return !info.required
                            ? AbstractDataProviderTypeMap."*softint"
                            : AbstractDataProviderTypeMap."softint";

                    case "google-datetime":
                    case "date":
                    case "date-time":
                        return !info.required
                            ? AbstractDataProviderTypeMap."*softdate"
                            : AbstractDataProviderTypeMap."softdate";

                    case "byte":
                        if (for_input) {
                            return !info.required
                                ? AbstractDataProviderTypeMap."*base64urlbinary"
                                : AbstractDataProviderTypeMap."base64urlbinary";
                        } else {
                            return !info.required
                                ? Base64UrlBinaryOutputOrNothingType
                                : Base64UrlBinaryOutputType;
                        }

                    case "google-duration":
                    case "google-fieldmask":
                    case NOTHING:
                        return !info.required
                            ? AbstractDataProviderTypeMap."*string"
                            : AbstractDataProviderTypeMap."string";
                }
                throw "UNKNOWN-FORMAT", sprintf("unknown string format %y", info.format);
            }

            case "boolean":
                return for_input ? (
                        !info.required
                            ? SoftBoolOrNothingDataProviderStringType
                            : SoftBoolDataProviderStringType
                    )
                    : (
                        !info.required
                            ? SoftBoolOrNothingDataProviderInputType
                            : SoftBoolDataProviderInputType
                    );

            case "number": {
                switch (info.format) {
                    case "float":
                    case "double":
                        return !info.required
                            ? AbstractDataProviderTypeMap."*softfloat"
                            : AbstractDataProviderTypeMap."softfloat";
                }
                throw "UNKNOWN-FORMAT", sprintf("unknown number format %y", info.format);
            }

            case "integer":
                return !info.required
                    ? AbstractDataProviderTypeMap."*softint"
                    : AbstractDataProviderTypeMap."softint";

            case "any":
                return AbstractDataProviderTypeMap."any";

            default:
                throw "UNSUPPORTED-TYPE", sprintf("don't know how to process Google REST type %y", info.type);
        }
    }

    #! Returns a list from a Google schema description
    static ListDataType makeListFromSchemaInfo(string key, hash<auto> info, TypeResolverHelper unresolved,
            *bool for_input) {
        ListDataType rv(key, AbstractDataProviderTypeMap{"any"}, True);
        rv.updateElementType(GoogleDataProviderBase::makeTypeFromSchemaInfo(rv, key, info.items, unresolved,
            for_input));
        return rv;
    }

    #! Returns a hash from a Google schema description
    static HashDataType makeHashFromSchemaInfo(string key, hash<auto> info, TypeResolverHelper unresolved,
            *bool for_input) {
        HashDataType rv(!info.required ? AutoHashOrNothingType : AutoHashType, key);
        map rv.addField(GoogleDataProviderBase::makeFieldFromProperty(rv, $1.key, $1.value, unresolved, for_input)),
            info.properties.pairIterator(), !$1.value."deprecated";
        if (info.additionalProperties) {
            rv.setDefaultOtherFieldType(GoogleDataProviderBase::makeTypeFromSchemaInfo(rv, info.additionalProperties,
                unresolved, for_input));
        }
        return rv;
    }

    #! Returns a hash from a Google schema description
    static QoreDataField makeFieldFromProperty(HashDataType h, string key, hash<auto> info,
            TypeResolverHelper unresolved, *bool for_input) {
        on_error rethrow $1.err, sprintf("%s (while creating field from info: %y)", $1.desc, info);
        QoreDataField rv({
            "name": key,
            "desc": info.description ?? "no description provided",
            "type": AbstractDataProviderTypeMap{"any"},
            "default_value": info."default",
        });
        if (for_input && info.location) {
            rv.setAttributes(info{"location",});
        }
        if (info{"enum"}) {
            rv.setAllowedValues(info{"enum"});
        }
        rv.updateFieldType(GoogleDataProviderBase::makeTypeFromSchemaInfo(rv, info, unresolved, for_input));
        return rv;
    }

    #! Marks the data types in a value of the caches as shared by every Program (qore#6843, qore#6863)
    /** The types are built in the call of the caller that needs them first, which can be sandboxed; see
        DataProvider::AbstractDataProviderType::freeze()
    */
    private static freezeTypes(auto v) {
        switch (v.typeCode()) {
            case NT_HASH:
                map GoogleDataProviderBase::freezeTypes($1), v.iterator();
                break;
            case NT_LIST:
                map GoogleDataProviderBase::freezeTypes($1), v;
                break;
            case NT_OBJECT:
                if (v instanceof AbstractDataProviderType) {
                    cast<AbstractDataProviderType>(v).freeze();
                } else if (v instanceof AbstractDataField) {
                    cast<AbstractDataField>(v).freeze();
                }
                break;
        }
    }

    #! Returns the URL for the given API
    static string getUrlForApi(string api) {
        return GoogleDataProviderBase::readUrlForApi(api).url;
    }

    #! Returns the URL of the Discovery document of an API and tells if it is kept
    /** @return a hash with the keys \c url and \c kept, @ref True if the URL is in the cache
    */
    private:internal static hash<auto> readUrlForApi(string api) {
        if (DataProviderStaticMetadataHelper::get()) {
            throw "GOOGLE-SCHEMA-UNAVAILABLE", sprintf("live Discovery URL lookup for Google API %y is disabled "
                "during static metadata collection", api);
        }
        *string url;
        if (url = api_map{api}) {
            return {"url": url, "kept": True};
        }

        hash<UrlInfo> url_info = parse_url(DiscoveryUrlBase);
        # the TLS certificate and host name of a server are verified with the system's CA certificates in every
        # process-wide TLS verification mode; an answer that did not come over HTTPS all the way is not kept
        # tls-options: none - the Discovery service, verified with the system's CAs
        RestClientIo::RestClientIo rest(RestClient::rest_service_tls_options({
            # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
            "url": sprintf("%s://%s%s", url_info.protocol, format_url_host(url_info.host),
                exists url_info.port ? sprintf(":%d", url_info.port) : ""),
            "timeout": InitTimeout,
            "connect_timeout": InitTimeout,
        }, NOTHING, True));
        # the API name is a query parameter value (qore#6863)
        hash<auto> response = rest.restGet(url_info.path + sprintf("?name=%s", encode_url(api, True)));
        string discovered_url = response.body.items[0].discoveryRestUrl;
        AutoLock al(m);
        if (url = api_map{api}) {
            return {"url": url, "kept": True};
        }
        bool keep = FileLocationHandler::isHttpsOnly(response.effective_url, response.redirects);
        if (keep) {
            api_map{api} = discovered_url;
        }
        return {"url": discovered_url, "kept": keep};
    }
}
}

namespace Priv {
class TypeResolverHelper {
    public {}

    private {
        #! list of request list references
        list<hash<auto>> lists;

        #! list of request hash references
        list<hash<auto>> hashes;

        #! list of request field references
        list<hash<auto>> fields;

        #! list of request type references
        list<hash<auto>> requests;

        #! list of response type references
        list<hash<auto>> responses;
    }

    addRequestTypeReference(string key, string ref, *bool required) {
        requests += {
            "key": key,
            "ref": ref,
            "required": required,
        };
    }

    addResponseTypeReference(string key, string ref, *bool required) {
        responses += {
            "key": key,
            "ref": ref,
            "required": required,
        };
    }

    AbstractDataProviderType addReference(HashDataType type, string ref, *bool required) {
        hashes += {
            "type": type,
            "ref": ref,
            "required": required,
        };
        return AbstractDataProviderTypeMap{"any"};
    }

    AbstractDataProviderType addReference(ListDataType type, string ref) {
        lists += {
            "type": type,
            "ref": ref,
        };
        return AbstractDataProviderTypeMap{"any"};
    }

    AbstractDataProviderType addReference(QoreDataField field, string ref) {
        fields += {
            "field": field,
            "ref": ref,
        };
        return AbstractDataProviderTypeMap{"any"};
    }

    resolve(hash<string, AbstractDataProviderType> schemas) {
        if (requests || responses) {
            throw "TYPE-RESOLUTION-ERROR", "resolver has 'requests' and / or 'responses' when resolving schemas";
        }

        map $1.type.updateElementType(getType($1.ref, schemas)), lists;
        map $1.type.setDefaultOtherFieldType(getType($1.ref, schemas)), hashes;
        map $1.field.updateFieldType(getType($1.ref, schemas, $1.required)), fields;
    }

    hash<auto> resolveRequests(string api, hash<auto> req,
            hash<string, hash<string, AbstractDataProviderType>> input_schema_map,
            hash<string, hash<string, AbstractDataProviderType>> output_schema_map) {
        if (lists || hashes || fields) {
            throw "TYPE-RESOLUTION-ERROR", "resolver has 'lists' and / or 'hashes' and / or 'fields' when resolving "
                "requests";
        }

        foreach hash<auto> h in (requests) {
            AbstractDataProviderType type = getType(h.ref, input_schema_map{api}, h.required);
            if (*hash<string, AbstractDataField> fields = type.getFields()) {
                map req{h.key}.request_type.addField($1), fields.iterator();
            }
            req{h.key}.request_type.checkConvertOrNothing();
        }

        foreach hash<auto> h in (responses) {
            req{h.key}.response_type = getType(h.ref, output_schema_map{api}, h.required);
        }
        return req;
    }

    static AbstractDataProviderType getType(string ref, hash<string, AbstractDataProviderType> schemas, *bool required) {
        *AbstractDataProviderType type = schemas{ref};
        if (!type) {
            throw "REFERENCE-ERROR", sprintf("type reference %y cannot be resolved; known types: %y", ref,
                keys schemas);
        }
        return required ? type : type.getOrNothingType();
    }
}
}
