#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# a module's declared domains never widen its caller's sandbox (qorus#867); a library module has its own options
# whatever loads it (qore#6874): DomThreadNet declares NETWORK and THREAD_CONTROL, DomThreadPlain declares nothing

# Copyright 2026 Qore Technologies, s.r.o.

%new-style
%require-types
%strict-args

string path = ARGV[0];
# a listener for the connections of the module's thread
Socket listener();
listener.bind("127.0.0.1:0");
listener.listen();
int port = listener.getSocketInfo().port;
Counter accepting(1);
background sub () {
    on_exit accepting.dec();
    # closing the listener at the end ends the loop
    try {
        while (True) {
            listener.accept().close();
        }
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "SOCKET-CLOSED") {
            rethrow;
        }
    }
}();
on_exit {
    listener.close();
    accepting.waitForZero();
}

# a caller that may not use the network, the filesystem nor control threads
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_NO_THREAD_CONTROL | PO_NO_NETWORK
        | PO_NO_FILESYSTEM);
    p.loadModule("DomThreadNet");
    p.parse("hash<auto> sub probe(int port, string path) { return DomThreadNet::probe(port, path); }", "restricted");
    hash<auto> h = p.callFunction("probe", port, path);
    # the module's code has its own options (qore#6874): its thread uses the network and the filesystem
    printf("restricted: net %s, fs %s\n", h.net, h.fs);
}

# a module that declares nothing is library code with its own options too: the caller loads it (qore#6874)
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_NO_THREAD_CONTROL);
    try {
        p.loadModule("DomThreadPlain");
        printf("plain: loaded\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("plain: %s\n", ex.err);
    }
}

# a sandboxed caller whose sandbox denies the network: the declaration does not widen the sandbox
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_NO_THREAD_CONTROL);
    p.loadModule("DomThreadNet");
    p.parse("hash<auto> sub probe(int port, string path) { return DomThreadNet::probe(port, path); }", "sandboxed");
    SandboxManager sm();
    sm.setNetworkDefaultPolicy(False);
    p.setSandboxManager(sm);
    hash<auto> h = p.callFunction("probe", port, path);
    printf("sandboxed: net %s\n", h.net);
}
