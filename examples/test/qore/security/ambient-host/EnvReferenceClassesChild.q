#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# child of env-reference-classes.qtest: prints the result of each row as JSON.  Every way in which a connection makes a
# client gives the same result for a path as for a reference to an environment variable that the host permitted

%modern
%no-child-restrictions

%requires ../../../LiveProviderTest.qm
%requires A2aClient
%requires AgUi
%requires AwsRestClient
%requires AwsTextractRestClient
%requires BedrockRestClient
%requires CdsRestClient
%requires ConfluenceRestClient
%requires Connect
%requires ConnectDataProvider
%requires ConnectionProvider
%requires DataStreamClientIo
%requires DiscordWebSocketClient
%requires ExaRestClient
%requires FhirRestClient
%requires GcpAuth
%requires GoogleCloudStorageRestClient
%requires GoogleDocumentAiRestClient
%requires HttpClientIo
%requires HttpServer
%requires HttpServerUtil
%requires ImapClient
%requires JsonRpcClientIo
%requires JsonRpcConnection
%requires LlamaParseRestClient
%requires MailMessage
%requires McpClient
%requires MemcachedDataProvider
%requires MllpUtil
%requires OneRecordClient
%requires Pop3Client
%requires RedisDataProvider
%requires RestClient
%requires RestClientIo
%requires ServerSentEventClient
%requires SewioWebSocketClient
%requires SmtpClient
%requires UnstructuredRestClient
%requires Util
%requires VertexAiRestClient
%requires VoyageRestClient
%requires WebSocketClient
%requires YamlRpcClient
%requires YamlRpcClientIo
%requires XeroRestClient
%requires json

%requires ../../../ServiceTlsTestPki.qm

const Denied = "PERMISSION-DENIED";

#! the error for a reference that the calling code may not use
const Refused = "ENV-SUBSTITUTION-ERROR";

#! the errors for code that may not use the file system
const NoFiles = (Denied, "ILLEGAL-FILESYSTEM-ACCESS", "INVALID-FUNCTION-ACCESS");

our list<hash<auto>> results;
our string dir = ENV.QGOV_DIR;

#! the programs that the host lends its connections to
our hash<string, Program> programs = {
    "sandbox": borrower(),
    "no external information": borrower(PO_NO_EXTERNAL_INFO),
    "no file system": borrower(PO_NO_FILESYSTEM),
};

Program sub borrower(*int options) {
    Program p(PO_NEW_STYLE | (options ?? 0));
    if (!options) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        p.setSandboxManager(sm);
    }
    map p.loadModule($1), ("ConnectionProvider", "HttpClientIo", "RestClient", "RestClientIo");
    p.parse("%requires ConnectionProvider\n%requires HttpClientIo\n%requires RestClient\n%requires RestClientIo\n"
        "any sub call(object o, string method, *softlist<auto> args) {\n"
        "    return call_object_method_args(o, method, args);\n"
        "}\n"
        "sub change(object c, string option, any value) { c.opts{option} = value; }\n"
        "bool sub change_real(object c, string option, any value) {\n"
        "    try {\n"
        "        if (!exists c.real_opts) { return False; }\n"
        "    } catch (hash<ExceptionInfo> ex) {\n"
        "        if (ex.err == 'INVALID-MEMBER') { return False; }\n"
        "        rethrow;\n"
        "    }\n"
        "    c.real_opts{option} = value;\n"
        "    return True;\n"
        "}\n"
        "any sub own(string cls, string url, hash<auto> opts, string method) {\n"
        "    return call_object_method(create_object(cls, 'own', 'own', url, {}, opts), method, False);\n"
        "}\n"
        "any sub client(string cls, hash<auto> opts) { return create_object(cls, opts); }\n"
        "any sub schema(string cls, list<auto> args) {\n"
        "    object client = create_object_args(cls, args);\n"
        "    return client.getValidator().className();\n"
        "}\n"
        "any sub trust(hash<auto> opts) { return HttpClientIo::http_client_ca_trust_options(opts); }\n",
        "borrower");
    return p;
}

const Aws = {"aws_keyid": "none", "aws_secret": "none", "aws_region": "us-east-1"};

