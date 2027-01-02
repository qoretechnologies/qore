# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpenApi3DataProvider module definition

/* OpenApi3DataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! The OpenAPI 3 data provider class
public class OpenApi3DataProvider inherits OpenApi3DataProviderCommon {
    public {
        #! current URI path
        string uri_path = "/";

        #! The value to returns as the name of the object
        string display_name;

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "OpenApi3DataProvider",
            "supports_read": False,
            "supports_create": False,
            "supports_update": False,
            "supports_upsert": False,
            "supports_delete": False,
            "supports_native_search": False,
            "supports_bulk_create": False,
            "supports_bulk_upsert": False,
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "search_options": NOTHING,
            "create_options": NOTHING,
            "upsert_options": NOTHING,
            "transaction_management": False,
            "supports_schema": True,
            "schema_type": "openapi3",
            "children_can_support_apis": True,
            "children_can_support_records": False,
            "children_can_support_observers": False,
        };

        #! Constructor options
        const ConstructorOptions = {
            "lax_parsing": <DataProviderOptionInfo>{
                "display_name": "OpenAPI 3 lax parsing",
                "short_desc": "Sets lax parsing for OpenAPI 3 schemas",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True` then common errors in OpenAPI 3 schemas will be ignored; some schemas with "
                    "errors will be able to be used; this option is not recommended; it will not parse "
                    "all bad OpenAPI 3 schemas; schemas should be corrected instead of setting this option",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(new Type("AbstractRestClient"), NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "The REST client object to use for API calls; accepts either a "
                    "`RestClient` (synchronous HTTP/1.x transport) or a `RestClientIo` (async "
                    "transport supporting HTTP/1.x, HTTP/2, and HTTP/3 with connection multiplexing "
                    "on HTTP/2 and HTTP/3) — both implement `AbstractRestClient`. `RestClientIo` is "
                    "the recommended transport for new code and is the only transport that supports "
                    "HTTP/2 and HTTP/3. If a `url` option is also provided, a sibling client is built "
                    "via `AbstractRestClient::copyWithUrl()` so the supplied object is not mutated",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the `RestClientIo` constructor; only used if a `RestClientIo` object "
                    "is created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "schema": <DataProviderOptionInfo>{
                "display_name": "Schema",
                "short_desc": "The OpenAPI 3 schema file or object",
                "type": (
                    AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromFile: True,
                    }),
                    AbstractDataProviderType::get(new Type("OpenApi3Schema")),
                ),
                "desc": "The OpenAPI 3 schema file or object; a string is the text or the location of a schema: it is a "
                    "text if it is longer than 1024 bytes, has a line break (except in a `data://` location and at the "
                    "end of a URL) or begins as a schema does (ex: with `{` or `openapi:`); use `schema_location` "
                    "for a string that is always a location",
                "required_groups": ("schema",),
            },
            "schema_location": <DataProviderOptionInfo>{
                "display_name": "Schema location",
                "short_desc": "The OpenAPI 3 schema source URL",
                "type": (
                    AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromLocation: True,
                    }),
                ),
                "desc": "The OpenAPI 3 schema source URL",
                "required_groups": ("schema",),
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to connect to",
                "type": AbstractDataProviderType::get(StringType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "The URL to the REST server; overrides any URL in the schema or in any REST client "
                    "object passed as an option. When both `restclient` and `url` are provided, a sibling "
                    "client is built via `AbstractRestClient::copyWithUrl()` — the supplied client is not "
                    "mutated",
            },
        };

        #! Hash of HTTP Methods
        const HttpMethods = {
            "GET": True,
            "PUT": True,
            "PATCH": True,
            "POST": True,
            "DELETE": True,
        };
    }

    private {
        #! hash of valid paths
        hash<auto> path_tree;
    }

    #! Private constructor; used when traversing the tree
    private constructor(hash<auto> path_tree, string uri_path, OpenApi3Schema schema, *AbstractRestClient rest)
            : OpenApi3DataProviderCommon(rest) {
        self.path_tree = path_tree;
        self.uri_path = uri_path;
        self.schema = schema;

        # the name of the child for a path's trailing slash is the empty segment after it
        display_name = OpenApi3::PathComponent::splitPath(uri_path).last() ?? "";
    }

    #! Creates the object from the arguments
    constructor(OpenApi3Schema schema, *AbstractRestClient rest) : OpenApi3DataProviderCommon(rest) {
        setSchema(schema);
        setupTree();
    }

    #! Creates the object from constructor options
    /** @param options constructor options; must include \c schema or \c schema_location

        @throw CONSTRUCTOR-ERROR neither \c schema nor \c schema_location was given, \c schema has an unsupported type,
        or an option is invalid
    */
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.lax_parsing) {
            copts.lax_parsing = LM_ALL;
        }
        if (!copts.schema.val() && !copts.schema_location.val()) {
            throw "CONSTRUCTOR-ERROR", "No 'schema' or 'schema_location' option given";
        }
        if (exists copts.schema) {
            switch (copts.schema.typeCode()) {
                case NT_STRING:
                    # determine if the string is inline content or a location
                    if (isSchemaSourceString(copts.schema)) {
                        setSchema(OpenApi3Loader::fromString(copts.schema, NOTHING,
                            {"parse_flags": copts.lax_parsing}));
                    } else {
                        setSchema(OpenApi3Loader::fromUrl(copts.schema, NOTHING,
                            {"parse_flags": copts.lax_parsing}));
                    }
                    break;
                case NT_OBJECT:
                    setSchema(copts.schema);
                    break;
                default:
                    throw "CONSTRUCTOR-ERROR", sprintf("Unsupported schema type: %y", copts.schema.type());
            }
        } else {
            setSchema(OpenApi3Loader::fromUrl(copts.schema_location, NOTHING,
                {"parse_flags": copts.lax_parsing}));
        }

        if (copts.restclient) {
            rest = copts.restclient;
            if (rest instanceof RestClientIo && rest.getValidator() instanceof NullRestSchemaValidator
                    && (copts.url || !SandboxManager::isObjectOwnedByCaller(rest))) {
                # a sibling with the schema: the client for another URL is one, and a client that the caller was lent
                # is not given the schema, which would run in the requests of its other users (qore#9686)
                rest = cast<RestClientIo>(rest).copyWithValidator(schema);
            }
            checkRestClient(rest);
        }

        if (!rest) {
            if (copts.url || copts.restclient_options) {
                hash<auto> opts;
                opts += copts.restclient_options + {
                    "validator": schema,
                };
                if (copts.url) {
                    opts.url = copts.url;
                }
                rest = new RestClientIo(opts);
            }
        } else if (copts.url) {
            # RestClientIo is immutable by URL — build a sibling pointed at the
            # new URL via copyWithUrl() instead of mutating the supplied client
            rest = rest.copyWithUrl(copts.url);
        }

        setupTree();
    }

    #! Returns the data provider name
    string getName() {
        return display_name;
    }

    #! Returns True if a string option is the text of a schema rather than its location
    private static bool isSchemaSourceString(string schema_str) {
        return schema_str.size() > 1024 || RestSchemaLoader::isSchemaText(schema_str)
            || trim(schema_str) =~ /^(%YAML|\[|openapi\s*:|"openapi"\s*:)/i;
    }

    #! Returns the data provider description
    *string getDesc() {
        string url;
        if (rest) {
            url = rest.getUrl();
        } else {
            try {
                url = schema.getTargetUrl();
            } catch (hash<ExceptionInfo> ex) {
                url = "http://localhost";
                if (schema.basePath) {
                    url += schema.basePath;
                }
            }
        }
        return sprintf("OpenAPI 3 data provider for URL `%s` and URI path `%s`", get_masked_url(url), uri_path);
    }

    #! Sets the schema and display name
    private setSchema(OpenApi3Schema schema) {
        self.schema = schema;
        display_name = schema.info.title;
        display_name =~ s/\//-/g;
    }

    #! Checks the REST client
    private checkRestClient(AbstractRestClient rest) {
        # RestClientIo always has a validator installed (defaults to
        # NullRestSchemaValidator); treat the null validator as "no schema"
        AbstractRestSchemaValidator validator = rest.getValidator();
        if (validator instanceof NullRestSchemaValidator) {
            # only the owner of a client gives it a validator, which runs in the requests of its other users
            if (!SandboxManager::isObjectOwnedByCaller(rest)) {
                throw "SANDBOX-OBJECT-ACCESS-ERROR", sprintf("the REST client provided in %s::constructor() has no "
                    "schema, and code that is sandboxed or acts for sandboxed code cannot set the schema of a client "
                    "that its sandbox did not create; use a client created with the schema in its \"validator\" option, "
                    "a RestClientIo client, which is used in a copy with the schema, or the \"url\" and "
                    "\"restclient_options\" options instead of the client", self.className());
            }
            rest.setValidator(schema);
        } else if (validator.getHash() != schema.getHash()) {
            throw "CONSTRUCTOR-ERROR", sprintf("REST client provided in %s::constructor() is configured with a "
                "different REST validator schema than %y required by this data provider", self.className(),
                getName());
        }
    }

    #! Sets up the navigator path tree from the schema paths
    private setupTree() {
        hash<string, list<string>> paths = schema.getPathOperationHash();
        foreach hash<auto> i in (paths.pairIterator()) {
            # ignore paths with no operations
            if (!i.value) {
                continue;
            }
            code do_ref = sub (reference<auto> ref, list<string> path_elements, int offset = 0) {
                if (!path_elements) {
                    return;
                }
                *string path_element = path_elements[offset];
                # check for wildcards
                if (path_element =~ /^{.*}$/) {
                    path_element = "*";
                }
                if (!exists ref{path_element}) {
                    ref{path_element} = {};
                }
                if (++offset == path_elements.size()) {
                    return;
                }
                do_ref(\ref{path_element}, path_elements, offset);
            };

            # a path ending in a slash has a child for its empty last segment: "/a/" is not "/a"
            do_ref(\path_tree, OpenApi3::PathComponent::splitPath(i.key));
        }
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        *list<string> rv = keys path_tree;

        # now try to add operations
        *PathItemObject pio = schema.paths.tryMatch(uri_path);
        if (pio) {
            rv += map $1.upr(), pio.getMethods();
        }

        return rv;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        if (exists path_tree{name}) {
            return getChildIntern(name);
        }

        # try to match an operation
        *PathItemObject pio;
        if (schema.paths) {
            pio = schema.paths.tryMatch(uri_path, name);
        }
        if (pio) {
            try {
                return new OpenApi3RequestDataProvider(schema, rest, uri_path, pio,
                    pio.getOperation(name.lwr(), uri_path));
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "INVALID-METHOD") {
                    rethrow ex.err, sprintf("%s (while resolving %y %y)", ex.desc, name, uri_path);
                }
            }
        }

        if (exists path_tree."*") {
            return getChildIntern("*", name);
        }
    }

    #! Returns the child provider for the given path component
    private AbstractDataProvider getChildIntern(string name, *string real_name) {
        # every component adds a segment, including the empty one after a trailing slash
        string new_uri_path = (uri_path == "/" ? "" : uri_path) + "/" + (real_name ?? name);
        return new OpenApi3DataProvider(path_tree{name}, new_uri_path, schema, rest);
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the schema supporting this data provider
    private object getSchemaObjectImpl() {
        return schema;
    }
}
} # end public namespace OpenApi3DataProvider
