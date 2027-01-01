#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by the ReplacedCaPaths-*.qtest tests: code of a Program that was lent a connection creates the connection's
# clients itself, in each way that a connection offers, and uses them with a server on the loopback interface; prints
# one "caller|connection|locations|method|error|error with the paths written out" line for each pair of calls.
# TEST_CA_DIR is an empty directory, where the program creates the certificates.  The argument gives the calls:
# "governed" and "other" for every connection and location with the callers with and without a sandbox, "selected" for
# the callers, connections and locations in Selected

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires Util
%requires FsUtil
%requires DataProvider
%requires ConnectionProvider
%requires RestClient
%requires RestClientIo
%requires ServerSentEventClient
%requires WebSocketClient
%requires ChromaRestClient
%requires UnstructuredRestClient
%requires JsonRpcConnection
%requires YamlRpcClient
%requires HttpServer
%requires WebSocketHandler
%requires Logger
%requires ../../../LiveProviderTest.qm
%requires ../../../ServiceTlsTestPki.qm

const ConnInfo = {"name": "c", "display_name": "c", "short_desc": "c", "desc": "c"};

#! the code of the Programs that are lent a connection
const Tenant = "
our code wait;
our string pin;
sub init(code c, string cert) { wait = c; pin = cert; }
sub run(object c, string method) {
    switch (method) {
        case 'get': c.get(True); break;
        case 'copy': c.copy().get(True); break;
        case 'later': c.get(False).connect(); break;
        case 'async': use(c.getAsync(False), c.url); break;
        case 'poll': c.getPollImpl().connect(); break;
        case 'platform': c.getPlatformClient().restGet('/'); break;
        case 'platform, own pin': c.getPlatformClient({'ssl_pinned_cert': pin}).restGet('/'); break;
        case 'provider': c.getDataProvider().getChildProviderEx('get').doRequest({'path': '/'}); break;
        case 'ping': c.ping(1); break;
        case 'start poll': finish(c.startPollConnect()); break;
        case 'handler': c.getFileLocationHandler(); break;
    }
}
sub finish(AbstractPollOperation op) {
    while (*hash<SocketPollInfo> i = op.continuePoll()) {
        wait(i);
    }
}
sub use(object o, string url) {
    if (o.className() == 'HttpClientConnectionManager') {
        o.leaseConnection(url, False);
    } else if (o.className() =~ /^(WebSocket|ServerSentEvent)/) {
        o.connect();
    } else if (o.className() =~ /RpcClientIo$/) {
        o.callArgs('test');
    } else {
        o.restGet('/');
    }
}
";

#! returns a connection with the given CA certificates
object sub make_connection(string cls, string url, hash<auto> opts, *bool signer) {
    object rv = create_object(cls, ConnInfo + {"url": url, "opts": {"ssl_verify_cert": True} + opts});
    # the host permits the references for the code that it lends the connection to
    cast<AbstractConnection>(rv).allowEnvReferences();
    if (signer) {
        cast<RestConnection>(rv).setAltTokenSigner(string sub (auto x) { return "signature"; }, "X-Signature");
    }
    return rv;
}

#! the response of the servers: a token, or an empty hash
hash<auto> sub get_response(string path, hash<auto> hdr, *data body) {
    return {
        "code": 200,
        "body": path =~ /token$/ ? "{\"access_token\":\"t\",\"token_type\":\"Bearer\",\"expires_in\":3600}" : "{}",
    };
}

#! waits until a poll operation can continue
sub wait_for_socket(hash<SocketPollInfo> i) {
    Socket::poll((i,), 15s);
}

#! returns the error of a call
string sub get_error(Program p, object c, string method) {
    try {
        p.callFunction("run", c, method);
    } catch (hash<ExceptionInfo> ex) {
        return replace(ex.err + ": " + ex.desc, "\n", " ");
    }
    return "";
}

mkdir_ex(ENV.TEST_CA_DIR + "/pki", 0700);
our ServiceTlsPki pki(ENV.TEST_CA_DIR + "/pki");
our TlsTestEndpoint tls("trusted", pki, \get_response());
our TlsTestEndpoint plain("plain", pki, \get_response());
our HttpServer ws_server(<HttpServerOptionInfo>{"logger": new Logger("ws", LoggerLevel::getLevelInfo())});
ws_server.setDefaultHandler("ws", new WebSocketHandler());
our int wss_port = ws_server.addListener(<HttpListenerOptionInfo>{
    "node": "127.0.0.1",
    "service": 0,
    "cert": new SSLCertificate(pki.localhost_cert),
    "key": new SSLPrivateKey(pki.localhost_key),
}).port;
our int ws_port = ws_server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;

