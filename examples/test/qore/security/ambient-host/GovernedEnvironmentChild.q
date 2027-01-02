#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of env-vars-governed-callers.qtest, in a process that has the variable QGOV_DIR from its start, as modules
# take the environment when they are loaded: a directory with data.txt, data.csv, data.json, swagger.json and key.json;
# prints a JSON hash of the results by caller and operation

%modern
%no-child-restrictions

%requires ../../../LiveProviderTest.qm
%requires Util
%requires json
%requires FileLocationHandler
%requires ConnectionProvider
%requires FileDataProvider
%requires CsvUtil
%requires JsonFileDataProvider
%requires Logger
%requires RestClient
%requires ServerSentEventClient
%requires UrlDownloader
%requires GoogleDocumentAiRestClient
%requires GoogleDocumentAiDataProvider
%requires VertexAiDataProvider
%requires GoogleCloudStorageDataProvider
%requires HttpServer
%requires HttpServerUtil
%requires YamlDocumentDataProvider
%requires Swagger
%requires OpenApi3
%requires AsyncApi

string sub search(AbstractDataProvider provider) {
    return (map $1.a.toString(), provider.searchRecords()).join(",");
}

string sub directory(AbstractConnection conn) {
    Dir d = conn.get();
    return d.exists() ? "found" : "not found: " + d.path();
}

string sub rest(AbstractConnection conn) {
    conn.get(False);
    return "client";
}

#! the key file is read, and it has a type that is not supported
string sub key(GoogleDocumentAiRestClientIo client) {
    client.restGet("/v1/check");
    return "sent";
}

string sub check(string location) {
    FileLocationHandler::checkEnvironmentReferences(location);
    return "checked";
}

string sub write(AbstractDataProvider provider) {
    provider.createRecord({"a": 1});
    provider.commit();
    return "written";
}

#! as key()
string sub embed(AbstractDataProvider provider) {
    provider.doRequest({"model": "m", "instances": ({"content": "x"},)});
    return "sent";
}

#! the objects that keep a text with a reference
const Objects = {
    "CSV provider": {
        "create": object sub () {
            return new CsvReadDataProvider({"path": "$QGOV_DIR/data.csv", "header_names": True});
        },
        "use": string sub (object o) { return search(o); },
    },
    "CSV provider, file URL": {
        "create": object sub () { return new CsvReadDataProvider({"path": "file://$QGOV_DIR/data.csv",
            "header_names": True}); },
        "use": string sub (object o) { return search(o); },
    },
    "JSON provider": {
        "create": object sub () { return new JsonFileReadDataProvider({"path": "$QGOV_DIR/data.json"}); },
        "use": string sub (object o) { return search(o); },
    },
    "JSON writer": {
        "create": object sub () { return new JsonFileWriteDataProvider({"path": "$QGOV_DIR/out.json"}); },
        "use": string sub (object o) { return write(o); },
    },
    "YAML writer": {
        "create": object sub () { return new YamlDocumentWriteDataProvider({"path": "$QGOV_DIR/out.yaml"}); },
        "use": string sub (object o) { return write(o); },
    },
    "directory connection": {
        "create": object sub () { return new FilesystemConnection("d", "d", "dir://$QGOV_DIR"); },
        "use": string sub (object o) { return directory(o); },
    },
    "connection option": {
        "create": object sub () {
            return new RestConnection("r", "r", "rest://127.0.0.1:1", {}, {"swagger": "$QGOV_DIR/swagger.json"});
        },
        "use": string sub (object o) { return rest(o); },
    },
    "connection option for OpenAPI": {
        "create": object sub () {
            return new RestConnection("r", "r", "rest://127.0.0.1:1", {}, {"openapi3": "$QGOV_DIR/openapi.json"});
        },
        "use": string sub (object o) { return rest(o); },
    },
    "key of a client": {
        "create": object sub () {
            return new GoogleDocumentAiRestClientIo({"url": "http://127.0.0.1:1", "gcp_project_id": "p",
                "gcp_sa_json_path": "$QGOV_DIR/key.json"});
        },
        "use": string sub (object o) { return key(o); },
    },
    "key of a provider": {
        "create": object sub () {
            return new VertexAiDataProvider({"gcp_project_id": "p", "gcp_region": "us-central1",
                "gcp_sa_json_path": "$QGOV_DIR/key.json"});
        },
        # the child that the user of the provider asks for takes the location of the provider
        "use": string sub (object o) { return embed(o.getChildProviderEx("embed")); },
    },
    "key of a provider with a client": {
        "create": object sub () {
            return new VertexAiEmbedDataProvider(new RestClientIo({"url": "http://127.0.0.1:1"}), "p", "us-central1",
                "$QGOV_DIR/key.json");
        },
        "use": string sub (object o) { return embed(o); },
    },
    "key of an LLM provider": {
        "create": object sub () {
            return new VertexAiLlmProvider(<QoreLlmUtils::LlmBackendConfig>{"mode": "vertex-ai", "model": "m",
                "provider_options": {"gcp_project_id": "p", "gcp_sa_json_path": "$QGOV_DIR/key.json"}});
        },
        "use": string sub (object o) {
            o.getRequestHeaders();
            return "sent";
        },
    },
    "key of a storage provider": {
        "create": object sub () {
            return new GoogleCloudStorageDataProvider({"gcp_project_id": "p",
                "gcp_sa_json_path": "$QGOV_DIR/key.json"});
        },
        "use": string sub (object o) {
            o.getChildProviderEx("list-buckets").doRequest({});
            return "sent";
        },
    },
    "key of a connection": {
        "create": object sub () {
            return new GoogleDocumentAiRestConnection("k", "k", "google-documentai://us-documentai.googleapis.com", {},
                {"gcp_project_id": "p", "gcp_sa_json_path": "$QGOV_DIR/key.json"});
        },
        "use": string sub (object o) { return key(o.getAsync(False)); },
    },
    "certificate of a listener": {
        "create": object sub () {
            HttpServer server();
            on_error delete server;
            server.addListener(<HttpListenerOptionInfo>{
                "name": "listener",
                "node": "127.0.0.1",
                "service": 0,
                "cert_loc": "$QGOV_DIR/cert.pem",
                "key_loc": "file://$QGOV_DIR/cert-key.pem",
            });
            return server;
        },
        "use": string sub (object o) {
            o.reloadListenerCertificate(o.getListeners().firstKey().toInt());
            return "reloaded";
        },
    },
    "event connection option": {
        "create": object sub () {
            return new ServerSentEventConnection("e", "e", "sse://127.0.0.1:1/x", {},
                {"asyncapi": "$QGOV_DIR/asyncapi.json"});
        },
        "use": string sub (object o) { return rest(o); },
    },
    "file provider root": {
        "create": object sub () { return new FileDataProvider({"root": "$QGOV_DIR"}); },
        "use": string sub (object o) { return "created"; },
    },
    "log file": {
        "create": object sub () {
            return new LoggerAppenderFileRotate("r", new LoggerLayoutPattern(), "/%E{QGOV_NAME}/x.log");
        },
        "use": string sub (object o) { return o.getFileName(); },
    },
};

