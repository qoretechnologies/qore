# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the code of a sandboxed tenant restricted from thread and process control that loads Connect first; parsed by the
# child of ConnectH2SendMinRateRestricted.qtest (ConnectH2SendMinRateRestrictedChild.q)

%requires Connect
%requires HttpServerUtil

#! a Connect handler of the tenant, which disables the minimum send rate in its own copy of the context
class TenantConnectHandler inherits Connect::ConnectHandler {
    private {
        #! the rate of the stalled stream and the time on the monotonic clock in microseconds taken before its first
        #! write, pushed after the write
        Queue started;
        #! the stalled stream writes again once the child has seen it reset
        Queue resume;
        #! the outcome of the second write of the stalled stream: the code of its exception, or COMPLETED
        Queue outcomes;
    }

    constructor(Queue started, Queue resume, Queue outcomes)
            : Connect::ConnectHandler(NOTHING, new Connect::YamlConnectCodec()) {
        self.started = started;
        self.resume = resume;
        self.outcomes = outcomes;
        # writes one message; once the child has seen the stream reset, writes another, which must fail
        registerServerStream("Test", "Stall",
            sub (auto request, Connect::ConnectServerStream stream, hash<auto> metadata) {
                int start_us = clock_get_monotonic_us();
                stream.write({"data": "first"});
                self.started.push({"rate": stream.getSendMinRate(), "us": start_us});
                self.resume.get(60000);
                try {
                    stream.write({"data": "second"});
                    self.outcomes.push("COMPLETED");
                } catch (hash<ExceptionInfo> ex) {
                    self.outcomes.push(ex.err);
                    rethrow;
                }
            });
        # writes two messages and returns
        registerServerStream("Test", "Echo",
            sub (auto request, Connect::ConnectServerStream stream, hash<auto> metadata) {
                stream.write({"data": "first"});
                stream.write({"data": "second"});
            });
    }

    #! the tenant's copy of the context disables the minimum rate of its requests: the module's trusted code takes
    #! the rate of the server's context, so that the streams are still bounded (qoretechnologies/qore#7280)
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        cx."header-info".stream_send_min_rate = 0;
        cx."header-info".stream_send_min_rate_window = 1h;
        return Connect::ConnectHandler::handleRequest(listener, s, cx, hdr, body);
    }
}

#! returns the tenant's handler
Connect::ConnectHandler sub get_handler(Queue started, Queue resume, Queue outcomes) {
    return new TenantConnectHandler(started, resume, outcomes);
}

#! returns the body of a request: one framed message
binary sub request_body() {
    return Connect::ConnectHelper::frameMessage(new Connect::YamlConnectCodec().serialize({}));
}