# In the native modes, the tests compile each function in the thread that calls it first (see ExecModeHarness), also in
# the server: the first request can take minutes on a busy host, far more than the default limits of 45 seconds.  A
# request that hangs still ends with an error before the time limit of the whole test.
const Timeouts = {"connect_timeout": 10m, "timeout": 10m};

const Http1 = {"http_version": "1.1"} + Timeouts;
hash<string, hash<auto>> connections = {
    "https": {"cls": "HttpConnection", "port": tls.port, "opts": Http1},
    "http": {"cls": "HttpConnection", "port": plain.port, "opts": Http1},
    "rests": {"cls": "RestConnection", "port": tls.port, "opts": Http1},
    "rest": {"cls": "RestConnection", "port": plain.port, "opts": Http1},
    "wss": {"cls": "WebSocketConnectionObject", "port": wss_port, "opts": Timeouts},
    "ws": {"cls": "WebSocketConnectionObject", "port": ws_port, "opts": Timeouts},
    "sses": {"cls": "ServerSentEventConnection", "port": tls.port, "opts": Http1},
    "sse": {"cls": "ServerSentEventConnection", "port": plain.port, "opts": Http1},
    "chromas": {"cls": "ChromaRestConnection", "port": tls.port, "opts": Http1},
    "chroma": {"cls": "ChromaRestConnection", "port": plain.port, "opts": Http1},
    "unstructuredhttp": {"cls": "UnstructuredRestConnection", "port": plain.port, "opts": Http1 + {
        "platform_url": sprintf("https://127.0.0.1:%d", tls.port),
        "apikey": "x",
    }},
    "http, TLS proxy, not verified": {"cls": "HttpConnection", "port": plain.port, "opts": Http1 + {
        "proxy": sprintf("https://127.0.0.1:%d", tls.port),
        "ssl_verify_cert": False,
    }},
    "unstructuredhttp, not verified": {"cls": "UnstructuredRestConnection", "port": plain.port, "opts": Http1 + {
        "platform_url": sprintf("https://127.0.0.1:%d", tls.port),
        "apikey": "x",
        "ssl_verify_cert": False,
    }},
    "unstructuredhttp, pinned": {"cls": "UnstructuredRestConnection", "port": plain.port, "opts": Http1 + {
        "platform_url": sprintf("https://127.0.0.1:%d", tls.port),
        "apikey": "x",
        "ssl_pinned_cert": pki.localhost_cert,
    }},
    "rests, pinned": {"cls": "RestConnection", "port": tls.port, "opts": Http1 + {
        "ssl_pinned_cert": pki.localhost_cert,
    }},
    # the clients make a signed token request first
    "rests, signer": {"cls": "RestConnection", "port": tls.port, "opts": Http1 + get_token_options(tls.port),
        "signer": True},
    "jsonrpcs": {"cls": "JsonRpcConnection", "port": tls.port, "opts": Http1},
    "jsonrpc": {"cls": "JsonRpcConnection", "port": plain.port, "opts": Http1},
    "yamlrpcs": {"cls": "YamlRpcConnection", "port": tls.port, "opts": Http1},
    "yamlrpc": {"cls": "YamlRpcConnection", "port": plain.port, "opts": Http1},
};

#! returns the options of a client that gets a token from the server first
hash<auto> sub get_token_options(int port) {
    string url = sprintf("https://127.0.0.1:%d/token", port);
    return {
        "oauth2_grant_type": "client_credentials",
        "oauth2_client_id": "id",
        "oauth2_client_secret": "secret",
        "oauth2_token_url": url,
        "oauth2_alt_token_url": url,
    };
}

# {dir} is the variable, or the directory
hash<string, hash<auto>> locations = {
    "file": {"ssl_ca_file": "{dir}/pki/ca.pem"},
    "directory": {"ssl_ca_path": "{dir}/pki/cadir"},
    "missing file": {"ssl_ca_file": "{dir}/pki/none.pem"},
    "missing directory": {"ssl_ca_path": "{dir}/pki/none"},
    "file URL": {"ssl_ca_file": "file://{dir}/pki/ca.pem"},
    "missing file URL": {"ssl_ca_file": "file://{dir}/pki/none.pem"},
    "file URL and missing directory": {"ssl_ca_file": "file://{dir}/pki/ca.pem", "ssl_ca_path": "{dir}/pki/none"},
    "file and data": {"ssl_ca_file": "{dir}/pki/ca.pem", "ssl_ca_cert_data": pki.ca_pem},
    "missing file and data": {"ssl_ca_file": "{dir}/pki/none.pem", "ssl_ca_cert_data": pki.ca_pem},
    "file and trust store": {
        "ssl_ca_file": "{dir}/pki/ca.pem",
        "ssl_trust_store": new SSLTrustStore(new SSLCertificate(pki.ca_pem)),
    },
    # the store has another certificate than the one of the server's issuer, which is in the file
    "file and trust store of another issuer": {
        "ssl_ca_file": "{dir}/pki/ca.pem",
        "ssl_trust_store": new SSLTrustStore(new SSLCertificate(pki.other_cert)),
    },
    "missing file and trust store": {
        "ssl_ca_file": "{dir}/pki/none.pem",
        "ssl_trust_store": new SSLTrustStore(new SSLCertificate(pki.ca_pem)),
    },
};

