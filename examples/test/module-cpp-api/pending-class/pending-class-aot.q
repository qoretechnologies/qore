#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# compiled by pending-class-aot.qtest with qcc while the pending class of ::PendingProbe::Target is not bound (the
# pendingprobe module binds it only when PendingProbe::bind() is called) and run: it calls the builtins whose
# signatures use the types of the pending class before and after it binds it; also run by qore for the comparison

%modern
%requires pendingprobe

PendingProbe::Holder h();
PendingProbe::Target t();
list<string> out = ();
out += sprintf("bound %y", PendingProbe::isBound());
out += sprintf("unbound opt %y", h.takeOpt());
out += sprintf("unbound pick %s", h.pick());
try {
    h.take(t);
    out += "unbound take accepted";
} catch (hash<ExceptionInfo> ex) {
    # a RUNTIME-TYPE-ERROR if the variant was chosen when the code was compiled, a RUNTIME-OVERLOAD-ERROR if it is
    # matched at run time
    bool known = ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR";
    out += sprintf("unbound take %s", known && ex.desc =~ /class '::PendingProbe::Target' is not available yet/
        ? "not-available" : ex.err + ": " + ex.desc);
}
out += sprintf("bind %d", PendingProbe::bind());
out += sprintf("take %s", h.take(t));
out += sprintf("opt %y", h.takeOpt(t));
out += sprintf("echo %y", h.echo(t) == t);
out += sprintf("list %d", h.takeList((t, NOTHING)));
out += sprintf("union %s", h.takeUnion(t));
out += sprintf("pick %s %s", h.pick(t), h.pick(1));
PendingProbe::Target r = h.echo(t);
out += sprintf("assign %y", r == t);
h.tgt = t;
out += sprintf("member %y", h.tgt == t);
out += sprintf("static %s", PendingProbe::Holder::stake(t));
print(out.join("\n") + "\n");
