%modern
%requires HttpServerUtil
%requires HttpServer
%requires WebSocketHandler

# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9253: a tenant's WebSocket handler whose connection sends as soon as it
# is registered and echoes; events is pushed what the server lets it do
our Queue events();

class ProbeWsConnection inherits WebSocketConnection {
    constructor(WebSocketHandler h) : WebSocketConnection(h) {
    }

    registered() {
        events.push("registered");
        try {
            send("TENANT-SECRET-ws-registered");
            events.push("registered send: SENT");
        } catch (hash<ExceptionInfo> ex) {
            events.push("registered send: " + ex.err);
        }
    }

    gotMessage(string msg) {
        events.push("message");
        send("TENANT-SECRET-ws:" + msg);
    }
}

class ProbeWsHandler inherits WebSocketHandler {
    WebSocketConnection getConnectionImpl(hash<auto> cx, hash<auto> hdr, string cid) {
        events.push("connection");
        return new ProbeWsConnection(self);
    }
}

AbstractHttpRequestHandler sub tenant_ws_handler() {
    return new ProbeWsHandler();
}

*string sub tenant_ws_event(timeout t) {
    return events.get(t);
}

int sub tenant_ws_events() {
    return events.size();
}