#! the connection classes, with the options that they need
const Classes = {
    "A2aConnection": {"url": "a2as"},
    "AgUiConnection": {"url": "aguis"},
    "AwsRestConnection": {"url": "awsrests", "opts": Aws + {"aws_service": "s3"}},
    "AwsTextractRestConnection": {"url": "aws-textract", "opts": Aws},
    "BedrockRestConnection": {"url": "bedrock", "opts": Aws},
    "ConnectConnection": {"url": "connects", "opts": {"use_discovery": False}},
    "DataStreamConnectionIo": {"url": "datastreams"},
    "DiscordWebSocketConnection": {"url": "discordwss", "opts": {"token": "none"}},
    "ExaRestConnection": {"url": "exa", "opts": {"apikey": "none"}},
    "FhirRestConnection": {"url": "fhirs"},
    "FtpConnection": {"url": "ftps", "user": True, "ways": {
        "getDataProvider": ("ftppoller", {"mask": "*"}),
        "getFileLocationRedirect": ("x", False),
    }},
    "GoogleCloudStorageRestConnection": {"url": "gcs", "opts": {
        "gcp_access_token": "none", "gcp_project_id": "p1",
    }},
    "GoogleDocumentAiRestConnection": {"url": "google-documentai", "opts": {
        "gcp_project_id": "1", "gcp_region": "us",
    }},
    "HttpConnection": {"url": "https"},
    "ImapConnection": {"url": "imaps", "user": True},
    "JsonRpcConnection": {"url": "jsonrpcs"},
    "JsonRpcIoConnection": {"url": "jsonrpcs"},
    "LlamaParseRestConnection": {"url": "llamaparse", "opts": {"apikey": "none"}},
    "McpConnection": {"url": "mcps"},
    "MemcachedConnection": {"url": "memcacheds"},
    "MllpConnection": {"url": "mllps"},
    "OneRecordConnection": {"url": "onerecords"},
    "Pop3Connection": {"url": "pop3s", "user": True, "ways": {"startPollFetch": ()}},
    "RedisConnection": {"url": "rediss"},
    "RestConnection": {"url": "rests"},
    "ServerSentEventConnection": {"url": "sses"},
    "SewioWebSocketConnection": {"url": "sewiowss", "opts": {"apikey": "none"}},
    "SmtpConnection": {"url": "smtps", "ways": {"startPollSend": ()}},
    "UnstructuredRestConnection": {
        "url": "unstructured",
        "opts": {"apikey": "none", "platform_url": "https://127.0.0.1:1"},
        "ways": {"getPlatformClient": ()},
    },
    "VertexAiRestConnection": {"url": "vertexai", "opts": {
        "gcp_project_id": "p1", "gcp_region": "us-central1",
    }},
    "VoyageRestConnection": {"url": "voyage", "opts": {"apikey": "none"}},
    "WebSocketConnectionObject": {"url": "wss"},
    "YamlRpcConnection": {"url": "yamlrpcs"},
    "YamlRpcIoConnection": {"url": "yamlrpcs"},
};

#! every way in which a connection makes a client
const Ways = {
    "get": (False,),
    "getAsync": (False,),
    "getPollImpl": (),
    "startPollConnect": (),
    "getDataProvider": (),
    "getConnectionOptions": (),
};

#! the texts of the options; the directory is put in front
const Options = {
    "CA file": {"ssl_ca_file": "/ca.pem"},
    "CA directory": {"ssl_ca_path": "/cadir"},
    "CA file and directory": {"ssl_ca_file": "/ca.pem", "ssl_ca_path": "/cadir"},
    "client certificate": {"ssl_cert_path": "/localhost.pem", "ssl_key_path": "/localhost.key"},
};

hash<auto> sub options(hash<auto> opts, string prefix) {
    return map {$1.key: prefix + $1.value}, opts.pairIterator();
}

AbstractConnection sub connection(string cls, hash<auto> opts) {
    hash<auto> info = Classes{cls};
    return create_object(cls, "c", "c", sprintf("%s://%s127.0.0.1:1", info.url, info.user ? "user:pass@" : ""), {},
        (info.opts ?? {}) + opts);
}

#! Returns True if the value shows the directory of the environment variable
bool sub shows(auto v) {
    return (v.typeCode() == NT_STRING ? v : sprintf("%N", v)).find(dir) >= 0;
}

