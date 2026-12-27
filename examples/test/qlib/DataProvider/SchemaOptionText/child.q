#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of SchemaOptionText.qtest: creates a data provider with each value of the option for a schema that the file
# values.json in the given directory has, in this directory, and prints a JSON hash of the titles of the schemas that
# the providers have, or of the errors

%modern

%requires json
%requires SwaggerDataProvider
%requires OpenApi3DataProvider
%requires AsyncApiDataProvider
%requires RestSchemaDataProvider
%requires RestClientDataProvider
%requires FileLocationHandler
%requires HttpServer
%requires HttpServerUtil
%requires Logger

#! how to get the title of the schema that the provider has with the given value of its option
const Providers = {
    "SwaggerDataProvider": string sub (string schema) { return new SwaggerDataProvider({"schema": schema}).getName(); },
    "OpenApi3DataProvider": string sub (string schema) {
        return new OpenApi3DataProvider({"schema": schema}).getName();
    },
    "AsyncApiDataProvider": string sub (string schema) {
        return new AsyncApiDataProvider({"schema": schema}).getName();
    },
    "RestSchemaDataProvider": string sub (string schema) {
        return new RestSchemaDataProvider({"schema": schema}).getName();
    },
    # the options of a REST client; no server is used
    "RestClientDataProvider": string sub (string schema) { return client_title("openapi3", schema); },
    "RestClientDataProvider swagger": string sub (string schema) { return client_title("swagger", schema); },
};

string sub client_title(string option, string schema) {
    # the classes of the schemas have the member, not their base class
    object validator = RestClientDataProvider::getRestConnection({"url": "http://127.0.0.1:1", option: schema})
        .getValidator();
    return validator.info.title;
}

#! serves the files of the current directory
class FileHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return makeResponse({"Content-Type": "application/json"}, 200,
            File::readTextFile(basename((cx.raw_path =~ x/^([^?]*)/)[0])));
    }
}

string sub result(code title, string schema) {
    try {
        return title(schema);
    } catch (hash<ExceptionInfo> ex) {
        return "error " + ex.err + ": " + ex.desc;
    }
}

chdir(ARGV[0]);
# the file has the values in base64, as JSON text would change the bytes of some of them
hash<auto> values = parse_json(File::readTextFile("values.json"));
hash<auto> results;
HttpServer http(<HttpServerOptionInfo>{"logger": new Logger("files", LoggerLevel::getLevelError())});
on_exit http.stop();
http.setDefaultHandler("files", new FileHandler());
string url = "http://127.0.0.1:" + http.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
# in jit and tiered mode, the code of the client and of the server is compiled during the first request, which can take
# longer than a request can on a busy host; this one has a limit of its own, so that no result depends on that time
FileLocationHandler::getTextFileFromLocation(url + "/plain.json{timeout=600000}");
foreach hash<auto> p in (values.pairIterator()) {
    code title = Providers{p.key};
    foreach hash<auto> i in (p.value.pairIterator()) {
        string schema = parse_base64_string(i.value.data).toString(i.value.encoding);
        results{p.key}{i.key} = result(title, i.value.http ? url + schema : schema);
    }
}
printf("%s\n", make_json({
    "results": results,
    "files": map {$1: get_module_hash(){$1}.filename}, keys Providers, $1 !~ / /,
}));
