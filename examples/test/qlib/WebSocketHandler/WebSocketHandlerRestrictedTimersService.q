# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the code of a sandboxed service restricted from thread control that loads WebSocketHandler first; parsed by the
# child of WebSocketHandlerRestrictedTimers.qtest

%requires WebSocketHandler
%requires WebSocketHandlerTimerFixture
%requires WebSocketHandlerUndeclaredTimerFixture

#! a handler that closes an idle stream after a second
class TestHandler inherits WebSocketHandler {
    constructor() : WebSocketHandler(NOTHING, {"idle_timeout": 1}) {
    }
}

#! returns the result of the code, or the code of the exception that it raises
string sub result(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! returns the handler whose HTTP/2 WebSocket stream the child starts with the server's context of the stream, as
#! the HTTP server does: the trusted code of WebSocketHandler takes the server's values only from such a context
#! (qore#9161, qore#9519)
TestHandler sub get_handler() {
    return new TestHandler();
}

list<string> sub test() {
    return (
        "declared own timer fired: " + result(auto sub () {
            WebSocketHandlerTimerFixture::ModuleTimer t(0s);
            return t.waitFired(60s);
        }),
        "declared own timer canceled: " + result(auto sub () {
            WebSocketHandlerTimerFixture::ModuleTimer t(1h);
            return t.cancel();
        }),
        "declared caller closure: " + result(auto sub () {
            int id = WebSocketHandlerTimerFixture::arm_with(1h, sub () {});
            # a timer that was armed is not left pending
            WebSocketHandlerTimerFixture::cancel_timer(id);
            return id;
        }),
        "undeclared own timer: " + result(\WebSocketHandlerUndeclaredTimerFixture::own_timer()),
    );
}