#! Returns the class of an object, the result of a ping or the error, without the texts of the locations
string sub outcome(code c) {
    try {
        auto rv = c();
        if (rv.typeCode() == NT_OBJECT) {
            return "object " + rv.className();
        }
        if (rv.typeCode() == NT_HASH && rv.hasKey("ok")) {
            # the error of a ping: its code
            return "ping " + (rv.ok ? "ok" : (rv.info =~ x/^([A-Z0-9-]+)/)[0] ?? "failed");
        }
        return rv.fullType() =~ /^\*?hash/ ? "options" : rv.fullType();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! errors of the test itself, with which a row says nothing
const TestErrors = ("RUNTIME-OVERLOAD-ERROR", "RUNTIME-TYPE-ERROR", "METHOD-DOES-NOT-EXIST", "NO-FUNCTION",
    "OBJECT-ALREADY-DELETED");

sub row(string name, auto want, auto got) {
    if (want.typeCode() == NT_STRING && inlist(want, TestErrors)) {
        throw "ROW-ERROR", sprintf("%s: %s", name, want);
    }
    results += {"name": name, "want": want, "got": got};
}

list<auto> sub arguments(string way, list<auto> args) {
    if (way == "startPollSend") {
        Message msg("from@example.com", "s");
        msg.addTO("to@example.com");
        msg.setBody("x");
        return (msg,);
    }
    return args;
}

sub classRows() {
    # the CA options of a class can be restricted to those of its scheme
    foreach hash<auto> i in (Classes.pairIterator()) {
        *hash<auto> known = connection(i.key, {}).getConnectionSchemeInfo().options;
        foreach hash<auto> o in (Options.pairIterator()) {
            if (known{keys o.value}.size() != o.value.size()) {
                continue;
            }
            hash<auto> texts = options(o.value, "$QGOV_DIR");
            AbstractConnection literal = connection(i.key, options(o.value, dir));
            AbstractConnection plain = connection(i.key, texts);
            AbstractConnection permitted = connection(i.key, texts);
            permitted.allowEnvReferences();
            foreach hash<auto> w in ((Ways + i.value.ways).pairIterator()) {
                if (!literal.hasCallableMethod(w.key) && !(w.key == "getConnectionOptions")) {
                    row(sprintf("%s: method %s", i.key, w.key), True, False);
                    continue;
                }
                if (w.key == "getConnectionOptions" && !literal.hasCallableMethod(w.key)) {
                    continue;
                }
                string name = sprintf("%s, %s, %s", i.key, o.key, w.key);
                list<auto> args = arguments(w.key, w.value);
                code use = auto sub (object c) { return call_object_method_args(c, w.key, args); };
                string want = outcome(auto sub () { return use(literal); });
                row(name + ": the host", want, outcome(auto sub () { return use(plain); }));
                foreach hash<auto> p in (programs.pairIterator()) {
                    code lent = auto sub (object c) { return p.value.callFunction("call", c, w.key, args); };
                    string expected = outcome(auto sub () { return lent(literal); });
                    string got = outcome(auto sub () { return lent(permitted); });
                    # the permission of the host is also one for the file; it is never less than for a path
                    bool more = p.key == "no file system" && inlist(expected, NoFiles) && got == want;
                    row(sprintf("%s: lent with the permission, %s", name, p.key), expected, more ? expected : got);
                    # without the permission nothing is read, also not from a directory that an empty value names
                    string refused = outcome(auto sub () { return lent(plain); });
                    if (p.key == "no file system") {
                        # this code may use the variable: the files are used as with a path, or not at all
                        row(sprintf("%s: lent, %s", name, p.key), inlist(expected, NoFiles) ? "refused" : expected,
                            inlist(refused, NoFiles) ? (expected =~ /^(object|options)/ ? expected : "refused")
                                : refused);
                    }
                }
                # the values are in nothing that a borrower sees
                foreach hash<auto> p in ((programs - "no file system").pairIterator()) {
                    try {
                        auto rv = p.value.callFunction("call", permitted, w.key, args);
                        row(sprintf("%s: hidden, %s", name, p.key), False, shows(rv));
                    } catch (hash<ExceptionInfo> ex) {
                        row(sprintf("%s: hidden in the error, %s", name, p.key), False,
                            shows(ex.desc) || shows(ex.arg));
                    }
                }
            }
        }
    }
}

#! References that a borrower wrote into the options after the connection was created are not replaced for anyone
/** Each class, each option that its clients replace references in, each member with options and each way to a client.
    The use is refused, or it gives what the connection without the change gives, as the class does not use the option
    in this way; a client with a reference in it is reported
*/
sub changedRows() {
    foreach hash<auto> i in (Classes.pairIterator()) {
        *hash<auto> known = connection(i.key, {}).getConnectionSchemeInfo().options;
        foreach string option in ("ssl_ca_file", "ssl_ca_path", "ssl_cert_path", "ssl_key_path", "swagger", "openapi3",
            "gcp_sa_json_path", "negotiate_keytab") {
            # an option of the scheme that the class passes on
            if (!known{option}) {
                continue;
            }
            foreach hash<auto> w in ((Ways + i.value.ways + {"allowEnvReferences": ()}).pairIterator()) {
                foreach string change in (("change", "change_real")) {
                    AbstractConnection c = connection(i.key, {});
                    if (!c.hasCallableMethod(w.key)) {
                        continue;
                    }
                    bool changed = True;
                    foreach string p in (("sandbox", "no external information")) {
                        changed = programs{p}.callFunction(change, c, option, "$QGOV_DIR/none.pem") ?? True;
                    }
                    if (!changed) {
                        continue;
                    }
                    list<auto> args = arguments(w.key, w.value);
                    string name = sprintf("%s, %s, %s, %s", i.key, option, change, w.key);
                    string want = outcome(auto sub () {
                        return call_object_method_args(connection(i.key, {}), w.key, args);
                    });
                    string got;
                    try {
                        auto rv = call_object_method_args(c, w.key, args);
                        got = rv.typeCode() == NT_HASH && rv{option} ? "option given" : outcome(auto sub () {
                            return rv;
                        });
                    } catch (hash<ExceptionInfo> ex) {
                        got = shows(ex.desc) || shows(ex.arg) ? sprintf("replaced: %s: %s", ex.err, ex.desc)
                            : ex.err;
                    }
                    # an object is a client that can have the reference
                    bool unused = got == want && got !~ /^object /;
                    row(name, "refused", got == "CONNECTION-ERROR" || unused ? "refused" : got);
                }
            }
        }
    }
}

#! the number of rows whose pings run at the same time: each row has three, with several descriptors each
const PingRows = 20;

#! A ping, which tries to connect several times: many of them run at the same time
sub pingRows() {
    list<hash<auto>> pings = ();
    foreach hash<auto> i in (Classes.pairIterator()) {
        *hash<auto> known = connection(i.key, {}).getConnectionSchemeInfo().options;
        foreach string option in ("CA file and directory", "client certificate") {
            if (known{keys Options{option}}.size() != Options{option}.size()) {
                continue;
            }
            hash<auto> texts = options(Options{option}, "$QGOV_DIR");
            AbstractConnection permitted = connection(i.key, texts);
            permitted.allowEnvReferences();
            hash<auto> connections = {
                "a path": connection(i.key, options(Options{option}, dir)),
                "a reference": connection(i.key, texts),
                "the permission": permitted,
            };
            foreach string borrower in (("the host",) + keys programs) {
                hash<string, Queue> queues = map {$1.key: new Queue()}, connections.pairIterator();
                foreach hash<auto> c in (connections.pairIterator()) {
                    background ping(queues{c.key}, c.value, programs{borrower});
                }
                hash<auto> h({
                    "name": sprintf("%s, %s, ping: %s", i.key, option, borrower),
                    "borrower": borrower,
                    "results": queues,
                });
                pings += h;
                if (pings.size() == PingRows) {
                    pingResults(pings);
                    pings = ();
                }
            }
        }
    }
    pingResults(pings);
}

#! Waits for the pings and compares their results
sub pingResults(list<hash<auto>> pings) {
    foreach hash<auto> h in (pings) {
        hash<auto> got = map {$1.key: $1.value.get()}, h.results.pairIterator();
        if (h.borrower == "the host") {
            row(h.name, got."a path", got."a reference");
            row(h.name + ", with the permission", got."a path", got."the permission");
        } else if (h.borrower == "no file system" && got."the permission" != got."a path") {
            # the permission of the host is also one for the file
            row(h.name + ", the path", "refused",
                inlist(got."a path".substr(5), NoFiles) ? "refused" : got."a path" + ", not " + got."the permission");
        } else {
            row(h.name, got."a path", got."the permission");
        }
    }
}

sub ping(Queue q, AbstractConnection c, *Program p) {
    q.push(outcome(auto sub () { return p ? p.callFunction("call", c, "ping") : c.ping(); }));
}

#! The signer of token requests gets the CA certificates again after the client was made
sub signerRows() {
    foreach hash<auto> o in (Options.pairIterator()) {
        RestConnection c = connection("RestConnection", options(o.value, "$QGOV_DIR"));
        c.allowEnvReferences();
        c.setAltTokenSigner(hash<auto> sub (hash<auto> h) { return {}; }, "X-Signature");
        foreach string way in (("get", "getAsync")) {
            foreach hash<auto> p in (programs.pairIterator()) {
                string got = outcome(auto sub () { return p.value.callFunction("call", c, way, False); });
                # code without access to files gets the client only if it reads the paths later
                row(sprintf("signer, %s, %s, %s", o.key, way, p.key), True,
                    got =~ /^object / || (p.key == "no file system" && inlist(got, NoFiles)) ? True : got);
            }
        }
    }
}

#! A client of the host that makes a client with the same options before each copy of itself
class HelperRestClient inherits RestClient {
    constructor(hash<auto> opts) : RestClient(opts, True) {
    }

    private AbstractRestClient copySelf(hash<auto> opts) {
        HelperRestClient helper(opts);
        if (helper.getValidator() instanceof NullRestSchemaValidator) {
            throw "HELPER-ERROR", "the helper has no schema";
        }
        return new HelperRestClient(opts);
    }
}

#! An asynchronous client of the host that makes a client with the same options before each copy of itself
class HelperRestClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
    }

    private AbstractRestClient copySelf(hash<auto> opts) {
        HelperRestClientIo helper(opts);
        if (helper.getValidator() instanceof NullRestSchemaValidator) {
            throw "HELPER-ERROR", "the helper has no schema";
        }
        return new HelperRestClientIo(opts);
    }
}

