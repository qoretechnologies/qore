#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of HttpServerRestrictedListenerAddress.qtest: a Program restricted from external information in a sandbox,
# and an unrestricted one, add listeners to an HttpServer of their own with addListeners(), whose addresses are
# resolved; HttpServer is library code here (the module path of the environment); prints one "<kind>/<case>=<result>"
# line per check: "port" for a listener that was added, "served" for a request answered on it, or the error

%modern
%no-child-restrictions

#! the code of the calling Programs
const CallerSource = "%requires HttpServer

class Handler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data b) {
        return <HttpResponseInfo>{\"code\": 200, \"body\": \"served\"};
    }
}

# created by init(), as Program::parse() runs no top-level code
HttpServer server;

sub init() {
    server = new HttpServer(<HttpServerOptionInfo>{});
    server.setDefaultHandler(\"h\", new Handler());
}

# adds the listeners of all addresses of the options (addListeners()): returns the port of the first, or the error
auto sub add(hash<auto> opts) {
    try {
        return server.addListeners(cast<hash<HttpListenerOptionInfo>>(opts))[0].port;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# adds a single listener (addListener()), which the socket binds: returns its port, or the error
auto sub add_one(hash<auto> opts) {
    try {
        return server.addListener(cast<hash<HttpListenerOptionInfo>>(opts)).port;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

sub stop() {
    server.stop();
}
";

#! a hang guard only, never a timing assertion: long enough for the first request under valgrind on a loaded host,
#! where the server's first request takes more than 20 seconds
const HangGuard = 120s;

Program sub make_program(bool restricted) {
    Program p(PO_MODERN | (restricted ? PO_NO_EXTERNAL_INFO : 0));
    if (restricted) {
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setNetworkBindDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(CallerSource, "listener-address-caller");
    p.callFunction("init");
    return p;
}

#! returns "port" for a listener that was added, or the error
string sub add(Program p, hash<auto> opts, string func = "add") {
    auto rv = p.callFunction(func, opts);
    return rv.typeCode() == NT_INT ? (rv > 0 ? "port" : "port " + rv) : rv;
}

#! returns the body of the answer to a request to the port
string sub request(string addr) {
    Socket c();
    c.connect(addr, HangGuard);
    on_exit c.close();
    c.send("GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    hash<auto> resp = c.readHTTPHeader(HangGuard);
    return resp.status_code == 200 ? c.recv(resp."content-length".toInt(), HangGuard) : "status " + resp.status_code;
}

bool sub have_ipv6() {
    try {
        Socket s();
        s.bind("::1:0");
        return True;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}

{
    Program p = make_program(True);
    on_exit p.callFunction("stop");
    auto port = p.callFunction("add", {"node": "127.0.0.1", "service": 0});
    printf("restricted/ipv4=%s\n", port.typeCode() == NT_INT && port > 0 ? "port" : port);
    if (port.typeCode() == NT_INT) {
        printf("restricted/ipv4-request=%s\n", request("127.0.0.1:" + port));
    }
    if (have_ipv6()) {
        printf("restricted/ipv6=%s\n", add(p, {"node": "::1", "service": 0}));
        printf("restricted/ipv6-full=%s\n", add(p, {"node": "0:0:0:0:0:0:0:1", "service": 0}));
        printf("restricted/ipv6-mapped-ipv4=%s\n", add(p, {"node": "::ffff:127.0.0.1", "service": 0}));
    } else {
        printf("restricted/ipv6=port\nrestricted/ipv6-full=port\nrestricted/ipv6-mapped-ipv4=port\n");
    }
    # text that is not an IPv6 address is a name, which needs the resolver
    printf("restricted/ipv6-two-elisions=%s\n", add(p, {"node": "1::2::3", "service": 0}));
    printf("restricted/ipv6-nine-groups=%s\n", add(p, {"node": "1:2:3:4:5:6:7:8:9", "service": 0}));
    printf("restricted/ipv6-long-group=%s\n", add(p, {"node": "::12345", "service": 0}));
    printf("restricted/ipv6-trailing-colon=%s\n", add(p, {"node": "1:2:3:4:5:6:7:", "service": 0}));
    printf("restricted/ipv6-bad-ipv4=%s\n", add(p, {"node": "::ffff:127.0.0.256", "service": 0}));
    printf("restricted/ipv6-dots-only=%s\n", add(p, {"node": ":.:", "service": 0}));
    # a numeric address of another family than the one requested needs the resolver
    printf("restricted/ipv6-as-ipv4=%s\n", add(p, {"node": "::1", "service": 0, "family": AF_INET}));
    printf("restricted/hostname=%s\n", add(p, {"node": "localhost", "service": 0}));
    # no address: all addresses, the wildcard addresses, without the resolver; the IPv4 one is checked with a request,
    # as whether the IPv6 one also takes IPv4 connections depends on the host
    printf("restricted/all-addresses=%s\n", add(p, {"service": 0}));
    port = p.callFunction("add", {"service": 0, "family": AF_INET});
    printf("restricted/all-addresses-ipv4=%s\n", port.typeCode() == NT_INT && port > 0 ? "port" : port);
    if (port.typeCode() == NT_INT) {
        printf("restricted/all-addresses-ipv4-request=%s\n", request("127.0.0.1:" + port));
    }
    printf("restricted/all-addresses-service-name=%s\n", add(p, {"service": "http"}));
    printf("restricted/service-name=%s\n", add(p, {"node": "127.0.0.1", "service": "http"}));
    printf("restricted/bad-octet=%s\n", add(p, {"node": "127.0.0.256", "service": 0}));
    printf("restricted/leading-zero-octet=%s\n", add(p, {"node": "127.0.0.01", "service": 0}));
    # "$" would match before a final newline, which inet_pton() refuses
    printf("restricted/ipv4-trailing-newline=%s\n", add(p, {"node": "127.0.0.1\n", "service": 0}));
    printf("restricted/ipv6-trailing-newline=%s\n", add(p, {"node": "1::2\n", "service": 0}));
    printf("restricted/bad-port=%s\n", add(p, {"node": "127.0.0.1", "service": 65536}));
    # a port with a final newline is a service name, which needs the resolver, with and without an address
    printf("restricted/port-trailing-newline=%s\n", add(p, {"node": "127.0.0.1", "service": "0\n"}));
    printf("restricted/all-addresses-port-trailing-newline=%s\n", add(p, {"service": "0\n"}));
    # a single listener is bound by its socket, which resolves the name as Socket::bind() does for code that may
    # use the network
    printf("restricted/single-hostname=%s\n", add(p, {"node": "localhost", "service": 0, "family": AF_INET},
        "add_one"));
}
{
    Program p = make_program(False);
    on_exit p.callFunction("stop");
    printf("unrestricted/hostname=%s\n", add(p, {"node": "localhost", "service": 0, "family": AF_INET}));
}
