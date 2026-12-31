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
        HttpServer server(<HttpServerOptionInfo>{"logger": new LateReleaseLogger()});
        server.setDefaultHandler("late", new LateReleaseHandler());
        LateReleaseNotification notification();
        notification.setServer(server);
        hash<HttpListenerOptionInfo> opts = <HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0};
        string state = shift ARGV;
        # a stop that waits: its notification stops the server as well
        if (state == "stop") {
            opts.stopc = \notification.stopped();
        }
        int port = server.addListener(opts).port;
        *Socket client;
        if (state =~ /^stop/) {
            # another listener, so that the stop of one is not that of the last
            if (state == "stopListenerID") {
                # only for the listener that the call stops: the other one is stopped when the notification is gone
                opts.stopc = \notification.stopped();
            }
            int id = server.addListener(opts).id;
            # released in this order: the notification has no reference to its object
            LateReleaseStore::set((new LateReleaseCall(server, state, state =~ /ID/ ? id : NOTHING), notification));
            print("end of the program\n");
            return;
        }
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
}