#! the code that the next copy of a CallingRestClient or CallingRestClientIo calls
our *code during_copy;

#! A client of the host that calls other code before each copy of itself
class CallingRestClient inherits RestClient {
    constructor(hash<auto> opts) : RestClient(opts, True) {
    }

    private AbstractRestClient copySelf(hash<auto> opts) {
        during_copy();
        return new CallingRestClient(opts);
    }
}

#! An asynchronous client of the host that calls other code before each copy of itself
class CallingRestClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
    }

    private AbstractRestClient copySelf(hash<auto> opts) {
        during_copy();
        return new CallingRestClientIo(opts);
    }
}

#! Code of a program that runs while the host copies its client does not get the schema of the client
sub schemaDuringCopyRows(string option) {
    foreach hash<auto> i in ({"RestClient": True, "RestClientIo": False}.pairIterator()) {
        hash<auto> opts = {"url": "https://127.0.0.1:1", (option): "file://$QGOV_DIR/" + option + ".json"};
        object client = create_object(i.value ? "CallingRestClient" : "CallingRestClientIo", opts);
        list<auto> args = i.value ? (opts, True) : (opts,);
        foreach hash<auto> p in (programs.pairIterator()) {
            code make = auto sub () { return p.value.callFunction("schema", i.key, args); };
            string want = result(make);
            string got;
            during_copy = sub () { got = result(make); };
            object copy = client.copyWithUrl("https://127.0.0.1:1/x");
            string name = sprintf("schema %s, %s, %s: during a copy of the host", option, i.key, p.key);
            row(name, want, got);
            # code without external information gets no value of the variable, so that no file has the name
            row(name + ", refused", True, inlist(want, NoFiles + (Refused, "FILE-OPEN2-ERROR")) ? True : want);
            row(name + ", the copy", client.getValidator().className(), copy.getValidator().className());
        }
    }
}

