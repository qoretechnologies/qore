#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by the ReplacedCaPaths-*.qtest tests: prints one "caller|files|case|error" line per request to a TLS server on
# the loopback interface, and then one "caller|same|locations|error|error with the paths written out" line for each
# pair of requests with the same CA certificates; the cases "redirect" send the request to an HTTP server that
# redirects to the TLS server, and the cases "WebSocket" connect a second time after the file was removed.  TEST_CA_DIR
# is an empty directory, where the program creates the certificates

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires Util
%requires FsUtil
%requires DataProvider
%requires ConnectionProvider
%requires RestClient
%requires WebSocketClient
%requires HttpServer
%requires WebSocketHandler
%requires Logger
%requires ../../../LiveProviderTest.qm
%requires ../../../ServiceTlsTestPki.qm

const ConnInfo = {"name": "c", "display_name": "c", "short_desc": "c", "desc": "c"};

# In the native modes, the tests compile each function in the thread that calls it first (see ExecModeHarness), also in
# the server: the first request can take minutes on a busy host, far more than the default limits of 45 seconds.  A
# request that hangs still ends with an error before the time limit of the whole test.
const Timeouts = {"connect_timeout": 10m, "timeout": 10m};

#! sends a request with a data provider of a connection with CA certificates given by variables
sub send_request(string cls, string scheme, string kind, hash<auto> opts) {
    create_object(cls, ConnInfo + {
        "url": sprintf("%s://127.0.0.1:%d/", scheme, servers{kind}.port),
        "opts": {"http_version": "1.1"} + Timeouts + opts,
    }).getDataProvider().getChildProviderEx("get").doRequest({"path": "/"});
}

#! an HTTP server that redirects each request to the TLS server
class RedirectServer {
    public {
        int port;
    }

    private {
        Socket listener();
        Counter done(1);
    }

    constructor(int target) {
        listener.bind("127.0.0.1:0");
        listener.listen();
        port = listener.getSocketInfo().port;
        background run(target);
    }

    private run(int target) {
        on_exit done.dec();
        while (True) {
            Socket s = listener.accept();
            try {
                hash<auto> h = s.readHTTPHeader(20s);
                if (h.path == "/stop") {
                    return;
                }
                s.sendHTTPResponse(302, "Found", "1.1",
                    {"Location": sprintf("https://127.0.0.1:%d/", target), "Connection": "close"}, "");
            } catch (hash<ExceptionInfo> ex) {
                stderr.printf("redirect: %s: %s\n", ex.err, ex.desc);
            }
        }
    }

    #! stops the server
    stop() {
        Socket s();
        s.connect("127.0.0.1:" + port, 20s);
        s.sendHTTPMessage("GET", "/stop", "1.1", {"Connection": "close"});
        done.waitForZero();
    }
}

#! returns the cases with the CA certificates of the PKI in the directory "pki" of TEST_CA_DIR
hash<string, code> sub get_cases() {
    hash<string, code> rv;
    foreach hash<auto> i in ({
        "file": {"ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem"},
        "directory": {"ssl_ca_path": "$TEST_CA_DIR/pki/cadir"},
        "both": {"ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem", "ssl_ca_path": "$TEST_CA_DIR/pki/cadir"},
        # each of the two has a certificate that the other one does not have
        "both, issuer in the file": {
            "ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem",
            "ssl_ca_path": "$TEST_CA_DIR/other/cadir",
        },
        "both, issuer in the directory": {
            "ssl_ca_file": "$TEST_CA_DIR/other/ca.pem",
            "ssl_ca_path": "$TEST_CA_DIR/pki/cadir",
        },
        "other issuer": {"ssl_ca_file": "$TEST_CA_DIR/other/ca.pem"},
        "other issuer, directory": {"ssl_ca_path": "$TEST_CA_DIR/other/cadir"},
        "other issuer, both": {
            "ssl_ca_file": "$TEST_CA_DIR/other/ca.pem",
            "ssl_ca_path": "$TEST_CA_DIR/other/cadir",
        },
    }.pairIterator()) {
        rv{i.key} = get_case("HttpConnection", "https", "trusted", i.value);
    }
    rv{"REST"} = get_case("RestConnection", "rests", "trusted", {"ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem"});
    rv{"server of another issuer"} = get_case("HttpConnection", "https", "unknown",
        {"ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem"});
    # the client needs the certificates only for the server that it is redirected to
    rv{"redirect"} = get_case("HttpConnection", "http", "redirect", {"ssl_ca_file": "$TEST_CA_DIR/pki/ca.pem"});
    rv{"redirect, directory"} = get_case("HttpConnection", "http", "redirect",
        {"ssl_ca_path": "$TEST_CA_DIR/pki/cadir"});
    rv{"redirect, missing file"} = get_case("HttpConnection", "http", "redirect",
        {"ssl_ca_file": "$TEST_CA_DIR/pki/none.pem"});
    # the client reads the certificates each time it connects
    rv{"WebSocket"} = get_websocket_case(True);
    rv{"WebSocket, connected later"} = get_websocket_case(False);
    return rv;
}

