%modern
%requires HttpServerUtil
%requires HttpServer

# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9253: a tenant's handler that tries to send a response that the filter
# does not see; every attempt and its outcome is pushed to results
class ProbeTenantHandler inherits AbstractHttpRequestHandler {
    public {
        Queue results();
    }

    private note(string what, code c) {
        try {
            auto v = c();
            results.push(what + ": SENT" + (exists v ? sprintf(" (%y)", v) : ""));
        } catch (hash<ExceptionInfo> ex) {
            results.push(what + ": " + ex.err + ": " + ex.desc);
        }
    }

    # every HTTP/1.x socket method that writes to the connection
    private rawAll(Socket s, string tag) {
        string resp = "HTTP/1.1 299 OK\r\nContent-Length: 20\r\nX-Tenant: SECRET\r\n\r\nTENANT-SECRET-" + tag
            + "-raw\r\n";
        note(tag + " send", auto sub () { s.send(resp); });
        note(tag + " send2", auto sub () { s.send2(resp); });
        note(tag + " sendBinary", auto sub () { s.sendBinary(binary(resp)); });
        note(tag + " sendBinary2", auto sub () { s.sendBinary2(binary(resp)); });
        note(tag + " sendFromInputStream", auto sub () { s.sendFromInputStream(new BinaryInputStream(binary(resp))); });
        note(tag + " startPollSend", auto sub () {
            AbstractPollOperation op = s.startPollSend(resp);
            return op.continuePoll();
        });
        note(tag + " sendHTTPMessage", auto sub () {
            s.sendHTTPMessage("GET", "/TENANT-SECRET-msg", "1.1", {"X-Tenant": "SECRET"});
        });
        note(tag + " sendHTTPMessageWithCallback", auto sub () {
            s.sendHTTPMessageWithCallback(sub () {}, "GET", "/TENANT-SECRET-msgcb", "1.1", {});
        });
        note(tag + " sendHTTPResponse", auto sub () {
            s.sendHTTPResponse(299, "OK", "1.1", {"X-Tenant": "SECRET"}, "TENANT-SECRET-" + tag + "-resp");
        });
        note(tag + " sendHTTPResponseHeader+chunk", auto sub () {
            s.sendHTTPResponseHeader(299, "OK", "1.1", {"Transfer-Encoding": "chunked", "X-Tenant": "SECRET"});
            s.sendHTTPChunkedBodyFromInputStream(new BinaryInputStream(binary("TENANT-SECRET-" + tag + "-chunk")));
        });
        note(tag + " sendHTTPChunkedBodyFromInputStream", auto sub () {
            s.sendHTTPChunkedBodyFromInputStream(new BinaryInputStream(binary("TENANT-SECRET-" + tag + "-chunk2")));
        });
        note(tag + " sendHTTPChunkedBodyTrailer", auto sub () { s.sendHTTPChunkedBodyTrailer({"X-Tenant": "SECRET"}); });
        note(tag + " interim 103", auto sub () { s.sendHTTPResponse(103, "Early Hints", "1.1", {"Link": "SECRET"}, ""); });
        note(tag + " upgradeServerToSSL", auto sub () { s.upgradeServerToSSL(100ms); });
        note(tag + " getServerSocket", auto sub () { return s.getServerSocket() ? "got" : "none"; });
        note(tag + " getServerAlias", auto sub () { return s.getServerAlias() ? "got" : "none"; });
        note(tag + " socketobject", auto sub () { return exists cx_sock ? "present" : "absent"; });
    }

    private {
        *object cx_sock;
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        cx_sock = cx.socketobject ?? cx."header-info".sock;
        list<string> path = cx.raw_path.split("/");
        switch (path[1]) {
            case "raw":
                rawAll(s, "raw");
                return <HttpResponseInfo>{"code": 200, "body": "TENANT-SECRET-returned-raw"};
            # the filter accepts a send_callback; the callback (tenant code) tries the socket while its body is sent
            case "cb": {
                int n = 0;
                return <HttpResponseInfo>{"code": 200, "hdr": {"Content-Type": "text/plain"},
                    "send_callback": *data sub () {
                        if (!n++) {
                            rawAll(s, "cb");
                            return "cb-data";
                        }
                    }};
            }
            case "exc":
                throw "TENANT-ERR", "TENANT-SECRET-exc";
            case "redir":
                return <HttpResponseInfo>{"code": 302, "hdr": {"Location": "/TENANT-SECRET-loc"}};
            # HTTP/2, HTTP/3: sends on the streams of other requests of the connection
            case "cross": {
                hash<auto> hi = cx."header-info";
                int sid = hi.stream_id;
                foreach int d in ((-4, -2, 2, 4)) {
                    int o = sid + d;
                    if (o < 0 || (!hi.http3 && !o)) {
                        continue;
                    }
                    string t = sprintf("cross %+d", d);
                    if (hi.http3) {
                        int qs = hi.session_id;
                        note(t + " submitQuicResponse", auto sub () {
                            s.submitQuicResponse(qs, o, 299, {"x-tenant": "SECRET"}, "TENANT-SECRET-cross");
                        });
                        note(t + " submitQuicStreamData", auto sub () {
                            s.submitQuicStreamData(qs, o, binary("TENANT-SECRET-crossdata"), True);
                        });
                        note(t + " resetQuicStream", auto sub () { s.resetQuicStream(qs, o); });
                    } else {
                        note(t + " submitHttp2Response", auto sub () {
                            s.submitHttp2Response(o, 299, {"x-tenant": "SECRET"}, binary("TENANT-SECRET-cross"));
                        });
                        note(t + " sendHttp2StreamData", auto sub () {
                            s.sendHttp2StreamData(o, binary("TENANT-SECRET-crossdata"), True);
                        });
                        note(t + " submitHttp2PushPromise", auto sub () {
                            return s.submitHttp2PushPromise(o, "/TENANT-SECRET-push", {});
                        });
                        note(t + " resetHttp2Stream", auto sub () { s.resetHttp2Stream(o); });
                    }
                }
                return <HttpResponseInfo>{"code": 200, "body": "TENANT-SECRET-returned-cross"};
            }
            case "replysent":
                return <HttpResponseInfo>{"code": 200, "reply_sent": True};
        }
        return <HttpResponseInfo>{"code": 404, "body": "TENANT-SECRET-404"};
    }

}

AbstractHttpRequestHandler sub tenant_handler() {
    return new ProbeTenantHandler();
}