#! A client that is lent reads the location of its schema again for a copy
sub schemaRows() {
    hash<string, hash<auto>> schemas = {
        "openapi3": {"openapi": "3.0.0", "info": {"title": "t", "version": "1"}, "paths": {}},
        "swagger": {"swagger": "2.0", "info": {"title": "t", "version": "1"}, "paths": {}},
    };
    foreach hash<auto> i in (schemas.pairIterator()) {
        File f();
        f.open2(dir + "/" + i.key + ".json", O_CREAT | O_WRONLY);
        f.write(make_json(i.value));
        f.close();
        # the class of the schema tells that it was read
        code copied = auto sub (object client, *Program p, string method, string url) {
            object rv = p ? p.callFunction("call", client, method, url)
                : call_object_method(client, method, url);
            # a copy of the copy, too
            rv = p ? p.callFunction("call", rv, method, url) : call_object_method(rv, method, url);
            return shows(rv.getConstructorOptions()) ? "the options show the value"
                : rv.className() + " " + rv.getValidator().className();
        };
        schemaDuringCopyRows(i.key);
        foreach string way in (("get", "getAsync")) {
            hash<string, AbstractConnection> connections = map {$1.key: connection("RestConnection",
                {(i.key): $1.value + "/" + i.key + ".json"})},
                {"literal": "file://" + dir, "reference": "file://$QGOV_DIR"}.pairIterator();
            connections.reference.allowEnvReferences();
            hash<string, object> clients = map {$1.key: call_object_method($1.value, way, False)},
                connections.pairIterator();
            # the host's copy has a schema of its own, as with the path
            foreach hash<auto> c in (clients.pairIterator()) {
                object copy = c.value.copyWithUrl("https://127.0.0.1:1/x");
                row(sprintf("schema %s, %s, %s: the host's copy has its own", i.key, way, c.key), False,
                    copy.getValidator() == c.value.getValidator());
            }
            # a class of the host may make other clients while it makes the copy
            hash<string, object> helpers = map {$1.key: create_object(way == "get" ? "HelperRestClient"
                : "HelperRestClientIo", {"url": "https://127.0.0.1:1", (i.key): $1.value + "/" + i.key + ".json"})},
                {"literal": "file://" + dir, "reference": "file://$QGOV_DIR"}.pairIterator();
            foreach hash<auto> p in (programs.pairIterator()) {
                hash<string, string> got();
                foreach hash<auto> h in (helpers.pairIterator()) {
                    got{h.key} = result(auto sub () {
                        return copied(h.value, p.value, "copyWithUrl", "https://127.0.0.1:1/x");
                    });
                }
                # the path itself is no secret of the host here
                row(sprintf("schema %s, %s, %s: class with a helper", i.key, way, p.key),
                    got.literal == "the options show the value"
                        ? sprintf("%s %sSchema", helpers.reference.className(), i.key == "openapi3" ? "OpenApi3"
                            : "Swagger") : got.literal, got.reference);
            }
            foreach string method in (("copyWithUrl", "copyForOtherOrigin")) {
                foreach string url in (("https://127.0.0.1:1/x", "https://127.0.0.1:2")) {
                    string name = sprintf("schema %s, %s, %s, %s", i.key, way, method, url);
                    string want = result(auto sub () {
                        return copied(clients.reference, NOTHING, method, url);
                    });
                    row(name + ": the host", True, want =~ /^RestClient.* (OpenApi3|Swagger)Schema$/ ? True : want);
                    foreach hash<auto> p in (programs.pairIterator()) {
                        string expected = result(auto sub () {
                            string rv = copied(clients.literal, p.value, method, url);
                            return rv == "the options show the value" ? want : rv;
                        });
                        string got = result(auto sub () { return copied(clients.reference, p.value, method, url); });
                        # the permission of the host is also one for the file
                        bool more = p.key == "no file system" && inlist(expected, NoFiles) && got == want;
                        row(sprintf("%s: %s", name, p.key), expected, more ? expected : got);
                        # a client that the borrower got from the connection
                        hash<string, string> own();
                        foreach hash<auto> c in (connections.pairIterator()) {
                            own{c.key} = result(auto sub () {
                                return copied(p.value.callFunction("call", c.value, way, False), p.value, method,
                                    url);
                            });
                        }
                        if (own.literal == "the options show the value") {
                            own.literal = want;
                        }
                        more = p.key == "no file system" && inlist(own.literal, NoFiles) && own.reference == want;
                        row(sprintf("%s: %s, its own client", name, p.key), own.literal,
                            more ? own.literal : own.reference);
                    }
                }
            }
        }
    }
}

#! A copy of a client that is lent uses the locations of the Kerberos credentials as the client does
sub kerberosRows() {
    foreach string way in (("get", "getAsync")) {
        AbstractConnection c = connection("RestConnection", {
            "negotiate_auth": True,
            "negotiate_preemptive": True,
            "negotiate_credential_cache": "$QGOV_DIR/none.cc",
            "negotiate_keytab": "$QGOV_DIR/none.keytab",
        });
        c.allowEnvReferences();
        foreach hash<auto> p in (programs.pairIterator()) {
            code request = string sub (object client) {
                try {
                    p.value.callFunction("call", client, way == "get" ? "get" : "restGet", "x");
                    return "no error";
                } catch (hash<ExceptionInfo> ex) {
                    # the location without its value tells that the permission was used
                    return shows(ex.desc) ? "the error shows the value"
                        : ex.err + (ex.desc.find("$QGOV_DIR/none.cc") >= 0 ? " for the location" : "");
                }
            };
            hash<string, object> clients = {
                "of the host": call_object_method(c, way, False),
                "of the borrower": p.value.callFunction("call", c, way, False),
            };
            foreach hash<auto> i in (clients.pairIterator()) {
                string want = request(i.value);
                string name = sprintf("Kerberos, %s, %s, client %s", way, p.key, i.key);
                row(name, True, want =~ /^KRB5-/ ? True : want);
                object copy = p.value.callFunction("call", i.value, "copyWithUrl", "https://127.0.0.1:1/x");
                row(name + ": copy", want, request(copy));
                copy = p.value.callFunction("call", copy, "copyWithUrl", "https://127.0.0.1:1/y");
                row(name + ": copy of the copy", want, request(copy));
            }
        }
    }
}

