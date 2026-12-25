#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of api-document-locations.qtest, in a process that has the variables from its start, as modules take the
# environment when they are loaded: QDOC_DIR is a directory with the files that the documents name, and QDOC_NAME a value
# that no other text has; prints a JSON hash of the results by module, caller and check

%modern
%no-child-restrictions

%requires Util
%requires json
%requires OpenApi3
%requires Swagger
%requires HttpServer
%requires HttpServerUtil
%requires Logger

#! the locations that the documents name
const Refs = {
    "name": "$QDOC_DIR/ext.json#/S",
    "name in braces": "${QDOC_DIR}/ext.json#/S",
    "name in an error": "/zz/$QDOC_NAME/x.json#/S",
    "unset name": "/zz/$QDOC_UNSET/x.json#/S",
    "name alone": "$QDOC_NAME#/S",
    "braces in an error": "/zz/${QDOC_NAME}/x.json#/S",
    "second number sign": "a#$QDOC_NAME#/S",
    "relative": "ext.json#/S",
    "relative name": "$QDOC_NAME.json#/S",
    "nested": "nested.json#/Relative",
    "nested name": "nested.json#/Name",
    "nested name in an error": "nested.json#/Error",
};

#! the modules: how to load a document, and a document with a reference
const Modules = {
    "OpenApi3": {
        "text": object sub (string doc, *hash<auto> opts) { return OpenApi3Loader::fromString(doc, True, opts); },
        "url": object sub (string url, *hash<auto> opts) { return OpenApi3Loader::fromUrl(url, True, opts); },
        "document": hash<auto> sub (hash<auto> schema) {
            return {"openapi": "3.0.0", "info": {"title": "t", "version": "1"}, "paths": {"/x": {"get": {"responses":
                {"200": {"description": "ok", "content": {"application/json": {"schema": schema}}}}}}}};
        },
    },
    "Swagger": {
        "text": object sub (string doc, *hash<auto> opts) { return SwaggerLoader::fromString(doc, True, opts); },
        "url": object sub (string url, *hash<auto> opts) { return SwaggerLoader::fromUrl(url, True, opts); },
        "document": hash<auto> sub (hash<auto> schema) {
            return {"swagger": "2.0", "info": {"title": "t", "version": "1"}, "paths": {"/x": {"get": {"responses":
                {"200": {"description": "ok", "schema": schema}}}}}};
        },
    },
};

const Options = {"def_path": getenv("QDOC_DIR")};

#! serves the documents by the path of the request: /<module>/<name of the reference>
class DocumentHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        list<string> path = cx.raw_path.split("/");
        code document = Modules{path[1]}.document;
        return makeResponse({"Content-Type": "application/json"}, 200,
            make_json(document({"$ref": Refs{replace(path[2], "_", " ")}})));
    }
}

string sub result(code call) {
    try {
        call();
        return "OK";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

Program sub governor(bool files) {
    Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    SandboxManager sm();
    sm.setNetworkDefaultPolicy(True);
    sm.setFilesystemDefaultPolicy(files);
    p.setSandboxManager(sm);
    return p;
}

const Governor = governor(True);

code sub governed(Program p) {
    return auto sub (code call) { return SandboxManager::callGoverned(call, p); };
}

const Callers = {
    "host": auto sub (code call) { return call(); },
    "governed": governed(Governor),
    "governed without files": governed(governor(False)),
};

HttpServer http(<HttpServerOptionInfo>{"logger": new Logger("documents", LoggerLevel::getLevelError())});
on_exit http.stop();
http.setDefaultHandler("documents", new DocumentHandler());
string base = "http://127.0.0.1:" + http.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;

hash<auto> results;
foreach hash<auto> m in (Modules.pairIterator()) {
    code from_text = m.value.text;
    code from_url = m.value.url;
    code document = m.value.document;
    # a document without a reference of its own, for references that are resolved later
    string plain = make_json(document({"type": "string"}));
    foreach hash<auto> c in (Callers.pairIterator()) {
        code run = c.value;
        hash<string, string> r;
        foreach hash<auto> ref in (Refs.pairIterator()) {
            string text = make_json(document({"$ref": ref.value}));
            r{"text: " + ref.key} = result(auto sub () {
                return run(auto sub () { return from_text(text, Options); });
            });
            r{"data: " + ref.key} = result(auto sub () {
                return run(auto sub () {
                    # braces at the end of a location are its options
                    return from_url("data://" + text + "\n ", Options);
                });
            });
            r{"http: " + ref.key} = result(auto sub () {
                return run(auto sub () {
                    return from_url(base + "/" + m.key + "/" + replace(ref.key, " ", "_"), Options);
                });
            });
        }
        # the location that the caller gives
        r."location of the caller" = result(auto sub () {
            return run(auto sub () { return from_url("file://$QDOC_DIR/" + m.key + ".json"); });
        });
        # a reference that is resolved after the document was loaded, by the host and by the other code
        r."resolved by the host" = result(auto sub () {
            object schema = run(auto sub () { return from_text(plain); });
            schema.resolveSchemaObject("s", Refs."name in an error", {});
        });
        r."resolved for a document of the host" = result(auto sub () {
            object schema = from_text(plain);
            run(auto sub () { return schema.resolveSchemaObject("s", Refs."name in an error", {}); });
        });
        r."resolved in a copy" = result(auto sub () {
            object schema = run(auto sub () { return from_text(plain).copy(); });
            schema.resolveSchemaObject("s", Refs."name in an error", {});
        });
        r."resolved in a restored document" = result(auto sub () {
            object schema = run(auto sub () { return from_text(plain); });
            object restored = Serializable::deserialize(schema.serialize());
            restored.resolveSchemaObject("s", Refs."name in an error", {});
        });
        # an import callback gets the location as the document has it
        string imported;
        result(auto sub () {
            return run(auto sub () {
                return from_text(make_json(document({"$ref": Refs.name})), {"try_import": string sub (string name) {
                    imported = name;
                    return "{\"S\": {\"type\": \"string\"}}";
                }});
            });
        });
        r.imported = imported ?? "not called";
        results{m.key}{c.key} = r;
    }
}
# the code of a Program that may not read the environment, without a sandbox
{
    Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    p.parse("%modern
%requires OpenApi3
%requires Swagger
string sub load(string mod, string doc) {
    try {
        mod == \"OpenApi3\" ? OpenApi3Loader::fromString(doc, True) : SwaggerLoader::fromString(doc, True);
        return \"OK\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}
", "restricted");
    foreach hash<auto> m in (Modules.pairIterator()) {
        code document = m.value.document;
        # an error names a file without its directory for this code, so the variable is in the name of the file
        results{m.key}.restricted."text: name in an error" = p.callFunction("load", m.key,
            make_json(document({"$ref": "/zz/a$QDOC_NAME.json#/S"})));
    }
}
printf("%s\n", make_json({
    "results": results,
    "files": map {$1: get_module_hash(){$1}.filename}, keys Modules,
}));