#! returns a case that connects, removes the file with the certificate, and connects again
code sub get_websocket_case(bool connect) {
    return sub () {
        WebSocketClient::WebSocketClient c = create_object("WebSocketConnectionObject", ConnInfo + {
            "url": sprintf("wss://127.0.0.1:%d/", ws_port),
            "opts": Timeouts + {"ssl_verify_cert": True, "ssl_ca_file": "$TEST_CA_DIR/removed.pem"},
        }).get(connect);
        if (!connect) {
            c.connect();
        }
        c.disconnect();
        unlink(ENV.TEST_CA_DIR + "/removed.pem");
        c.connect();
        c.disconnect();
    };
}

#! writes the file that a case removes
sub write_removed_file() {
    File f();
    f.open2(ENV.TEST_CA_DIR + "/removed.pem", O_CREAT | O_TRUNC | O_WRONLY, 0600);
    f.write(pki.ca_pem);
}

code sub get_case(string cls, string scheme, string kind, hash<auto> opts) {
    return sub () { send_request(cls, scheme, kind, opts); };
}

#! returns the error of a request
string sub get_error(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return replace(ex.err + ": " + ex.desc, "\n", " ");
    }
    return "";
}

#! prints the error of a request
sub report(string caller, string files, string name, code c) {
    printf("%s|%s|%s|%s\n", caller, files, name, get_error(c));
}

#! creates a directory with the given files
string sub make_dir(string name, hash<string, data> files) {
    string dir = "entries/" + name;
    mkdir_ex(ENV.TEST_CA_DIR + "/" + dir, 0700, True);
    foreach hash<auto> i in (files.pairIterator()) {
        File f();
        f.open2(ENV.TEST_CA_DIR + "/" + dir + "/" + i.key, O_CREAT | O_EXCL | O_WRONLY, 0600);
        f.write(i.value);
    }
    return dir;
}

#! returns the CA locations that a client reads or does not read, relative to TEST_CA_DIR
hash<string, hash<auto>> sub get_locations() {
    string ca = pki.ca_pem;
    string unrelated = other.ca_pem;
    # the hashed name of the CA certificate
    string name = list_files(pki.ca_path)[0];
    string trusted = replace(ca, " CERTIFICATE", " TRUSTED CERTIFICATE");
    string damaged = replace(unrelated, "MII", "AAA");
    hash<string, string> dirs = {
        "good": make_dir("good", {name: ca}),
        "empty file": make_dir("empty-file", {name: ca, "00000000.0": ""}),
        "only an empty file": make_dir("only-empty", {name: ""}),
        "comment before": make_dir("comment", {name: "# comment\n" + ca}),
        "commented out": make_dir("commented-out", {name: "#" + ca}),
        "indented": make_dir("indented", {name: "  " + ca}),
        "trusted certificate": make_dir("trusted", {name: trusted}),
        "DER": make_dir("der", {name: (new SSLCertificate(ca)).getDER()}),
        "damaged first": make_dir("damaged-first", {name: damaged + ca}),
        "damaged last": make_dir("damaged-last", {name: ca + damaged}),
        "second in the file": make_dir("second", {name: unrelated + ca}),
        "name of another certificate": make_dir("wrong-name", {"00000000.0": ca}),
        "second number": make_dir("second-number", {name[0..7] + ".1": ca}),
        "without a hashed name": make_dir("not-hashed", {"ca.pem": ca}),
        "empty": make_dir("empty", {}),
        "missing": "entries/missing",
    };
    hash<string, hash<auto>> rv = map {"directory, " + $1.key: {"ssl_ca_path": $1.value}}, dirs.pairIterator();
    foreach string k in (("good", "empty file", "missing", "empty", "commented out")) {
        rv{"other file and directory, " + k} = {"ssl_ca_file": "other/ca.pem", "ssl_ca_path": dirs{k}};
        rv{"file and directory, " + k} = {"ssl_ca_file": "pki/ca.pem", "ssl_ca_path": dirs{k}};
    }
    foreach string k in (("only an empty file", "commented out", "trusted certificate", "DER", "damaged first",
            "second in the file")) {
        rv{"file, " + k} = {"ssl_ca_file": dirs{k} + "/" + name};
    }
    rv{"file, missing"} = {"ssl_ca_file": "entries/none.pem"};
    return rv;
}