#! Returns the text that the code returns, or its error
string sub result(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! Code without access to files reads none by a reference of its own, also not with a variable that is not set
sub ownRows() {
    # it may use the variable, so it gets the paths, which its clients refuse to read
    Program p = programs."no file system";
    hash<string, string> prefixes = {
        "a path": dir,
        "a reference": "$QGOV_DIR",
        "braces": "${QGOV_DIR}",
        "a variable that is not set": "$QGOV_NOT_SET" + dir,
    };
    foreach hash<auto> i in (prefixes.pairIterator()) {
        foreach hash<auto> o in (Options.pairIterator()) {
            hash<auto> opts = options(o.value, i.value);
            foreach string cls in (("HttpConnection", "RestConnection")) {
                string got = outcome(auto sub () {
                    return p.callFunction("own", cls, cls == "RestConnection" ? "rests://127.0.0.1:1"
                        : "https://127.0.0.1:1", opts, "get");
                });
                row(sprintf("own %s, %s, %s", cls, o.key, i.key), True, inlist(got, NoFiles) ? True : got);
            }
            foreach string cls in (("RestClient", "RestClientIo")) {
                string got = outcome(auto sub () {
                    return p.callFunction("client", cls, opts + {"url": "https://127.0.0.1:1"});
                });
                # a RestClientIo reads a path when it connects
                row(sprintf("own %s, %s, %s", cls, o.key, i.key), True,
                    inlist(got, NoFiles) || i.key == "a path" ? True : got);
            }
        }
        if (i.key != "a path") {
            foreach string option in (("ssl_ca_path", "ssl_ca_file")) {
                row(sprintf("own trust options, %s, %s", option, i.key), "options", outcome(auto sub () {
                    return p.callFunction("trust",
                        {(option): i.value + (option == "ssl_ca_path" ? "/cadir" : "/ca.pem")});
                }));
            }
        }
    }
}

#! The SMTP data providers that are created from a URL read the CA certificates at once
sub smtpProviderRows() {
    foreach string cls in (("SmtpClientDataProvider", "SmtpClientSendEmailDataProvider")) {
        code opts = hash<auto> sub (string prefix) {
            return {"url": "smtps://127.0.0.1:1", "ssl_ca_file": prefix + "/ca.pem"};
        };
        string want = "object " + cls;
        row(sprintf("own %s, the host", cls), want, outcome(auto sub () {
            return create_object(cls, opts("$QGOV_DIR"));
        }));
        foreach string name in (("sandbox", "no external information")) {
            Program p = programs{name};
            p.loadModule("SmtpClient");
            row(sprintf("own %s, %s, a path", cls, name), want, outcome(auto sub () {
                return p.callFunction("client", cls, opts(dir));
            }));
            foreach string prefix in (("$QGOV_DIR", "${QGOV_DIR}", "$QGOV_NOT_SET" + dir)) {
                row(sprintf("own %s, %s, %s", cls, name, prefix), Refused, outcome(auto sub () {
                    return p.callFunction("client", cls, opts(prefix));
                }));
            }
        }
    }
}

#! The certificates of a file and of a directory together
sub bothRows() {
    # below the directory of the variable, which the parent removes
    mkdir(dir + "/other", 0700);
    ServiceTlsPki pki(dir + "/other");
    mkdir(dir + "/empty", 0700);
    mkdir(dir + "/nocerts", 0700);
    File f();
    f.open2(dir + "/nocerts/a.txt", O_CREAT | O_WRONLY);
    f.write("no certificate\n");
    f.close();
    # the options of the client that a borrower gets
    code trust = auto sub (hash<auto> opts) {
        AbstractConnection c = connection("RestConnection", opts);
        c.allowEnvReferences();
        hash<auto> got = programs."sandbox".callFunction("call", c, "get", False).getConstructorOptions();
        return map {$1.key: $1.value}, got{("ssl_ca_file", "ssl_ca_path", "ssl_trust_store")}.pairIterator(),
            exists $1.value;
    };
    hash<auto> both = options(Options."CA file and directory", "$QGOV_DIR");
    SSLTrustStore file = trust(both - "ssl_ca_path").ssl_trust_store;
    SSLTrustStore certs = trust(both).ssl_trust_store;
    SSLTrustStore other = trust(both + {"ssl_ca_path": "$QGOV_DIR/other/cadir"}).ssl_trust_store;
    row("both: the same certificate is there once", file.getId(), certs.getId());
    row("both: a certificate of the directory is added", file.size() + 1, other.size());
    row("both: no option has a path", ("ssl_trust_store",), keys trust(both));
    row("both: an empty directory", file.getId(),
        trust(both + {"ssl_ca_path": "$QGOV_DIR/empty"}).ssl_trust_store.getId());
    row("both: no such directory", file.getId(),
        trust(both + {"ssl_ca_path": "$QGOV_DIR/none"}).ssl_trust_store.getId());
    row("both: files without a certificate", file.getId(),
        trust(both + {"ssl_ca_path": "$QGOV_DIR/nocerts"}).ssl_trust_store.getId());
    row("both: no such file", False, outcome(auto sub () {
        return trust(both + {"ssl_ca_file": "$QGOV_DIR/none.pem"});
    }) =~ /^options/);
    row("both: a location with a scheme", "CONNECTION-OPTION-ERROR", outcome(auto sub () {
        return trust(both + {"ssl_ca_file": "file://$QGOV_DIR/ca.pem"});
    }));
    row("a trust store takes precedence", file.getId(),
        trust(both + {"ssl_trust_store": file, "ssl_ca_path": "$QGOV_DIR/other/cadir"}).ssl_trust_store.getId());
    # the clients that a borrower gets; code without access to files gets none
    foreach hash<auto> o in (Options.pairIterator()) {
        AbstractConnection c = connection("RestConnection", options(o.value, "$QGOV_DIR"));
        c.allowEnvReferences();
        foreach string way in (("get", "getAsync")) {
            foreach hash<auto> p in ((programs - "no file system").pairIterator()) {
                object client = p.value.callFunction("call", c, way, False);
                row(sprintf("options of the client, %s, %s, %s", o.key, way, p.key), False,
                    shows(p.value.callFunction("call", client, "getConstructorOptions")));
            }
        }
    }
}

#! With the tolerant mode a location does not turn the verification of the server on, also with a reference
sub tolerantRows() {
    set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
    on_exit set_global_tls_verify_mode(TlsVerifyMode::Strict);
    hash<auto> opts = options(Options."CA file and directory", "$QGOV_DIR");
    row("tolerant: the host gets paths", options(Options."CA file and directory", dir),
        HttpClientIo::http_client_ca_trust_options(opts));
    # code that gets no variables gets the certificates, not the values; its client verifies the server (code without
    # access to files is refused such a client, as with paths)
    AbstractConnection c = connection("RestConnection", opts);
    c.allowEnvReferences();
    foreach hash<auto> p in ((programs - "no file system").pairIterator()) {
        *hash<auto> got = p.value.callFunction("call", c, "get", False).getConstructorOptions();
        row("tolerant: lent with the permission, " + p.key, {"ssl_trust_store": True},
            map {$1.key: $1.key == "ssl_trust_store" ? True : $1.value},
                got{("ssl_ca_file", "ssl_ca_path", "ssl_trust_store")}.pairIterator(), exists $1.value);
    }
}

#! Answers the discovery requests and the token requests of discoveryRows()
class DiscoveryHandler inherits HttpServer::AbstractHttpRequestHandler {
    public {
        Counter requests();
    }

    hash<HttpServer::HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        requests.inc();
        return <HttpServer::HttpResponseInfo>{
            "code": 200,
            "hdr": {"Content-Type": "application/json"},
            "body": hdr.path =~ /token/ ? make_json({"access_token": "T1", "expires_in": 3600, "token_type": "Bearer"})
                : "[]",
        };
    }
}