# the restrictions of the calling code; the callers with two are given fewer locations
const Callers = {
    "sandbox": 0,
    "sandbox without files": 0,
    "restricted": 0,
    "no files": PO_NO_FILESYSTEM,
    "no network": PO_NO_NETWORK,
    "sandbox, no network": PO_NO_NETWORK,
    "sandbox, no files": PO_NO_FILESYSTEM,
    "sandbox, no files or network": PO_NO_FILESYSTEM | PO_NO_NETWORK,
    "sandbox without files, no files or network": PO_NO_FILESYSTEM | PO_NO_NETWORK,
};

#! the calls for "selected": each kind of restriction, connection class and location that is read in another way
const Selected = {
    "callers": ("sandbox", "sandbox without files", "restricted", "no files", "no network", "sandbox, no network"),
    "connections": ("https", "http", "rests", "wss", "sses", "chromas", "unstructuredhttp", "unstructuredhttp, pinned",
        "http, TLS proxy, not verified", "rests, signer", "jsonrpcs", "yamlrpcs"),
    "locations": ("file", "directory", "missing file", "file URL", "missing file URL", "file and data",
        "missing file and trust store", "file and trust store of another issuer"),
    # the connections for the locations that the options or a URL give in another way
    "other_locations": ("https", "rests", "unstructuredhttp"),
};

our string calls = shift ARGV ?? "";
if (!inlist(calls, ("governed", "other", "selected"))) {
    throw "ARGUMENT-ERROR", sprintf("unknown calls %y", calls);
}

foreach string caller in (keys Callers) {
    if (calls == "selected" ? !inlist(caller, Selected.callers) : (caller =~ /^sandbox/) != (calls == "governed")) {
        continue;
    }
    int po = PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | Callers{caller};
    Program p(po);
    if (caller =~ /^sandbox/) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(caller !~ /without files/);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(False);
        p.setSandboxManager(sm);
    }
    p.parse(Tenant, "tenant");
    # code without network access may not wait on a socket itself
    p.callFunction("init", \wait_for_socket(), pki.localhost_cert);
    foreach hash<auto> c in (connections.pairIterator()) {
        if (calls == "selected" && !inlist(c.key, Selected.connections)) {
            continue;
        }
        string scheme = c.key.split(",")[0];
        list<string> methods = scheme == "unstructuredhttp" ? ("platform", "platform, own pin")
            : ("get", "copy", "later", "async", "poll");
        if (c.key =~ /^(http|rest)/) {
            methods += "provider";
        }
        # the calls that create their client in another way
        if (c.key =~ /^(https?|rests?|sses?|wss?|(json|yaml)rpcs?)$/) {
            methods += ("ping", "start poll");
        }
        if (c.key =~ /^rests?$/) {
            methods += "handler";
        }
        foreach hash<auto> l in (locations.pairIterator()) {
            if (caller =~ /, no / && l.key =~ /URL| and /) {
                continue;
            }
            if (calls == "selected" && (!inlist(l.key, Selected.locations)
                || (l.key =~ /URL| and / && !inlist(c.key, Selected.other_locations)))) {
                continue;
            }
            foreach string method in (methods) {
                # these are checked with the locations that are read here only
                if (l.key =~ /URL| and / && method =~ /^(ping|start poll|handler)$/) {
                    continue;
                }
                list<string> errors = map get_error(p, make_connection(c.value.cls,
                    sprintf("%s://127.0.0.1:%d/", scheme, c.value.port), c.value.opts + get_locations(l.value, $1),
                    c.value.signer), method), ("$TEST_CA_DIR", ENV.TEST_CA_DIR);
                printf("%s|%s|%s|%s|%s\n", caller, c.key, l.key, method, errors.join("|"));
            }
        }
    }
}
delete ws_server;

#! returns the options with the directory in place of "{dir}"
hash<auto> sub get_locations(hash<auto> opts, string dir) {
    return map {$1.key: $1.value.typeCode() == NT_STRING ? replace($1.value, "{dir}", dir) : $1.value},
        opts.pairIterator();
}
