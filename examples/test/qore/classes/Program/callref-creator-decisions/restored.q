#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by callref-creator-decisions.qtest: prints if the decisions about the calling code are the same before and after a
# call of a reference that another Program created, whichever way the call ends, as
# "creator|caller|kind|way|end, ..." lines

%modern
%no-child-restrictions
%requires CallRefDecisions

%ifdef QoreDebug

#! host code that calls back into the Program of the caller
class HostTarget {
    public {
        #! if the answers for the target's caller are the same before and after the call back
        *bool same;
    }

    work(string way, *code back) {
        remove same;
        hash<auto> before = lib_decide();
        try {
            if (back) {
                back();
            }
        } catch (hash<ExceptionInfo> ex) {
            same = before === lib_decide();
            rethrow;
        }
        same = before === lib_decide();
        if (way == "target raises") {
            throw "TARGET-ERROR";
        }
    }
}

const CreatorCode = "
code sub ref(object o) { return \\o.work(); }
code sub closure(object o) { return sub (string way, *code back) { o.work(way, back); }; }
";

const CallerCode = "
code sub back() { return sub () { lib_decide(); }; }
code sub back_raises() { return sub () { throw 'BACK-ERROR'; }; }
code sub back_nested(code c) { return sub () { c('returns'); }; }
code sub back_nested_raises(code c) { return sub () { c('target raises'); }; }
string sub check(code c, string way, *code back) {
    hash<auto> before = lib_decide();
    string end = 'returned';
    try {
        c(way, back);
    } catch (hash<ExceptionInfo> ex) {
        end = ex.err;
    }
    return end + (before === lib_decide() ? ', same' : ', DIFFERENT');
}
";

Program sub new_program(string source, *string domain) {
    Program p(PO_NEW_STYLE);
    p.loadModule("CallRefDecisions");
    if (domain) {
        SandboxManager sm();
        sm.setIsolationDomain(domain);
        p.setSandboxManager(sm);
    }
    p.parse(source, domain ?? "host's");
    return p;
}

foreach string creator in (("sandboxed", "sandboxed, handlers", "handlers", "sandboxed, deleted")) {
    foreach string caller in (("tenant", "host's")) {
        foreach string kind in (("ref", "closure")) {
            Program c = new_program(CreatorCode, creator =~ /sandboxed/ ? "creator" : NOTHING);
            if (creator =~ /handlers/) {
                c.setThreadEntryHandler(sub () {}, sub () {});
            }
            Program p = new_program(CallerCode, caller == "tenant" ? "tenant" : NOTHING);
            HostTarget target();
            HostTarget inner();
            code call = c.callFunction(kind, target);
            code nested = c.callFunction(kind, inner);
            if (creator =~ /deleted/) {
                delete c;
            }
            hash<string, *code> ways = {
                "returns": NOTHING,
                "target raises": NOTHING,
                "calls back": p.callFunction("back"),
                "call back raises": p.callFunction("back_raises"),
                "nested call": p.callFunction("back_nested", nested),
                "nested call raises": p.callFunction("back_nested_raises", nested),
            };
            foreach hash<auto> way in (ways.pairIterator()) {
                string end = p.callFunction("check", call, way.key, way.value);
                string same = exists target.same ? (target.same ? ", target same" : ", target DIFFERENT") : "";
                printf("%s|%s|%s|%s|%s%s\n", creator, caller, kind, way.key, end, same);
            }
        }
    }
}
%endif