#! the address of the server of discoveryRows()
our string discovery_url;

class XeroDiscovery inherits XeroRestConnection {
    constructor(hash<auto> opts) : XeroRestConnection("x", "x", "xero://127.0.0.1:1", {}, opts) {
    }

    private *string getDiscoveryUrl() {
        return discovery_url;
    }
}

class ConfluenceDiscovery inherits ConfluenceRestConnection {
    constructor(hash<auto> opts) : ConfluenceRestConnection("x", "x", "confluence://api.atlassian.com", {}, opts) {
    }

    private *string getDiscoveryUrl() {
        return discovery_url;
    }
}

class DynamicsDiscovery inherits DynamicsRestConnection {
    constructor(hash<auto> opts)
            : DynamicsRestConnection({"name": "x", "desc": "x", "url": "dynamics://x", "opts": opts}) {
    }

    private *string getDiscoveryUrl() {
        return discovery_url;
    }
}

#! The requests that a connection sends to a service of its vendor verify it with the CA certificates of the connection
sub discoveryRows() {
    HttpServer server(<HttpServerOptionInfo>{});
    on_exit server.stop();
    DiscoveryHandler handler();
    server.setDefaultHandler("discovery", handler);
    int port = ServiceTlsTestPki::add_loopback_listeners(server, {
        "cert": new SSLCertificate(ReadOnlyFile::readTextFile(dir + "/localhost.pem")),
        "key": new SSLPrivateKey(ReadOnlyFile::readTextFile(dir + "/localhost.key")),
    });
    discovery_url = sprintf("https://localhost:%d", port);
    string sa = dir + "/sa.json";
    {
        File f();
        f.open2(sa, O_CREAT | O_TRUNC | O_WRONLY, 0600);
        f.write(make_json({
            "type": "service_account",
            "client_email": "a@b.invalid",
            "private_key_id": "k",
            "private_key": ReadOnlyFile::readTextFile(dir + "/ca.key"),
            "token_uri": discovery_url + "/token",
        }));
    }
    hash<auto> id = {"oauth2_client_id": "a", "oauth2_client_secret": "b"};
    hash<string, code> classes = {
        "Xero": object sub (hash<auto> o) { return new XeroDiscovery(id + o); },
        "Confluence": object sub (hash<auto> o) { return new ConfluenceDiscovery(id + o); },
        "Dynamics": object sub (hash<auto> o) { return new DynamicsDiscovery(id + o); },
        "Cloud Storage": object sub (hash<auto> o) {
            return new GoogleCloudStorageRestConnection("x", "x", "gcs://127.0.0.1:1", {},
                {"gcp_project_id": "p1", "gcp_sa_json_path": sa} + o);
        },
    };
    foreach hash<auto> i in (classes.pairIterator()) {
        # each token request needs a trust of its own, as tokens are cached
        code use = auto sub (object c, *Program p) {
            list<auto> args = i.key == "Cloud Storage"
                ? ("getAccessToken",)
                : ("processOAuth2TokenResponse", {"access_token": "tok"});
            return p ? p.callFunction("call", c, args[0], args[1] ? (args[1],) : ()) : call_object_method_args(c,
                args[0], args[1] ? (args[1],) : ());
        };
        foreach hash<auto> o in ((Options - "client certificate").pairIterator()) {
            # a connection makes no discovery for a login that code in a sandbox completes
            hash<auto> callers = {"the host": NOTHING, "the host, permitted": NOTHING}
                + (i.key == "Cloud Storage" ? {"sandbox": programs.sandbox} : {});
            foreach hash<auto> who in (callers.pairIterator()) {
                foreach string prefix in ((dir, "$QGOV_DIR")) {
                    object c = i.value(options(o.value, prefix));
                    if (who.key != "the host") {
                        c.allowEnvReferences();
                    }
                    GcpAuth::clearTokenCache();
                    int before = handler.requests.getCount();
                    string got = outcome(auto sub () { return use(c, who.value); });
                    row(sprintf("discovery, %s, %s, %s, %s", i.key, o.key, who.key, prefix == dir ? "path"
                        : "reference"), "1 request", sprintf("%d request%s", handler.requests.getCount() - before,
                        got =~ /ERROR/ ? ": " + got : ""));
                }
            }
            # a reference that a borrower wrote is not used
            object c = i.value({});
            string option = o.value.firstKey();
            programs.sandbox.callFunction("change", c, option, "$QGOV_DIR" + o.value{option});
            if (c instanceof AbstractRestConnection) {
                programs.sandbox.callFunction("change_real", c, option, "$QGOV_DIR" + o.value{option});
            }
            GcpAuth::clearTokenCache();
            int before = handler.requests.getCount();
            outcome(auto sub () { return use(c); });
            row(sprintf("discovery, %s, %s, changed", i.key, o.key), 0, handler.requests.getCount() - before);
        }
    }
}

