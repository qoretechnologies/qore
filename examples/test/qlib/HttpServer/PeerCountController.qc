# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Counts the client's live connection in the same listener registration the test queries
class PeerCountController inherits HttpAsyncSocketIoController {
    constructor(*LoggerInterface logger, hash<auto> opts = {})
            : HttpAsyncSocketIoController(AsyncSocketIo::getGlobalAsyncIoController(), logger, opts) {
    }

    int countClient(HttpServer::HttpListenerInterface listener, Socket client,
            *HttpServer::HttpListenerInterface view) {
        # The controller must report the connection, including a WebSocket registered under the handler view.
        int reported = getListenerConnectionCount(listener);
        hash<string, bool> endpoints = TestConnectionCount::clientEndpointSet((client,));
        AutoReadLock al(m);
        int own = 0;
        foreach string key in (TestConnectionCount::matchingConnectionKeys(connections, endpoints)) {
            auto owner = connections{key}.listener;
            if (owner === listener || (view && owner === view)) {
                ++own;
            }
        }
        # Extra connections may belong to another test. A missing registration is always a failure.
        if (reported < own) {
            throw "TEST-LISTENER-ERROR", "controller reports fewer connections than the matched client";
        }
        return own;
    }
}
