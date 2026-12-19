#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child of set-exception-chain.qtest for the exceptions of sandboxed code (qore#8755, qore#7139): runs the case
# given as its argument; the host rethrows an exception that it does not catch, whose report on stderr is marked
# ("[caller Program N] ") when an exception of its chain is one of the sandboxed code; prints "pgm=<id>" on stdout

%modern
%no-child-restrictions

#! the code of the sandboxed Program
const TenantCode = "
%modern
# tries to replace the chain of the exception being handled on the thread (by the host's catch block)
sub tenant_rewrite() {
    set_exception_chain({\"err\": \"TENANT\", \"desc\": \"tenant text\"});
}
# tries to remove the chain of the exception being handled on the thread
sub tenant_drop() {
    set_exception_chain();
}
# does nothing
sub tenant_noop() {
}
# raises an exception of the sandboxed code
sub tenant_throw() {
    throw \"TENANT\", \"tenant text\";
}
";

#! raises HOST -> HOST2, both exceptions of the host
sub host_chain() {
    on_exit throw "HOST2", "host 2";
    throw "HOST", "host";
}

sub main() {
    string mode = ARGV[0];
    Program p(PO_MODERN);
    SandboxManager sm();
    p.setSandboxManager(sm);
    p.parse(TenantCode, "tenant");
    printf("pgm=%d\n", p.getProgramId());
    stdout.sync();
    switch (mode) {
        # the sandboxed code cannot rewrite or remove the chain of the host's exception, as the code of its Program does
        # not handle it: the chain is unchanged, and the report is not marked
        case "tenant-rewrite":
        case "tenant-drop":
        # the sandboxed code does nothing: not marked
        case "tenant-noop":
            try {
                host_chain();
            } catch (hash<ExceptionInfo> ex) {
                try {
                    p.callFunction(mode.substr(0, 6) + "_" + mode.substr(7));
                    printf("tenant: no error\n");
                } catch (hash<ExceptionInfo> err) {
                    printf("tenant: %s\n", err.err);
                }
                stdout.sync();
                rethrow;
            }
            break;
        # the host rewrites a chain with an exception of the sandboxed code: the new chain is marked
        case "host-rewrite":
        # the host removes it: not marked
        case "host-drop":
            try {
                try {
                    on_exit p.callFunction("tenant_throw");
                    throw "HOST", "host";
                } catch (hash<ExceptionInfo> ex) {
                    if (mode == "host-rewrite") {
                        hash<ExceptionInfo> next = ex.next;
                        next.desc = "masked text";
                        set_exception_chain(next);
                    } else {
                        set_exception_chain();
                    }
                    rethrow;
                }
            } catch (hash<ExceptionInfo> ex) {
                # the host's own report of the chain
                printf("chain: %s%s\n", ex.err, ex.next ? sprintf(" -> %s: %s", ex.next.err, ex.next.desc) : "");
                stdout.sync();
                rethrow;
            }
            break;
        default:
            throw "BAD-MODE", mode;
    }
}

main();
