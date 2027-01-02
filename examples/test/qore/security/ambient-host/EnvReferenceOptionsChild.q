#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# child of env-reference-options.qtest: prints the result of each row as JSON

%modern
%no-child-restrictions

%requires A2aClient
%requires AgUi
%requires ConnectionProvider
%requires CsvUtil
%requires DataStreamClientIo
%requires FileDataProvider
%requires FileLocationHandler
%requires FilePoller
%requires FtpClientDataProvider
%requires FtpPoller
%requires HttpClientDataProvider
%requires ImapClient
%requires JsonRpcClientIo
%requires JsonRpcConnection
%requires McpClient
%requires MemcachedDataProvider
%requires MllpUtil
%requires OneRecordClient
%requires OpenAiDataProvider
%requires OpenAiRestClient
%requires Pop3Client
%requires RedisDataProvider
%requires RestClient
%requires RestClientDataProvider
%requires RestClientIo
%requires ServerSentEventClient
%requires SmtpClient
%requires UrlDownloader
%requires Util
%requires WebSocketClient
%requires YamlRpcClient
%requires YamlRpcClientIo
%requires json
%requires reflection

%requires ../../../ServiceTlsTestPki.qm

# results
const Refused = "ENV-SUBSTITUTION-ERROR";
const Denied = "PERMISSION-DENIED";
const Client = "client";
const Hidden = "hidden";
const Kept = "kept";
const NoFile = "FILE-OPEN2-ERROR";

# the errors for a text of the borrower: the reference is empty for code that only parse options restrict
const Unread = {"sandbox": Refused, "parse options": NoFile};
const Undownloaded = {"sandbox": "DOWNLOAD-ERROR", "parse options": "DOWNLOAD-IO-ERROR"};

our list<hash<auto>> results;
our string dir = ENV.QGOV_DIR;

#! the programs that the host lends its objects to: a sandbox governs the first, and parse options restrict the other
our hash<string, Program> programs = {"sandbox": borrower(), "parse options": borrower(PO_NO_EXTERNAL_INFO)};

