#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child process of ConnectH2SendMinRateRestricted.qtest: parses the code of the tenant (the file in ARGV[0]) in a
# sandboxed Program restricted from thread and process control, which loads Connect first, serves the tenant's handler
# with an HTTP/2 listener with a minimum send rate, and prints the outcome of each check; this process does not load
# Connect itself

%new-style
%strict-args
%require-types

%requires HttpServer
%requires Logger
%requires ../../RawHttp2TestClient.qm
%requires ../../TestCertificates.qm

#! the minimum rate of the listener: high, so that the credit of the connection is one window
const ListenerRate = 1024000;

#! the window of the minimum rate of the listener
const Window = 1s;

#! the window in milliseconds
const WindowMs = 1000;

#! the time that the raw client waits for each frame, far longer than the window
const ClientTimeout = 20s;

#! a raw HTTP/2 client that sends Connect requests
class ConnectRawClient inherits RawHttp2TestClient::RawHttp2Client {
    #! Connects with TLS and a stream window of \a window
    constructor(int port, int window) : RawHttp2TestClient::RawHttp2Client(port, True, window) {
    }

    #! Sends a POST request with the given body; returns its stream ID
    /** The header block uses the static table and literals without Huffman coding: @c :method @c POST (static index
        3), @c :scheme @c https, @c :path, @c :authority @c localhost and @c content-type
    */
    int postConnect(string path, binary body) {
        int stream_id = next_stream_id;
        next_stream_id += 2;
        binary block = <8387> + <04> + RawHttp2Client::literalLength(path) + binary(path)
            + <01> + RawHttp2Client::literalLength("localhost") + binary("localhost")
            + RawHttp2Client::literalHeader("content-type", "application/connect+yaml");
        sock.send(RawHttp2Client::frame(RawHttp2TestClient::FrameHeaders, RawHttp2TestClient::FlagEndHeaders,
                stream_id, block)
            + RawHttp2Client::frame(RawHttp2TestClient::FrameData, RawHttp2TestClient::FlagEndStream, stream_id, body),
            io_timeout);
        return stream_id;
    }
}

#! prints the outcome of each check
sub main() {
    Queue started();
    Queue resume();
    Queue outcomes();
    # the tenant: a sandboxed Program restricted as a Qorus interface is, which loads Connect first
    Program p(PO_NEW_STYLE | PO_NO_THREAD_CONTROL | PO_NO_PROCESS_CONTROL);
    p.setSandboxManager(new SandboxManager());
    p.parse(ReadOnlyFile::readTextFile(ARGV[0]), "tenant");

    HttpServer server(<HttpServerOptionInfo>{"logger": new Logger("server", LoggerLevel::getLevelError())});
    on_exit server.stop();
    server.setDefaultHandler("connect", p.callFunction("get_handler", started, resume, outcomes));
    server.waitForAsyncIo();
    int port = server.addListener(<HttpListenerOptionInfo>{
        "node": "127.0.0.1",
        "service": 0,
        "cert": new SSLCertificate(TestCertificates::CertPem),
        "key": new SSLPrivateKey(TestCertificates::KeyPem),
        "stream_send_min_rate": ListenerRate,
        "stream_send_min_rate_window": Window,
    }).port;
    server.waitForAsyncIo();
    binary body = p.callFunction("request_body");

    # a client that takes the data of the streams gets the whole response
    {
        ConnectRawClient c(port, RawHttp2TestClient::MaxWindow);
        on_exit c.close();
        int stream_id = c.postConnect("/Test/Echo", body);
        hash<RawHttp2TestClient::RawHttp2StreamResult> r = c.readStream(stream_id, ClientTimeout);
        printf("keep-up client: ended: %y reset: %y data: %y\n", r.ended, exists r.reset_code, r.data_bytes > 0);
    }

    # a client that grants the connection's default window but no window to the stream
    {
        ConnectRawClient c(port, 0);
        c.credit_data = False;
        on_exit c.close();
        int stream_id = c.postConnect("/Test/Stall", body);
        # the handler is released whatever the outcome, so that the server stops at once
        bool resumed;
        on_exit if (!resumed) {
            resume.push(True);
        }
        # the rate of the stream, and the time on the monotonic clock when the handler had handed its first message
        # to the stream
        hash<auto> start = started.get(30000);
        hash<RawHttp2TestClient::RawHttp2StreamResult> r = c.readStream(stream_id, ClientTimeout);
        int elapsed_ms = (clock_get_monotonic_us() - start.us) / 1000;
        # the rate of the stream is the listener's, not the rate of the tenant's copy of the context
        printf("stream rate: %y\n", start.rate);
        printf("stalled client: reset: %y data: %d\n", r.reset_code, r.data_bytes);
        printf("dropped within the bound: %y\n", elapsed_ms >= WindowMs
            && elapsed_ms < ClientTimeout.durationMilliseconds());
        resumed = True;
        resume.push(True);
        printf("second write: %s\n", outcomes.get(30000));
    }
}

try {
    main();
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s: %s\n", get_ex_pos(ex), ex.err, ex.desc);
}
