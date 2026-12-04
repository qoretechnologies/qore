#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by sandbox-isolation-domain.qtest in a child process (qore#8451): host code calls a method of another tenant's
# class by name with an argument that runs code, outside a build and then in a build that tenant A calls; prints one
# line per call ("ok <size>" or the exception code) and then the number of times that the argument was evaluated

%modern
%no-child-restrictions

our int evaluated = 0;

#! host code: a plain function, which runs in a static call context (the inline cache test of native code)
list<string> sub dot_arg_call(object o) {
    return o.make(++evaluated);
}

#! trusted code that a build runs: calls the code that the caller gives it
auto sub build_call_args(code c, softlist<auto> args) {
    return call_function_args(c, args);
}

const TenantSource = "%modern
class Maker {
    list<string> make(int n) {
        list<string> l = ();
        for (int i = 0; i < n; ++i) {
            l += sprintf(\"entry %d\", i);
        }
        return l;
    }
}
object sub mk_object() {
    return new Maker();
}
auto sub call(code c, *softlist<auto> args) {
    return call_function_args(c, args);
}
";

Program sub tenant(string domain, string name) {
    SandboxManager m();
    m.setUncontrolledApiPolicy(True);
    m.setIsolationDomain(domain);
    Program p(PO_MODERN);
    p.setSandboxManager(m);
    p.parse(TenantSource, name);
    return p;
}

code build_call_args = SandboxManager::createTrustedBuildCall(\build_call_args());
Program a = tenant("a", "tenant-a");
Program b = tenant("b", "tenant-b");
object b_obj = b.callFunction("mk_object");

for (int i = 0; i < 3; ++i) {
    printf("host ok %d\n", dot_arg_call(b_obj).size());
}
for (int i = 0; i < 3; ++i) {
    try {
        a.callFunction("call", build_call_args, (\dot_arg_call(), (b_obj,)));
        printf("build ok\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("build %s\n", ex.err);
    }
}
printf("evaluated %d\n", evaluated);
