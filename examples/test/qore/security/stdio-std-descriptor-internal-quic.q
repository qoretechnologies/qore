#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A child process of stdio-std-descriptor-internal.qtest (qore#8533, qore#8540): the parent starts this process with
# its standard descriptors on /dev/null.  A sandbox is activated (unless the second argument is "no-sandbox"), an
# HTTP/3 client connects to a local HTTP/3 server
# and makes a request, native code (the cppapiuser test module) closes standard descriptor 1, and the client migrates
# its connection to a new UDP socket, which the async I/O thread of the connection creates.  The descriptor of the
# client's socket after the migration, and what descriptor 1 is afterwards, are written to the results file as
# "<key> <value>" lines.  Arguments: the results file, and optionally "no-sandbox".

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires HttpServer
%requires HttpClientIo
%requires AsyncSocketIo
%requires ../../TestCertificates.qm
# the cppapiuser test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

#! answers every request
class EchoHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return makeResponse(200, "OK", {"Content-Type": "text/plain"});
    }
}

string out_path = ARGV[0];
list<string> lines;

#! returns "null" if descriptor 1 is open on the null device, "closed" if it is closed, otherwise "other"
string sub stdout_is() {
    if (cpp_api_fd_flags(1) < 0) {
        return "closed";
    }
    hash<StatInfo> null_info = hstat("/dev/null");
    *hash<auto> h = cpp_api_fd_stat(1);
    return (h && h.dev == null_info.dev && h.inode == null_info.inode) ? "null" : "other";
}

try {
    # a sandbox is activated in the process, unless the migration is checked without one: the socket of a migration
    # is the library's own, which never takes a standard descriptor number in either case (qore#8540)
    if (ARGV[1] != "no-sandbox") {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setNetworkBindDefaultPolicy(True);
        Program p(PO_NO_CHILD_PO_RESTRICTIONS);
        p.setSandboxManager(sm);
    }

    HttpServer server(<HttpServerOptionInfo>{});
    on_exit server.stopNoWait();
    server.setHandler("echo", "/echo", NOTHING, new EchoHandler());
    server.waitForAsyncIo();
    hash<auto> h3info = server.addQuicListener(<HttpListenerOptionInfo>{
        "cert": new SSLCertificate(TestCertificates::CertPem),
        "key": new SSLPrivateKey(TestCertificates::KeyPem),
    });

    AsyncSocketIo::AsyncSocketIoController ctl(True);
    ctl.start();
    on_exit ctl.stop();
    Http3ClientConnection conn({"host": "127.0.0.1", "port": h3info.port, "protocol": "https"}, 15s, NOTHING,
        HttpClientIo::DefaultMaxStreamsPerConnection, NOTHING, True);
    on_exit {
        try {
            conn.close();
        } catch () {
        }
    }
    conn.setControllerRef(ctl);
    ctl.submit(<SocketPollOperationInfo>{
        "sock": conn.getSocket(),
        "spop": conn.getPollOperation(),
        "owner": "stdio-std-descriptor-internal-quic",
        "to": -1s,
    });
    if (!conn.waitForReady(30s)) {
        throw "QUIC-CASE-ERROR", "the connection did not become ready";
    }
    # a response: the client has the server's packets after the handshake, so the connection can migrate
    hash<auto> req = conn.submitRequest("GET", "/echo");
    hash<auto> resp = cast<Future>(req.future).get(30s);
    lines += sprintf("status %d", resp.status_code);

    # native code closes descriptor 1, which the parent opened on /dev/null
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
    # the moves of descriptors off descriptor 1 from now on (debug builds)
    *int moves_at_close = Option::HAVE_LIBRARY_DEBUGGING
        ? call_function("dbg_std_descriptor_move_counts")[1]
        : NOTHING;
    lines += sprintf("migration %s", conn.migrate(30s) ? "done" : "not-done");
    lines += sprintf("fds %d", cpp_api_socket_descriptor(conn.getSocket()));
    lines += sprintf("stdout %s", stdout_is());
    if (Option::HAVE_LIBRARY_DEBUGGING && exists moves_at_close) {
        lines += sprintf("moves %d", call_function("dbg_std_descriptor_move_counts")[1] - moves_at_close);
    }
} catch (hash<ExceptionInfo> ex) {
    lines += sprintf("error %s:%s", ex.err, ex.desc);
}

# the results file is opened last: it would take a free standard descriptor
File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(join("\n", lines) + "\n");