#! the operations with a text that has a reference, as library code does them for its caller
const Operations = {
    "text": string sub () { return substitute_env_vars("$QGOV_NAME|${QGOV_NAME}|$(QGOV_NAME)"); },
    "text in braces": string sub () { return substitute_env_vars("${QGOV_NAME}"); },
    "text in parentheses": string sub () { return substitute_env_vars("$(QGOV_NAME)"); },
    "unset variable": string sub () { return substitute_env_vars("a${QGOV_UNSET}b"); },
    "no reference": string sub () { return substitute_env_vars("5 $ or $5 or ${ or $("); },
    "path": string sub () { return substitute_path_env_vars("/$QGOV_NAME/data.txt"); },
    "path in braces": string sub () { return substitute_path_env_vars("/${QGOV_NAME}/data.txt"); },
    "path in parentheses": string sub () { return substitute_path_env_vars("/$(QGOV_NAME)/data.txt"); },
    "path without a reference": string sub () { return substitute_path_env_vars("/5 $ or $5 or $_x or ${ or $("); },
    "file URL": string sub () { return get_file_from_url("file://$QGOV_DIR/data.txt"); },
    "location": string sub () { return FileLocationHandler::getTextFileFromLocation("file://$QGOV_DIR/data.txt"); },
    "location without a scheme": string sub () {
        return FileLocationHandler::getTextFileFromLocation("$QGOV_DIR/data.txt");
    },
    "check of a location": string sub () {
        return check("file:///$QGOV_NAME/$5.txt{encoding=UTF-8}");
    },
    "options of a location": string sub () {
        return check("file:///x.txt{encoding=$QGOV_NAME}");
    },
    "location with a password": string sub () {
        return check("file://user:$QGOV_NAME@host/x.txt");
    },
    "location of another scheme": string sub () {
        return check("https://example.com/$QGOV_NAME");
    },
    "output location": string sub () {
        FileLocationHandler::getOutputStreamForLocation("file://$QGOV_DIR/out.txt");
        return "opened";
    },
    # a field of a request
    "profile request": string sub () {
        return new CsvProfileDataProvider().doRequest({"path": "$QGOV_DIR/data.csv"}).typeCode() == NT_HASH
            ? "profiled" : "no result";
    },
    "download": string sub () {
        UrlDownloader::UrlDownloader dl(<UrlDownloader::UrlDownloadOptions>{"output": "-"});
        StringOutputStream os();
        dl.download("file://$QGOV_DIR/data.txt", NOTHING, os);
        return os.getData();
    },
};