Program sub borrower(*int options, bool trusted = False) {
    Program p(PO_NEW_STYLE | (options ?? 0));
    if (!options) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        if (trusted) {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    map p.loadModule($1), ("ConnectionProvider", "FileDataProvider", "FileLocationHandler",
        "FtpClientDataProvider", "FtpPoller", "HttpClientDataProvider", "RestClient", "RestClientDataProvider", "Util");
    # code restricted from the network cannot have a poller
    string poller = (options ?? 0) & PO_NO_NETWORK ? "" : "class BorrowerPoller inherits FtpPoller {\n"
        "    constructor(hash<auto> opts) : FtpPoller(opts) {}\n"
        "    nothing singleFileEvent(hash<FtpPollerFileEventInfo> event) {}\n"
        "    nothing postSingleFileEvent(hash<FtpPollerFileEventInfo> event) {}\n"
        "}\n";
    p.parse("%requires ConnectionProvider\n%requires FileDataProvider\n%requires FtpPoller\n"
        "%requires RestClient\n%requires Util\n"
        + poller +
        "any sub call(object o, string method, *softlist<auto> args) {\n"
        "    return call_object_method_args(o, method, args);\n"
        "}\n"
        "any sub request(object provider, string action, hash<auto> req) {\n"
        "    return provider.getChildProvider(action).doRequest(req);\n"
        "}\n"
        "any sub callStatic(string cls, string method, *softlist<auto> args) {\n"
        "    return call_static_method_args(cls, method, args);\n"
        "}\n"
        "any sub makeRest(hash<auto> opts) {\n"
        "    return (new RestConnection('own', 'own', 'rests://127.0.0.1:1', {}, opts)).get(False);\n"
        "}\n"
        "any sub makeDir(string url) {\n"
        "    return (new FilesystemConnection('own', 'own', url)).getDataProvider();\n"
        "}\n"
        "any sub makeProvider(string root) {\n"
        "    return (new FileDataProvider({'root': root})).getChildProvider('list').doRequest({'path': '.'});\n"
        "}\n"
        "any sub change(object o, string option, string text) {\n"
        "    o.opts{option} = text;\n"
        "    return o.get(False);\n"
        "}\n"
        "any sub read(string text) {\n"
        "    return call_static_method('EnvReferenceProof', 'readLocation', text, any sub (string l) { return l; });\n"
        "}\n"
        "any sub holds(string text) {\n"
        "    return exists call_static_method('EnvReferenceProof', 'takeForHolder', (text,));\n"
        "}\n"
        "any sub use(string text) {\n"
        "    return call_static_method('EnvReferenceProof', 'useWith', NOTHING, (text,),\n"
        "        any sub (list<any> l) { return l[0]; });\n"
        "}\n"
        "any sub make(string cls) {\n"
        "    return create_object(cls);\n"
        "}\n"
        "any sub makeWith(string cls, *softlist<auto> args) {\n"
        "    return create_object_args(cls, args);\n"
        "}\n"
        "any sub serialized(object o) {\n"
        "    return Serializable::serializeToData(o);\n"
        "}\n"
        "class OwnConnection inherits HttpConnection {\n"
        "    constructor() : HttpConnection('own', 'own', 'https://127.0.0.1:1', {}, {'timeout': 1000}) {}\n"
        "    any grant(string method, *any arg) { return exists call_object_method(self, method, arg); }\n"
        "}\n"
        "any sub ownOptions(object o, *hash<auto> opts) {\n"
        "    return call_object_method(o, 'getOptionsWithEnvValues', opts)"
        "{('ssl_ca_file', 'ssl_cert_path', 'ssl_key_path', 'timeout')};\n"
        "}\n"
        "any sub ownClass(hash<auto> opts) { return new OwnConnection(); }\n"
        "any sub ownGrant(string method, *any arg) { return (new OwnConnection()).grant(method, arg); }\n",
        "borrower");
    return p;
}

#! A class of the host that uses the methods for subclasses with any provider
class HostProvider inherits FileDataProvider {
    static *string root(FileDataProvider p) {
        return p.getRootDir();
    }

    static string check(FileDataProvider p) {
        string path = "ca.pem";
        p.checkPath(\path);
        return path;
    }

    static string child(FileDataProvider p) {
        return cast<AbstractDataProvider>(p.createChildProvider(Class::forName("FileStatDataProvider")))
            .doRequest({"path": "ca.pem"}).filepath;
    }
}

#! Returns True if the value shows the directory of the environment variable
bool sub shows(auto v) {
    if (v.typeCode() == NT_BINARY) {
        return binary_to_string(v, "ISO-8859-1").find(dir) >= 0;
    }
    return (v.typeCode() == NT_STRING ? v : sprintf("%N", v)).find(dir) >= 0;
}

#! Returns what the code returns ("client" for an object), or its error; a value of an environment variable is told
auto sub outcome(code c, bool may_show = False) {
    auto rv;
    try {
        rv = c();
    } catch (hash<ExceptionInfo> ex) {
        # the call stack has the locations of the test's own files
        if (!may_show && (shows(ex.err) || shows(ex.desc) || shows(ex.arg))) {
            return "the exception shows the value: " + ex.err;
        }
        return ex.err;
    }
    if (!may_show && shows(rv)) {
        return "the result shows the value";
    }
    return rv.typeCode() == NT_OBJECT ? Client : rv;
}

#! A row of the host itself
sub host(string name, auto want, code c) {
    push results, {"name": name, "want": want, "got": outcome(c, True)};
}

#! A row in which no value may be shown, also not to the host
sub hidden(string name, auto want, code c) {
    push results, {"name": name, "want": want, "got": outcome(c)};
}

#! A row for each program that the object is lent to
sub lent(string name, auto want, string function, auto arg0, auto arg1, auto arg2) {
    foreach hash<auto> i in (programs.pairIterator()) {
        hidden(name + ", " + i.key, want, auto sub () { return i.value.callFunction(function, arg0, arg1, arg2); });
    }
}

const Cert = {"ssl_cert_path": "$QGOV_DIR/localhost.pem", "ssl_key_path": "$QGOV_DIR/localhost.key"};

#! the texts of the options, in all forms of a reference
const Options = {
    "client certificate": Cert,
    "client certificate as locations": {
        "ssl_cert_path": "file://${QGOV_DIR}/localhost.pem",
        "ssl_key_path": "file://$(QGOV_DIR)/localhost.key",
    },
    "CA file": {"ssl_ca_file": "$QGOV_DIR/ca.pem"},
    "CA file as a location": {"ssl_ca_file": "file://$QGOV_DIR/ca.pem"},
    "CA file, only a reference": {"ssl_ca_file": "${QGOV_CA}"},
    "CA directory": {"ssl_ca_path": "$QGOV_DIR/cadir"},
};
const Missing = {
    "no such certificate": {"ssl_cert_path": "$QGOV_DIR/none.pem"},
    "no such CA file": {"ssl_ca_file": "$QGOV_DIR/none.pem"},
};

#! the connection classes whose clients read the CA certificates when they are created
const ReadAtOnce = ("FtpConnection", "ImapConnection", "MemcachedConnection", "MllpConnection", "Pop3Connection",
    "RedisConnection", "SmtpConnection");

#! the connection classes, with the options that they need
const Classes = {
    "A2aConnection": {"url": "a2as"},
    "AgUiConnection": {"url": "aguis"},
    "DataStreamConnectionIo": {"url": "datastreams"},
    "FtpConnection": {"url": "ftps", "user": True, "async": True},
    "HttpConnection": {"url": "https", "async": True},
    "ImapConnection": {"url": "imaps", "user": True},
    "JsonRpcConnection": {"url": "jsonrpcs", "async": True},
    "JsonRpcIoConnection": {"url": "jsonrpcs"},
    "McpConnection": {"url": "mcps"},
    "MemcachedConnection": {"url": "memcacheds"},
    "MllpConnection": {"url": "mllps"},
    "OneRecordConnection": {"url": "onerecords"},
    "Pop3Connection": {"url": "pop3s", "user": True},
    "RedisConnection": {"url": "rediss"},
    "RestConnection": {"url": "rests", "async": True},
    "ServerSentEventConnection": {"url": "sses", "async": True},
    "SmtpConnection": {"url": "smtps"},
    "WebSocketConnectionObject": {"url": "wss"},
    "YamlRpcConnection": {"url": "yamlrpcs", "async": True},
    "YamlRpcIoConnection": {"url": "yamlrpcs"},
};

AbstractConnection sub connection(string cls, hash<auto> opts) {
    hash<auto> info = Classes{cls};
    return create_object(cls, "c", "c", sprintf("%s://%s127.0.0.1:1", info.url, info.user ? "user:pass@" : ""), {},
        opts);
}

sub optionRows() {
    foreach string cls in (keys Classes) {
        *hash<auto> known = connection(cls, {}).getConnectionSchemeInfo().options;
        foreach hash<auto> i in ((Options + Missing).pairIterator()) {
            hash<auto> opts = i.value;
            if (opts.size() != known{keys opts}.size()) {
                continue;
            }
            string name = cls + ", " + i.key;
            auto want = exists Missing{i.key} ? NoFile : Client;
            # a client of HttpClientIo or RestClient that the host creates reads the CA certificates when it connects
            auto host_want = i.key == "no such CA file" && !inlist(cls, ReadAtOnce) ? Client : want;
            AbstractConnection plain = connection(cls, opts);
            AbstractConnection permitted = connection(cls, opts);
            host(name + ": permission", True, auto sub () { return permitted.allowEnvReferences(); });
            lent(name + ": permission by the borrower", Denied, "call", plain, "allowEnvReferences");
            foreach string way in (Classes{cls}.async ? ("get", "getAsync") : ("get",)) {
                host(name + ": " + way, host_want, auto sub () { return call_object_method(plain, way, False); });
                lent(name + ": " + way + ", lent", Refused, "call", plain, way, False);
                lent(name + ": " + way + ", lent with the permission", want, "call", permitted, way, False);
            }
            foreach object c in ((plain, permitted)) {
                string what = name + (c === plain ? "" : ", with the permission");
                hidden(what + ": text", opts, auto sub () { return c.opts{keys opts}; });
                hidden(what + ": configuration", opts, auto sub () { return c.getConfigHash().opts{keys opts}; });
                hidden(what + ": members and information", Hidden, auto sub () {
                    return shows(c) || shows(c.getInfo()) || shows(c.getRealOptions()) || shows(c.getInfoAsData())
                        ? "shown" : Hidden;
                });
                hidden(what + ": serialized", Hidden, auto sub () {
                    return shows(Serializable::serializeToData(c)) ? "shown" : Hidden;
                });
            }
            if (want == Client) {
                foreach hash<auto> p in (programs.pairIterator()) {
                    hidden(name + ": the client that the borrower gets, " + p.key, Hidden, auto sub () {
                        return shows(p.value.callFunction("call", permitted, "get", False)) ? "shown" : Hidden;
                    });
                }
                host(name + ": copy and restored object", (Client, Client), auto sub () {
                    AbstractConnection restored = Serializable::deserialize(Serializable::serialize(plain));
                    return (plain.copy().get(False).className() ? Client : "", restored.get(False).className()
                        ? Client : "");
                });
            }
        }
    }
    # both CA options together: one trust store of the client
    hash<auto> both = {"ssl_ca_file": "$QGOV_DIR/ca.pem", "ssl_ca_path": "$QGOV_DIR/cadir"};
    foreach string cls in (("HttpConnection", "RestConnection")) {
        AbstractConnection c = connection(cls, both);
        c.allowEnvReferences();
        host(cls + ", CA file and directory", Client, auto sub () { return c.get(False); });
        lent(cls + ", CA file and directory, lent with the permission", Client, "call", c, "get",
            False);
    }
}

#! The files are used: connections to a server whose CA only the options name
sub tlsRows() {
    # below the directory of the variable, which the parent removes
    string tls = dir + "/tls";
    mkdir(tls, 0700);
    ServiceTlsPki pki(tls);
    TlsTestEndpoint trusted("trusted", pki);
    TlsTestEndpoint unknown("unknown", pki);
    hash<string, hash<auto>> cas = {
        "file": {"ssl_ca_file": "$QGOV_DIR/tls/ca.pem"},
        "directory": {"ssl_ca_path": "$QGOV_DIR/tls/cadir"},
        "both": {"ssl_ca_file": "$QGOV_DIR/tls/ca.pem", "ssl_ca_path": "$QGOV_DIR/tls/cadir"},
    };
    foreach string cls in (("HttpConnection", "RestConnection")) {
        foreach hash<auto> i in (cas.pairIterator()) {
            foreach hash<auto> ping in (({}, {"ping_method": "GET", "ping_path": "/"})) {
                string name = sprintf("%s, server, CA %s, %s", cls, i.key, ping ? "request" : "connection");
                code make = AbstractConnection sub (TlsTestEndpoint server) {
                    string url = (cls == "RestConnection" ? "rests" : "https") + server.url.substr(5);
                    return create_object(cls, "c", "c", url, {}, i.value + ping + {
                        "ssl_verify_cert": True,
                        # in jit mode, the first request waits for the code that it uses to be compiled
                        "connect_timeout": 120s,
                        "timeout": 120s,
                    });
                };
                AbstractConnection c = make(trusted);
                host(name, True, auto sub () {
                    # the reason, if the connection does not work
                    hash<PingInfo> h = c.ping();
                    return h.ok ?: h.info;
                });
                AbstractConnection wrong = make(unknown);
                host(name + ", other issuer", False, auto sub () { return wrong.ping().ok; });
                host(name + ", the poll operation", Client, auto sub () { return c.startPollConnect(); });
                # refused to the borrower: this tells nothing about the connection
                foreach hash<auto> p in (programs.pairIterator()) {
                    hidden(name + ", lent, " + p.key, (False, True, True), auto sub () {
                        date checked = c.last_check;
                        hash<auto> h = p.value.callFunction("call", c, "ping");
                        return (h.ok, c.up, c.last_check == checked);
                    });
                }
                lent(name + ", lent, the poll operation", Refused, "call", c, "startPollConnect");
                c.allowEnvReferences();
                foreach hash<auto> p in (programs.pairIterator()) {
                    hidden(name + ", lent with the permission, " + p.key, True, auto sub () {
                        return p.value.callFunction("call", c, "ping").ok;
                    });
                }
                lent(name + ", lent with the permission, the poll operation", Client, "call", c, "startPollConnect");
                lent(name + ", lent with the permission, the client of the poll operation", Client, "call", c,
                    "getPollImpl");
            }
        }
    }
}

#! A poller that does nothing with its files
class OwnPoller inherits FtpPoller {
    constructor(hash<auto> opts) : FtpPoller(opts) {
    }

    nothing singleFileEvent(hash<FtpPollerFileEventInfo> event) {
    }

    nothing postSingleFileEvent(hash<FtpPollerFileEventInfo> event) {
    }
}

#! The data provider for FTP servers and the FTP poller read the CA certificates when they are created
sub ftpProviderRows() {
    foreach string key in (("CA file", "CA file as a location", "CA file, only a reference")) {
        hash<auto> opts = {"url": "ftps://user:pass@127.0.0.1:1/"} + Options{key};
        string name = "FTP data provider, " + key;
        host(name, Client, auto sub () { return new FtpClientDataProvider(opts); });
        lent(name + ", the borrower's text", Refused, "makeWith", "FtpClientDataProvider", (opts,));

        # the poller connects after it has read the certificates
        opts = {"host": "127.0.0.1", "port": 1, "user": "user", "pass": "pass", "protocol": "ftps",
            "path": "/"} + Options{key};
        name = "FTP poller, " + key;
        host(name, "SOCKET-CONNECT-ERROR", auto sub () { return new OwnPoller(opts); });
        lent(name + ", the borrower's text", Refused, "makeWith", "BorrowerPoller", (opts,));
    }
    host("FTP poller, no such CA file", NoFile, auto sub () {
        return new OwnPoller({"host": "127.0.0.1", "port": 1, "user": "user", "pass": "pass", "protocol": "ftps",
            "path": "/"} + Missing."no such CA file");
    });
    host("FTP data provider, no such CA file", NoFile, auto sub () {
        return new FtpClientDataProvider({"url": "ftps://user:pass@127.0.0.1:1/"} + Missing."no such CA file");
    });
}

#! A class of the host that passes the options of its connections on
class PassingConnection inherits HttpConnection {
    constructor(hash<auto> opts) : HttpConnection("p", "p", "https://127.0.0.1:1", {}, opts) {
    }

    #! Returns True if the options that this class gets have the values
    bool replaced(*hash<auto> options) {
        return shows(getOptionsWithEnvValues(options));
    }
}

#! The options for code that passes them on: who asks, and whether the host permitted it
sub passedRows() {
    hash<auto> opts = Options."CA file" + Cert + {"timeout": 1000};
    hash<auto> values = opts + {
        "ssl_ca_file": dir + "/ca.pem",
        "ssl_cert_path": dir + "/localhost.pem",
        "ssl_key_path": dir + "/localhost.key",
    };
    PassingConnection plain(opts);
    PassingConnection permitted(opts);
    permitted.allowEnvReferences();
    # a connection of a tenant, which names other files
    PassingConnection tenant(opts + {
        "ssl_ca_file": "${QGOV_DIR}/ca.pem",
        "ssl_cert_path": "${QGOV_DIR}/localhost.pem",
        "ssl_key_path": "${QGOV_DIR}/localhost.key",
    });
    host("options to pass on, a tenant's connection", opts + tenant.opts{keys opts}, auto sub () {
        return tenant.getOptionsWithEnvValues(){keys opts};
    });
    foreach PassingConnection c in ((plain, permitted)) {
        bool given = c === permitted;
        string name = "options to pass on" + (given ? ", with the permission" : "");
        host(name, given ? values : opts, auto sub () { return c.getOptionsWithEnvValues(){keys opts}; });
        # getConnectionOptions() gives a CA file as a trust store
        host(name + ", given", (given ? values : opts) - "ssl_ca_file", auto sub () {
            return c.getOptionsWithEnvValues(c.getConnectionOptions()){("ssl_cert_path", "ssl_key_path", "timeout")};
        });
        host(name + ", an option that is replaced at creation", {"proxy": "$QGOV_DIR"}, auto sub () {
            return c.getOptionsWithEnvValues({"proxy": "$QGOV_DIR"});
        });
        host(name + ", no reference", {"ssl_ca_file": "/none"}, auto sub () {
            return c.getOptionsWithEnvValues({"ssl_ca_file": "/none"});
        });
        # the options of other code, such as a tenant's connection, are not the ones that the host permitted
        host(name + ", options of other code", {"ssl_ca_file": "$QGOV_DIR/other.pem"}, auto sub () {
            return c.getOptionsWithEnvValues({"ssl_ca_file": "$QGOV_DIR/other.pem"});
        });
        host(name + ", options of another connection", tenant.opts{keys opts}, auto sub () {
            return c.getOptionsWithEnvValues(tenant.opts){keys opts};
        });
        host(name + ", path", c.urlh.path, auto sub () { return c.getPathWithEnvValues(); });
        host(name + ", the class", given, auto sub () { return c.replaced(); });
        lent(name + ", the borrower", opts, "ownOptions", c, NOTHING);
        lent(name + ", the borrower, given", opts, "ownOptions", c, opts);
        foreach hash<auto> p in (programs.pairIterator()) {
            results += {"name": name + ", the class for the borrower, " + p.key, "want": given,
                "got": outcome(auto sub () { return p.value.callFunction("call", c, "replaced"); })};
            results += {"name": name + ", the class for the borrower, another text, " + p.key, "want": False,
                "got": outcome(auto sub () {
                    return p.value.callFunction("call", c, "replaced", {"ssl_ca_file": "$QGOV_DIR/other.pem"});
                })};
        }
        # the borrower's code never gets it
        hidden(name + ": afterwards", opts, auto sub () { return c.opts{keys opts}; });
    }
    foreach hash<auto> p in (programs.pairIterator()) {
        # the connection was created without the references, so nothing can be permitted for them
        AbstractConnection own = p.value.callFunction("ownClass", opts);
        own.opts += opts;
        host("options of a class of the borrower: permitted, " + p.key, "CONNECTION-ERROR", auto sub () {
            return own.allowEnvReferences();
        });
        hidden("options of a class of the borrower, " + p.key, opts, auto sub () {
            return own.getOptionsWithEnvValues(opts);
        });
    }
    # the same for a sandbox that trusts its code
    Program p = borrower(NOTHING, True);
    AbstractConnection trusted = p.callFunction("ownClass", opts);
    trusted.opts += opts;
    host("options of a class of a trusted sandbox: permitted", "CONNECTION-ERROR", auto sub () {
        return trusted.allowEnvReferences();
    });
    hidden("options of a class of a trusted sandbox", opts, auto sub () {
        return trusted.getOptionsWithEnvValues(opts);
    });
}

#! A row for each program whose own text is refused, or has no value for code that parse options restrict
sub refused(string name, hash<string, string> want, string function, auto arg0, auto arg1, auto arg2) {
    foreach hash<auto> i in (programs.pairIterator()) {
        hidden(name + ", " + i.key, want{i.key}, auto sub () {
            return i.value.callFunction(function, arg0, arg1, arg2);
        });
    }
}

#! A request to an object of the host with a location that the borrower gives, and the borrower's own read
sub requestRows() {
    FtpClient ftp("ftp://127.0.0.1:1/");
    OpenAiRestClientIo openai({"url": "http://127.0.0.1:1", "token": "none"});
    # the forms of a reference, and a location that is given in an option of a location
    hash<string, string> forms = {
        "a path": "$QGOV_DIR/ca.pem",
        "braces": "${QGOV_DIR}/ca.pem",
        "parentheses": "file://$(QGOV_DIR)/ca.pem",
        "$string<>": "file://ca.pem{encoding=$string<file://$QGOV_DIR/ca.pem>}",
        "$json<>": "file://ca.pem{encoding=$json<file://$QGOV_DIR/ca.pem>}",
        "$bin<>": "file://ca.pem{encoding=$bin<file://$QGOV_DIR/ca.pem>}",
    };
    foreach hash<auto> i in (forms.pairIterator()) {
        string location = i.value;
        bool option = i.key =~ /^\$/;
        # the options of a location are literal values: such a location is refused before anything is read
        hash<string, string> unread = option ? (map {$1: "PARSE-ERROR"}, keys Unread) : Unread;
        hash<string, string> undownloaded = option ? (map {$1: "DOWNLOAD-PROTOCOL-ERROR"}, keys Undownloaded)
            : Undownloaded;
        hash<string, code> objects = {
            "CSV profile": object sub () { return new CsvProfileDataProvider(); },
            "OpenAI upload": object sub () { return new OpenAiFileUploadFromLocationDataProvider(openai); },
            "FTP upload": object sub () { return new FtpClientCreateFileLocationDataProvider(ftp); },
            "FTP download": object sub () { return new FtpClientGetFileLocationDataProvider(ftp); },
        };
        hash<string, hash<auto>> req = {
            "CSV profile": {"path": location},
            "OpenAI upload": {"purpose": "assistants", "location": location},
            "FTP upload": {"path": "x", "location": location},
            "FTP download": {"path": "x", "location": replace(location, "ca.pem", "none/none.txt")},
        };
        foreach hash<auto> o in (objects.pairIterator()) {
            object provider = o.value();
            refused(sprintf("request with a location, %s, %s", o.key, i.key), unread, "call", provider, "doRequest",
                (req{o.key},));
        }
        refused("download of a location, " + i.key, undownloaded, "call",
            new UrlDownloader(<UrlDownloadOptions>{"output": "-"}), "download",
            (i.key =~ /path|braces/ ? "file://" + location : location, NOTHING, new BinaryOutputStream()));
        foreach string method in (("getTextFileFromLocation", "getBinaryFileFromLocation",
            "getBinaryStreamFromLocation", "getStreamReaderFromLocation")) {
            refused(sprintf("own read, %s, %s", method, i.key), unread, "callStatic", "FileLocationHandler", method,
                (location,));
        }
        if (!option) {
            host("read of the host, " + i.key, File::readTextFile(dir + "/ca.pem"), auto sub () {
                return FileLocationHandler::getTextFileFromLocation(location);
            });
        }
        # certificates in the options that a caller gives for a client
        if (location =~ /^file:/) {
            foreach string type in (("cert", "key")) {
                hash<auto> opts = {"url": "https://127.0.0.1:1", "ssl_" + type + "_location": location};
                refused(sprintf("%s for a HTTP client, %s", type, i.key), unread, "callStatic",
                    "HttpClientDataProvider",
                    "getHttpConnection", (opts,));
                refused(sprintf("%s for a connection manager, %s", type, i.key), unread, "callStatic",
                    "HttpClientDataProviderBase", "getHttpConnectionManager", (opts,));
                refused(sprintf("%s for a REST client, %s", type, i.key), unread, "callStatic",
                    "RestClientDataProvider",
                    "processRestOptions", (opts,));
            }
        }
    }
    # a permitted location whose option has a location: the permission is for the path of the location only
    foreach string option in (("$string", "$json", "$bin")) {
        string location = "file://$QGOV_DIR/ca.pem{encoding=" + option + "<file://$QGOV_DIR/ca.pem>}";
        RestConnection c("c", "c", "rests://127.0.0.1:1", {}, {"ssl_cert_path": location, "ssl_key_path": location});
        c.allowEnvReferences();
        foreach hash<auto> p in (programs.pairIterator()) {
            hidden(sprintf("permitted location with a location in an option, %s, %s", option, p.key), "PARSE-ERROR",
                auto sub () { return p.value.callFunction("call", c, "get", False); });
        }
    }
}

#! What the borrower cannot do
sub borrowerRows() {
    hash<auto> opts = Options."CA file";
    RestConnection c = connection("RestConnection", opts);
    c.allowEnvReferences();
    lent("own connection", Refused, "makeRest", opts);
    lent("text of its own", Refused, "read", opts.ssl_ca_file);
    lent("permission for a text of its own", False, "holds", opts.ssl_ca_file);
    lent("use of a text of its own", Refused, "use", opts.ssl_ca_file);
    lent("permission of the connection", "METHOD-IS-PRIVATE", "call", c, "grantEnvReferences");
    lent("permission of the module", "METHOD-IS-PRIVATE", "call", c, "grantEnvReferencesInModule");
    lent("permission of the module in a class of its own", "METHOD-IS-PRIVATE", "ownGrant",
        "grantEnvReferencesInModule");
    # the class has this name, but no module exports it
    hidden("key of the module: the class", "object<ConnectionModuleKey>", auto sub () {
        return Class::forName("ConnectionProvider::AbstractConnection").getNormalMethod("grantEnvReferencesInModule")
            .getVariants()[0].getParamTypes()[0].getName();
    });
    lent("key of the module", "CREATE-OBJECT-ERROR", "make", "ConnectionProvider::ConnectionModuleKey");
    # a reference that is written into the options later is refused
    foreach hash<auto> i in (programs.pairIterator()) {
        RestConnection changed = connection("RestConnection", opts);
        changed.allowEnvReferences();
        hidden("changed text, " + i.key, "CONNECTION-ERROR", auto sub () {
            return i.value.callFunction("change", changed, "ssl_ca_file", "$QGOV_DIR/none.pem");
        });
    }
}

const Requests = {
    "list": {"path": "cadir"},
    "stat": {"path": "ca.pem"},
    "get": {"path": "none.txt"},
    "create": {"path": "nodir/x.txt", "data": "x"},
    "delete": {"path": "none.txt"},
    "move": {"source": "none.txt", "target": "other.txt"},
    "copy": {"source": "none.txt", "target": "other.txt"},
};
const Answers = {
    "get": NoFile,
    "create": NoFile,
    "delete": "REMOVE-FILE-ERROR",
    "move": "FILE-STAT-ERROR",
    "copy": "FILE-STAT-ERROR",
};

#! The requests of borrowers with a file data provider
sub providerRows(string name, code provider, bool permitted, bool locked) {
    foreach hash<auto> p in (programs.pairIterator()) {
        foreach hash<auto> i in (Requests.pairIterator()) {
            hidden(sprintf("%s, %s, %s", name, i.key, p.key), permitted ? Answers{i.key} ?? "done" : Refused,
                auto sub () {
                    auto rv = p.value.callFunction("request", provider(p.value), i.key, i.value);
                    return shows(rv) ? rv : "done";
                });
        }
        hidden(sprintf("%s, a path outside, %s", name, p.key),
            permitted ? (locked ? "SANDBOX-ERROR" : NoFile) : Refused, auto sub () {
                return p.value.callFunction("request", provider(p.value), "get", {"path": "../none/none.txt"});
            });
        if (permitted) {
            hidden(sprintf("%s, path of the response, %s", name, p.key), "ca.pem", auto sub () {
                return p.value.callFunction("request", provider(p.value), "stat", {"path": "ca.pem"}).filepath;
            });
        }
    }
}

sub directoryRows() {
    foreach string url in (("dir://$QGOV_DIR", "dir://${QGOV_DIR}", "file://$(QGOV_DIR)/../" + basename(dir),
        "dir://$QGOV_REL")) {
        FilesystemConnection plain("d", "d", url);
        FilesystemConnection permitted("d", "d", url);
        host(url + ": permission", True, auto sub () { return permitted.allowEnvReferences(); });
        host(url + ": get", dir, auto sub () { return plain.get().path(); });
        host(url + ": ping", True, auto sub () { return plain.ping().ok; });
        host(url + ": file location", dir + "/a.txt", auto sub () {
            return plain.getFileLocationRedirect("a.txt", False).location;
        });
        host(url + ": poller", Client, auto sub () { return plain.getDataProvider("filepoller", {"mask": "*.none"}); });
        host(url + ": provider", dir + "/ca.pem", auto sub () {
            return plain.getDataProvider().getChildProvider("stat").doRequest({"path": "ca.pem"}).filepath;
        });
        host(url + ": URL", url, auto sub () { return plain.getConfigHash().url; });
        host(url + ": path without the permission", plain.urlh.path, auto sub () {
            return plain.getPathWithEnvValues();
        });
        host(url + ": path", dir, auto sub () { return permitted.getPathWithEnvValues(); });
        foreach object c in ((plain, permitted)) {
            string name = url + (c === plain ? ", lent" : ", lent with the permission");
            hidden(name + ": members and information", Hidden, auto sub () {
                return shows(c) || shows(c.getInfo()) || shows(c.getInfoAsData())
                    || shows(Serializable::serializeToData(c)) ? "shown" : Hidden;
            });
            lent(name + ": get", Refused, "call", c, "get");
            foreach hash<auto> p in (programs.pairIterator()) {
                hidden(name + ": path, " + p.key, Hidden, auto sub () {
                    return shows(p.value.callFunction("call", c, "getPathWithEnvValues")) ? "shown" : Hidden;
                });
            }
            lent(name + ": file location", Refused, "call", c, "getFileLocationRedirect", ("a.txt", False));
            lent(name + ": poller", Refused, "call", c, "getDataProvider", ("filepoller", {"mask": "*.none"}));
            foreach hash<auto> p in (programs.pairIterator()) {
                hidden(name + ": ping, " + p.key, (c === permitted, True), auto sub () {
                    c.ping();
                    return (p.value.callFunction("call", c, "ping").ok, c.up);
                });
            }
            providerRows(name + ": provider", object sub (Program p) {
                return p.callFunction("call", c, "getDataProvider");
            }, c === permitted, True);
        }
    }
    FilesystemConnection none("d", "d", "dir://$QGOV_DIR/none");
    none.allowEnvReferences();
    host("no such directory", "CONNECTION-ERROR", auto sub () { return none.get(); });
    foreach hash<auto> p in (programs.pairIterator()) {
        hidden("no such directory: ping, " + p.key, (False, False), auto sub () {
            hash<auto> h = p.value.callFunction("call", none, "ping");
            return (h.ok, shows(h.info));
        });
    }
    lent("own directory connection", Refused, "makeDir", "dir://$QGOV_DIR");
    lent("own provider", Refused, "makeProvider", "$QGOV_DIR");

    # a directory without a reference is given as before
    FilesystemConnection literal("d", "d", "dir://" + dir + "/../" + basename(dir));
    host("directory without a reference: nothing to permit", False, auto sub () {
        return literal.allowEnvReferences();
    });
    host("directory without a reference: get", dir, auto sub () { return literal.get().path(); });
    host("directory without a reference: path", dir, auto sub () { return literal.getInfo().url_hash.path; });

    foreach bool lock in ((False, True)) {
        string name = lock ? "locked provider" : "provider";
        FileDataProvider p({"root": "$QGOV_DIR", "lock": lock});
        host(name + " of the host", dir + "/ca.pem", auto sub () {
            return p.getChildProvider("stat").doRequest({"path": "ca.pem"}).filepath;
        });
        providerRows(name + " of the host", object sub (Program pgm) { return p; }, True, lock);
        # code that a sandbox governs can be in a class of the host's Program; a class of a sandboxed Program is refused
        hash<string, code> ways = {
            "root": auto sub () { return HostProvider::root(p); },
            "check": auto sub () { return HostProvider::check(p); },
            "child": auto sub () { return HostProvider::child(p); },
        };
        foreach hash<auto> i in (ways.pairIterator()) {
            host(name + ", a subclass of the host, " + i.key, dir + (i.key == "root" ? "" : "/ca.pem"), i.value);
            hidden(name + ", a subclass in a governed call, " + i.key, "PERMISSION-DENIED", auto sub () {
                return SandboxManager::callGoverned(i.value, programs.sandbox);
            });
        }
        foreach object o in ((p, p.getChildProvider("get"))) {
            hidden(name + " of the host: serialized", Hidden, auto sub () {
                return shows(Serializable::serializeToData(o)) ? "shown" : Hidden;
            });
        }
        host(name + " of the host, restored", dir + "/ca.pem", auto sub () {
            FileDataProvider restored = Serializable::deserialize(Serializable::serialize(p));
            return restored.getChildProvider("stat").doRequest({"path": "ca.pem"}).filepath;
        });
        providerRows(name + " of the host, restored", object sub (Program pgm) {
            return Serializable::deserialize(Serializable::serialize(p));
        }, False, lock);
    }
}

#! What a client of UnawareConnection gets
class OptionHolder {
    public {
        hash<auto> opts;
    }

    constructor(hash<auto> opts) {
        self.opts = opts;
    }
}

#! A connection class with the options of an HTTP connection, whose clients do not know references
class UnawareConnection inherits HttpBasedConnection {
    public {
        const ConnectionScheme = <ConnectionSchemeInfo>{
            "cls": Class::forName("UnawareConnection"),
            "schemes": {"unaware": True},
            "options": HttpConnection::ConnectionScheme.options,
            "required_options": "",
        };
    }

    constructor(hash<auto> opts) : HttpBasedConnection("u", "u", "unaware://127.0.0.1:1", {}, opts) {
    }

    string getType() {
        return "unaware";
    }

    private object getImpl(bool connect = True, *hash<auto> rtopts) {
        return new OptionHolder(opts);
    }

    private setChildCapabilities() {
    }

    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }
}

