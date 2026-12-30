#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by ReplacedPathErrors.qtest: code of a Program that was lent a connection uses files that the connection names;
# prints one "caller|connection|method|error|error with the paths written out" line for each pair of calls.  TEST_REAL
# is a directory that has the file "f" and the directory "sub"

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires ConnectionProvider
%requires FileDataProvider
%requires FilePoller
%requires RestClient
%requires RestClientIo
%requires WebSocketClient
%requires ServerSentEventClient
%requires ../../../LiveProviderTest.qm

const ConnInfo = {"name": "c", "display_name": "c", "short_desc": "c", "desc": "c"};

#! the code of the Programs that are lent a connection
const Tenant = "
sub run(object c, string method) {
    switch (method) {
        case 'get': c.get(True); break;
        case 'ping': c.ping(1); break;
        case 'status': c.ping(); throw 'STATUS', c.status;
        case 'list': request(c.getDataProvider(), 'list', {'path': '.'}); break;
        case 'stat': request(c.getDataProvider(), 'stat', {'path': 'none'}); break;
        case 'read': request(c.getDataProvider(), 'get', {'path': 'none'}); break;
        case 'delete': request(c.getDataProvider(), 'delete', {'path': 'none'}); break;
        case 'async': use(c.getAsync(False), c.url); break;
        case 'poll': c.getPollImpl().connect(); break;
        case 'start poll': c.startPollConnect().continuePoll(); break;
        case 'provider': c.getDataProvider().getChildProviderEx('get').doRequest({'path': '/'}); break;
    }
}
sub request(object dp, string name, hash<auto> req) {
    dp.getChildProviderEx(name).doRequest(req);
}
sub use(object o, string url) {
    if (o.className() == 'HttpClientConnectionManager') {
        o.leaseConnection(url, False);
    } else if (o.className() =~ /^(WebSocket|ServerSentEvent)/) {
        o.connect();
    } else {
        o.restGet('/');
    }
}
";

const FileMethods = ("get", "ping", "status", "list", "stat", "read", "delete");
const ClientMethods = ("get", "ping", "async", "poll", "start poll");
hash<string, hash<auto>> connections = {
    "directory": {"cls": "FilesystemConnection", "url": "file://{dir}", "methods": FileMethods},
    "denied directory": {"cls": "FilesystemConnection", "url": "file://{dir}/sub", "methods": FileMethods},
    "missing directory": {"cls": "FilesystemConnection", "url": "file://{dir}/none", "methods": FileMethods},
    "file": {"cls": "FilesystemConnection", "url": "file://{dir}/f", "methods": FileMethods},
} + map {
    $1.key: {
        "cls": $1.value,
        "url": $1.key + "://127.0.0.1:1/",
        "opts": {"ssl_cert_path": "{dir}/cert.pem", "ssl_key_path": "{dir}/key.pem"},
        "methods": ClientMethods + ($1.key =~ /^(http|rest)s/ ? ("provider",) : ()),
    },
}, {
    "https": "HttpConnection",
    "rests": "RestConnection",
    "wss": "WebSocketConnectionObject",
    "sses": "ServerSentEventConnection",
}.pairIterator();

#! returns the error of a call, with everything that it holds
string sub get_error(Program p, hash<auto> info, string method, string dir) {
    AbstractConnection c = create_object(info.cls, ConnInfo + {
        "url": replace(info.url, "{dir}", dir),
        "opts": map {$1.key: replace($1.value, "{dir}", dir)}, (info.opts ?? {}).pairIterator(),
    });
    # the host permits the references for the code that it lends the connection to
    c.allowEnvReferences();
    string rv;
    try {
        p.callFunction("run", c, method);
        return "";
    } catch (hash<ExceptionInfo> ex) {
        *hash<ExceptionInfo> i = ex;
        while (i) {
            rv += sprintf("%s: %s %y", i.err, i.desc, i.arg);
            i = i.next;
        }
    }
    return replace(replace(rv, "\n", " "), "|", "/");
}

foreach hash<auto> caller in ({
    "sandbox": 0,
    "sandbox, one directory": 0,
    "sandbox without files": 0,
    "sandbox, no files": PO_NO_FILESYSTEM,
    "sandbox, no files or network": PO_NO_FILESYSTEM | PO_NO_NETWORK,
}.pairIterator()) {
    Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | caller.value);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(caller.key !~ /without files/);
    if (caller.key =~ /one directory/) {
        sm.addFilesystemDeniedPath(ENV.TEST_REAL + "/sub");
    }
    sm.setNetworkDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(False);
    p.setSandboxManager(sm);
    p.parse(Tenant, "tenant");
    foreach hash<auto> c in (connections.pairIterator()) {
        foreach string method in (c.value.methods) {
            list<string> errors = map get_error(p, c.value, method, $1), ("$TEST_REAL", ENV.TEST_REAL);
            printf("%s|%s|%s|%s\n", caller.key, c.key, method, errors.join("|"));
        }
    }
}