#! The texts of objects of the host that show a location: always as it was given
const Shown = {
    "name of a provider": string sub () { return ShownObjects.json.getName(); },
    "description of a provider": string sub () { return ShownObjects.json.getDesc(); },
    "name of a writer": string sub () { return ShownObjects.writer.getName(); },
    "options of a connection": string sub () { return ShownObjects.rest.getRealOptions().swagger; },
    "information of a connection": string sub () { return ShownObjects.rest.getInfo().opts.swagger; },
    "configuration of a connection": string sub () { return ShownObjects.rest.getConfigHash().opts.swagger; },
    "options for a client of a connection": string sub () {
        return ShownObjects.rest.getConnectionOptions().swagger;
    },
    "options of a client": string sub () { return ShownObjects.client.getConstructorOptions().swagger; },
};

our hash<string, object> ShownObjects = {
    "json": new JsonFileReadDataProvider({"path": "$QGOV_DIR/data.json"}),
    "writer": new JsonFileWriteDataProvider({"path": "$QGOV_DIR/shown.json"}),
    "rest": new RestConnection("r", "r", "rest://127.0.0.1:1", {}, {"swagger": "$QGOV_DIR/swagger.json"}),
    "client": new RestClientIo({"url": "http://127.0.0.1:1", "swagger": "$QGOV_DIR/swagger.json"}),
};

#! Schema documents with a reference to a file whose path names a variable, plain and written with an escape
const Documents = {
    "swagger": "{\"swagger\": \"2.0\", \"info\": {\"title\": \"t\", \"version\": \"1\"}, \"paths\": {\"/a\": {\"get\": "
        "{\"responses\": {\"200\": {\"description\": \"ok\", \"schema\": {\"$ref\": \"%s\"}}}}}}}",
    "openapi3": "{\"openapi\": \"3.0.0\", \"info\": {\"title\": \"t\", \"version\": \"1\"}, \"paths\": {\"/a\": "
        "{\"get\": {\"responses\": {\"200\": {\"description\": \"ok\", \"content\": {\"application/json\": "
        "{\"schema\": {\"$ref\": \"%s\"}}}}}}}}}",
    "asyncapi": "{\"asyncapi\": \"3.0.0\", \"info\": {\"title\": \"t\", \"version\": \"1\"}, \"channels\": {\"c\": "
        "{\"address\": \"c\", \"messages\": {\"m\": {\"payload\": {\"$ref\": \"%s\"}}}}}}",
    "swagger in YAML": "swagger: \"2.0\"\ninfo: {title: t, version: \"1\"}\npaths:\n  /a:\n    get:\n      responses:\n"
        "        \"200\":\n          description: ok\n          schema: {\"$ref\": \"%s\"}\n",
};
const References = {
    "swagger": ("/x/$QGOV_NAME/s.json#/a", "/x/\\u0024QGOV_NAME/s.json#/a"),
    "openapi3": ("/x/$QGOV_NAME/s.json#/a", "/x/\\u0024QGOV_NAME/s.json#/a"),
    "asyncapi": ("/x/$QGOV_NAME/s.json#/a", "/x/\\u0024QGOV_NAME/s.json#/a"),
    "swagger in YAML": ("/x/$QGOV_NAME/s.json#/a", "/x/\\x24QGOV_NAME/s.json#/a"),
};

#! Serves the schema documents
class DocumentHandler inherits HttpServer::AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx,
            hash<auto> hdr, *data body) {
        (*string kind, *string index) = (cx.url.path =~ x/^\/?([^\/]+)\/(\d+)/);
        return <HttpResponseInfo>{
            "code": 200,
            "body": sprintf(Documents{decode_url(kind)}, References{decode_url(kind)}[index.toInt()]),
        };
    }
}

#! Reads a schema document as the factories do it
string sub schema(string kind, *string text, *string url) {
    switch (kind) {
        case "swagger":
        case "swagger in YAML":
            exists url ? SwaggerLoader::fromUrl(url) : SwaggerLoader::fromString(text);
            break;
        case "openapi3":
            exists url ? OpenApi3Loader::fromUrl(url) : OpenApi3Loader::fromString(text);
            break;
        case "asyncapi":
            exists url ? AsyncApi::AsyncApi3Loader::fromUrl(url) : AsyncApi::AsyncApi3Loader::fromString(text);
            break;
    }
    return "read";
}

#! a Program whose sandbox governs the calls
Program sub governor(code<nothing(SandboxManager)> config, int options = 0) {
    Program p(PO_NEW_STYLE | options);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    config(sm);
    p.setSandboxManager(sm);
    return p;
}