#! Connections that worked before references were kept in their options
sub sameAsBeforeRows() {
    # a class that does not declare that its clients replace references gets the values
    hash<auto> opts = {
        "ssl_cert_path": "$QGOV_DIR/localhost.pem",
        "ssl_key_path": "$QGOV_DIR/localhost.key",
        "ssl_ca_file": "$QGOV_DIR/ca.pem",
        "ssl_ca_path": "$QGOV_DIR/cadir",
        "negotiate_keytab": "$QGOV_DIR/kt",
        "negotiate_credential_cache": "$QGOV_DIR/cc",
    };
    UnawareConnection unaware(opts);
    foreach hash<auto> i in (opts.pairIterator()) {
        host("a class without support, " + i.key, dir + i.value.substr(9), auto sub () {
            return cast<OptionHolder>(unaware.get(False)).opts{i.key};
        });
    }
    # a location that is empty with the values counts as not set
    foreach string cls in (("HttpConnection", "JsonRpcConnection", "RestConnection", "YamlRpcConnection")) {
        foreach string opt in (("ssl_cert_path", "ssl_key_path", "ssl_ca_file", "ssl_ca_path")) {
            foreach string way in (("get", "getAsync")) {
                host(sprintf("%s, %s is an undefined variable: %s", cls, opt, way), Client, auto sub () {
                    return call_object_method(connection(cls, {(opt): "$QGOV_UNDEFINED"}), way, False);
                });
            }
        }
    }
    # code that is restricted from the network only gets environment variables, and the client of the host's connection
    Program p = borrower(PO_NO_NETWORK);
    foreach string cls in (("HttpConnection", "RestConnection")) {
        foreach string name in (("CA file", "CA directory")) {
            AbstractConnection c = connection(cls, Options{name});
            foreach string what in (("", " with the permission")) {
                host(sprintf("%s, %s, lent%s to code without network", cls, name, what), Client, auto sub () {
                    if (what) {
                        c.allowEnvReferences();
                    }
                    return p.callFunction("call", c, "getAsync");
                });
            }
        }
    }
}

optionRows();
ftpProviderRows();
sameAsBeforeRows();
tlsRows();
passedRows();
borrowerRows();
requestRows();
directoryRows();
print(make_json(results));