#! returns a call that requests with the CA locations, which are given with a variable or written out
code sub get_location_case(hash<auto> locations, bool variable) {
    string dir = variable ? "$TEST_CA_DIR/" : (ENV.TEST_CA_DIR + "/");
    return get_case("HttpConnection", "https", "trusted", map {$1.key: dir + $1.value}, locations.pairIterator());
}

#! returns a call of a call in the Program
code sub get_caller(Program p, bool governed) {
    return governed
        ? sub (code c) { SandboxManager::callGoverned(c, p); }
        : sub (code c) { p.callFunction("call", c); };
}

#! returns the names of the files of a directory
list<string> sub list_files(string path) {
    Dir d();
    d.chdir(path);
    return d.listFiles();
}

mkdir_ex(ENV.TEST_CA_DIR + "/pki", 0700);
mkdir_ex(ENV.TEST_CA_DIR + "/other", 0700);
our ServiceTlsPki pki(ENV.TEST_CA_DIR + "/pki");
our ServiceTlsPki other(ENV.TEST_CA_DIR + "/other");
our hash<string, object> servers = {
    "trusted": new TlsTestEndpoint("trusted", pki),
    "unknown": new TlsTestEndpoint("unknown", pki),
};
servers.redirect = new RedirectServer(servers.trusted.port);
our HttpServer ws_server(<HttpServerOptionInfo>{"logger": new Logger("ws", LoggerLevel::getLevelInfo())});
ws_server.setDefaultHandler("ws", new WebSocketHandler());
our int ws_port = ws_server.addListener(<HttpListenerOptionInfo>{
    "node": "127.0.0.1",
    "service": 0,
    "cert": new SSLCertificate(pki.localhost_cert),
    "key": new SSLPrivateKey(pki.localhost_key),
}).port;

foreach hash<auto> i in (get_cases().pairIterator()) {
    code c = i.value;
    write_removed_file();
    report("host", "-", i.key, c);
    foreach string files in (("refused", "allowed")) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(files != "refused");
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
        p.setSandboxManager(sm);
        p.parse("sub call(code c) { c(); }", "sandbox");
        write_removed_file();
        report("governed", files, i.key, sub () { SandboxManager::callGoverned(c, p); });
        write_removed_file();
        report("sandbox", files, i.key, sub () { p.callFunction("call", c); });
    }
}

# the same certificates are accepted and refused as by a client that reads the locations itself
hash<string, code> callers = {"host": sub (code c) { c(); }};
foreach string caller in (("governed", "sandbox", "restricted", "no files")) {
    int po = PO_NEW_STYLE | PO_NO_EXTERNAL_INFO;
    if (caller == "no files") {
        po |= PO_NO_FILESYSTEM;
    }
    Program p(po);
    if (caller == "governed" || caller == "sandbox") {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        p.setSandboxManager(sm);
    }
    p.parse("sub call(code c) { c(); }", "caller");
    callers{caller} = get_caller(p, caller == "governed");
}
foreach hash<auto> l in (get_locations().pairIterator()) {
    foreach hash<auto> i in (callers.pairIterator()) {
        code call = i.value;
        code variable = get_location_case(l.value, True);
        code written = get_location_case(l.value, False);
        printf("%s|same|%s|%s|%s\n", i.key, l.key, get_error(sub () { call(variable); }),
            get_error(sub () { call(written); }));
    }
}
servers.redirect.stop();
delete ws_server;