const Governors = {
    "interface": governor(nothing sub (SandboxManager sm) {
        sm.setEnforcementLevel(QSEL_CODE_SAFETY);
        sm.setUncontrolledApiPolicy(True);
    }),
    "policies": governor(nothing sub (SandboxManager sm) {
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.blockPrivateNetworks();
    }),
    # a manager with a restricted file and network policy only, as the code that governs sets nothing else
    "restricted access": governor(nothing sub (SandboxManager sm) {
        sm.setFilesystemDefaultPolicy(False);
        sm.blockPrivateNetworks();
    }),
    # the network is allowed, so that a document can be read from a server
    "no files": governor(nothing sub (SandboxManager sm) { sm.setFilesystemDefaultPolicy(False); }),
    "no external information": governor(nothing sub (SandboxManager sm) {
        sm.setFilesystemDefaultPolicy(False);
        sm.blockPrivateNetworks();
    }, PO_NO_EXTERNAL_INFO),
    # the documented form of the host's own interfaces: a sandbox that allows uncontrolled APIs restricts nothing
    "interface with a file policy": governor(nothing sub (SandboxManager sm) {
        sm.setFilesystemDefaultPolicy(False);
        sm.setUncontrolledApiPolicy(True);
    }),
    "group": governor(nothing sub (SandboxManager sm) {
        sm.setFilesystemDefaultPolicy(False);
        sm.blockPrivateNetworks();
        sm.setRawDatasourcePolicy(False);
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.setIsolationDomain("group-1");
    }),
};

code sub governed(Program p) {
    return auto sub (code call) { return SandboxManager::callGoverned(call, p); };
}

#! runs a call of the host for each caller
const Callers = {
    "host": auto sub (code call) { return call(); },
} + (map {
    $1.key: governed($1.value),
}, Governors.pairIterator()) + {
    # the host grants the access when it makes the capability
    "grant": auto sub (code call) {
        code capability = SandboxManager::createSystemPolicyCall(call);
        return SandboxManager::callGoverned(auto sub () { return capability(); }, Governors.policies);
    },
};

string sub result(code call) {
    try {
        return call();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

hash<string, hash<auto>> results;
foreach string caller in (keys Callers) {
    code run = Callers{caller};
    foreach hash<auto> i in (Operations.pairIterator()) {
        results{caller}{i.key} = result(auto sub () { return run(i.value); });
    }
    foreach hash<auto> i in (Objects.pairIterator()) {
        # the caller creates the object and uses it
        results{caller}{i.key} = result(auto sub () {
            return run(auto sub () { return i.value.use(i.value.create()); });
        });
        # the caller only creates the object
        results{caller}{i.key + " created"} = result(string sub () {
            run(i.value.create);
            return "created";
        });
        # the caller creates the object, and the host uses it later
        results{caller}{i.key + " used by the host"} = result(auto sub () {
            object made = run(i.value.create);
            return i.value.use(made);
        });
        # the host creates the object, and the caller uses it
        object o = i.value.create();
        results{caller}{i.key + " of the host"} = result(auto sub () {
            return run(auto sub () { return i.value.use(o); });
        });
    }
}
# refused before anything is replaced; the replacement of a variable that names itself may not end
foreach string caller in ("policies", "restricted access", "no files", "no external information", "group") {
    code run = Callers{caller};
    results{caller}."variable that names itself" = result(auto sub () {
        return run(auto sub () { return substitute_env_vars("$QGOV_NAMES_ITSELF"); });
    });
}

# the documents and the texts that objects of the host show
hash<string, hash<auto>> documents;
hash<string, hash<auto>> shown;
{
    HttpServer server();
    on_exit delete server;
    server.setHandler("documents", "/", NOTHING, new DocumentHandler());
    server.setDefaultHandler("documents", new DocumentHandler());
    int port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
    foreach string caller in (keys Callers) {
        code run = Callers{caller};
        foreach hash<auto> i in (References.pairIterator()) {
            foreach string ref in (i.value) {
                string text = sprintf(Documents{i.key}, ref);
                string name = sprintf("%s %d", i.key, $#);
                string url = sprintf("http://127.0.0.1:%d/%s/%d", port, encode_url(i.key, True), $#);
                documents{caller}{name} = result(auto sub () {
                    return run(auto sub () { return schema(i.key, text); });
                });
                documents{caller}{name + " from a server"} = result(auto sub () {
                    return run(auto sub () { return schema(i.key, NOTHING, url); });
                });
            }
        }
        foreach hash<auto> i in (Shown.pairIterator()) {
            shown{caller}{i.key} = result(auto sub () { return run(i.value); });
        }
    }
}
printf("%s\n", make_json({
    "results": results,
    "documents": documents,
    "shown": shown,
}));