#! keeps the error of an event provider of the Connect protocol
class ConnectEventObserver inherits Observer {
    private {
        Queue q();
    }

    update(string event_id, hash<auto> data_) {
        if (event_id == EVENT_CONNECT_STREAM_ERROR || event_id == EVENT_CONNECT_DATAGRAM_ERROR) {
            q.push(data_);
        }
    }

    hash<auto> result() {
        return q.get(60s);
    }
}

#! Returns the error of a request that a provider of the Connect protocol makes with a client of its own
string sub connectRequest(AbstractDataProvider prov, *Program p) {
    code run = auto sub (object o, string method, *softlist<auto> args) {
        return p ? p.callFunction("call", o, method, args) : call_object_method_args(o, method, args);
    };
    try {
        AbstractDataProvider method = run(run(prov, "getChildProviderEx", "Service"), "getChildProviderEx", "Method");
        run(method, "doRequest", ({"x": 1},));
        return "no error";
    } catch (hash<ExceptionInfo> ex) {
        return shows(ex.desc) || shows(ex.arg) ? "value shown" : ex.err;
    }
}

#! Returns the error of the client that an event provider of the Connect protocol makes in its own thread
string sub connectEvents(AbstractDataProvider prov, *Program p) {
    ConnectEventObserver obs();
    cast<Observable>(prov).registerObserver(obs);
    if (p) {
        p.callFunction("call", prov, "observersReady");
    } else {
        call_object_method(prov, "observersReady");
    }
    on_exit call_object_method(prov, "stopEvents");
    hash<auto> h = obs.result();
    return shows(h) ? "value shown" : h.err;
}

#! The providers of the Connect protocol make their clients when they are used, in the event providers in a thread
/** Nothing listens at the address: a client that read its files fails with the error of the connection
*/
sub connectRows() {
    foreach hash<auto> o in (Options.pairIterator()) {
        hash<auto> texts = options(o.value, "$QGOV_DIR");
        AbstractConnection literal = connection("ConnectConnection", options(o.value, dir));
        AbstractConnection plain = connection("ConnectConnection", texts);
        AbstractConnection permitted = connection("ConnectConnection", texts);
        permitted.allowEnvReferences();
        string want = connectRequest(literal.getDataProvider());
        row(sprintf("connect provider, %s: the path is read", o.key), False, want == Refused || want == "no error");
        row(sprintf("connect provider, %s: the host", o.key), want, connectRequest(plain.getDataProvider()));
        foreach hash<auto> p in (programs.pairIterator()) {
            string name = sprintf("connect provider, %s, %s", o.key, p.key);
            # a provider that the host made and lent
            string path = connectRequest(literal.getDataProvider(), p.value);
            string got = connectRequest(plain.getDataProvider(), p.value);
            row(name + ": lent provider", True, got == path || (p.key == "no file system" && got == want) ? True : got);
            # a provider that the borrower made from the lent connection
            code lent = string sub (AbstractConnection c) {
                try {
                    return connectRequest(p.value.callFunction("call", c, "getDataProvider"), p.value);
                } catch (hash<ExceptionInfo> ex) {
                    return shows(ex.desc) || shows(ex.arg) ? "value shown" : ex.err;
                }
            };
            path = lent(literal);
            got = lent(permitted);
            row(name + ": lent connection with the permission", True,
                got == path || (p.key == "no file system" && got == want) ? True : got);
            if (p.key != "no file system") {
                row(name + ": lent connection", Refused, lent(plain));
            }
        }
        # the event providers
        foreach string kind in (("stream", "datagram")) {
            code make = AbstractDataProvider sub (hash<auto> ssl) {
                hash<ConnectDataProviderOptions> opts = <ConnectDataProviderOptions>{
                    "url": "https://127.0.0.1:1",
                    "ssl": ssl,
                };
                return kind == "stream"
                    ? new ConnectStreamEventDataProvider("Service", "Method", Connect::CONNECT_RPC_SERVER_STREAM, opts)
                    : new ConnectDatagramEventDataProvider("Service", "Method", opts);
            };
            foreach string prog in (("the host", "sandbox", "no external information")) {
                row(sprintf("connect %s events, %s, %s", kind, o.key, prog),
                    connectEvents(make(options(o.value, dir)), programs{prog}),
                    connectEvents(make(texts), programs{prog}));
            }
        }
    }
}

classRows();
connectRows();
changedRows();
pingRows();
signerRows();
schemaRows();
kerberosRows();
ownRows();
smtpProviderRows();
bothRows();
tolerantRows();
discoveryRows();
print(make_json(results));
