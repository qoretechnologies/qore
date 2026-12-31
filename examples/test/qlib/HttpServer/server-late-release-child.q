#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child program of HttpServerLateRelease.qtest: ends with a running server that a module holds that is released after
# HttpServer and the modules that it uses

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%append-module-path "${SCRIPT_DIR}/../HttpServerAsyncIo"
# released after HttpServer: modules that do not depend on each other are released in the order of their names, so a
# store with a name before "HttpServer" would be released first, and this program would test nothing
%requires LateReleaseStore
%requires HttpServerUtil
%requires HttpServer
%requires HttpLateRequests
%requires LateReleaseServer

%exec-class ServerLateReleaseChild

#! a hang guard only
const HangGuard = 60s;

class LateReleaseHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return makeResponse(200, "ok");
    }
}

class ServerLateReleaseChild {
    constructor() {
        # a server that exists now is stopped before the modules are released, one that is started then is stopped later
        LateReleaseServer::set(ARGV[0] =~ /^stop/ ? ARGV[0] : NOTHING);
        if (ARGV[0] == "requests") {
            requests();
            return;
        }
        string state = shift ARGV;
        if (state =~ /^stop/) {
            print("end of the program\n");
            return;
        }
        HttpServer server(<HttpServerOptionInfo>{"logger": new LateReleaseLogger()});
        server.setDefaultHandler("late", new LateReleaseHandler());
        int port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        *Socket client;
        if (state == "connection") {
            client = new Socket();
            client.connect("127.0.0.1:" + port, HangGuard);
            client.send("GET / HTTP/1.1\r\nHost: test\r\n\r\n");
            hash<auto> hdr = client.readHTTPHeader(HangGuard);
            if (hdr.status_code != 200 || client.recv(hdr."content-length".toInt(), HangGuard) != "ok") {
                throw "TEST-ERROR", sprintf("unexpected response: %y", hdr);
            }
        }
        LateReleaseStore::set((server, client));
        print("end of the program\n");
    }

    #! Requests arrive after the threads of the program have ended: one runs and one waits for its thread when the
    #! server is stopped, which does not drain, so that both are left to the end of the handler pool
    private requests() {
        LateRequestHandler handler();
        HttpServer server(<HttpServerOptionInfo>{
            "logger": new LateReleaseLogger(\handler.serverMessage()),
            "max_handler_threads": 1,
        });
        server.setDefaultHandler("late", handler);
        int port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        LateRequestHandler::set(server, port, handler);
        LateReleaseStore::set(server);
        print("end of the program\n");
    }
}
