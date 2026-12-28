#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. — MIT License
# a child of WebSocketClientProcessEnd.qtest: the process ends while a client is released on the callback worker or
# in a task, or while the client still exists; the argument names the case

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires HttpServer
%requires HttpServerUtil
%requires WebSocketHandler
%requires WebSocketClient

%exec-class ProcessEnd

class EchoHandler inherits WebSocketHandler {
    constructor() : WebSocketHandler(new PermissiveAuthenticator()) {
    }

    WebSocketConnection getConnectionImpl(hash<auto> cx, hash<auto> hdr, string cid) {
        return new EchoConnection(self);
    }
}

class EchoConnection inherits WebSocketConnection {
    constructor(EchoHandler h) : WebSocketConnection(h) {
    }

    gotMessage(string msg) {
        send(msg);
    }
}

class ProcessEnd {
    constructor() {
        string kind = shift ARGV;
        AsyncIoController::setMaxCallbackWorkers(1);
        HttpServer server(<HttpServerOptionInfo>{});
        EchoHandler handler();
        server.setHandler("ws", "/", MimeTypeHtml, handler);
        server.setDefaultHandler("ws", handler);
        int port = server.addListener(<HttpListenerOptionInfo>{"service": 0, "node": "127.0.0.1"}).port;
        Queue got();
        hash<auto> box = {
            "c": new WebSocketClient(sub (*data msg) { if (msg) { got.push(msg); } },
                {"url": sprintf("ws://127.0.0.1:%d/", port)}),
        };
        box.c.connect();
        box.c.send("a");
        got.get(30s);
        Counter begun(1);
        code<nothing()> release = sub () {
            begun.dec();
            remove box.c;
        };
        switch (kind) {
            case "worker": AsyncIoController::addTimerDelay(1ms, release); begun.waitForZero(); break;
            case "task": AsyncIoController::submitTask(release); begun.waitForZero(); break;
            case "open": break;
            default: throw "ARG-ERROR", kind;
        }
        print("end\n");
    }
}
