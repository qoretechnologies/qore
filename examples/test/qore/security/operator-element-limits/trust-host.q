# Copyright (C) 2026 Qore Technologies, s.r.o.
# host of operator-element-limits.qtest (qore#10192)
%modern
%no-child-restrictions
%requires TrustedOps
# usage: trust-host.q <ast|ir|jit|tiered> <file with the code of the sandbox>
our string mode = shift ARGV;
our string body = File::readTextFile(shift ARGV);
our list<int> l = range(1, 251);
our SandboxManager sm();
sub out(string name, code c) {
    printf("%s: ", name);
    try {
        printf("%y\n", c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}
Program sub mk(*SandboxManager m) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.setExecMode({"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}{mode});
    if (m) {
        p.setSandboxManager(m);
    }
    p.parse(body, "own");
    return p;
}
our Program p = mk(sm);
# with the interrupt of the Program pending
auto sub pending(string f) {
    sm.requestInterrupt();
    on_exit sm.clearInterrupt();
    return call_object_method_args(p, "callFunctionArgs", (f, argv));
}
code report = sub (string s) { print(s + "; "); };
# the elements that an operator takes when the interrupt comes at element 150, or at element 270 of two runs in one call;
# with jit and tiered, the call before it compiles the function
foreach string f in ("t_count", "t_count_fold", "t_count_foldr", "t_count_select", "t_count_hash", "t_count_chain",
    "t_count_foreach", "t_count_foreach_none", "t_count_again", "t_count_fold_again",
    "t_count_nopos_iter", "t_count_nopos_fold", "t_count_nested") {
    p.callFunction(f, l[0..1], int sub (int i) { return i; });
    int n = 0;
    int at = f =~ /again/ ? 270 : 150;
    out(f, auto sub () {
        on_exit { printf("%d elements, ", n); sm.clearInterrupt(); }
        return p.callFunction(f, l, int sub (int i) { if (++n == at) { sm.requestInterrupt(); } return i; });
    });
}
# sort: the comparisons count
list<auto> short = (5, 3, 9, 1);
list<auto> long = map 250 - $1, xrange(0, 250);
out("sort of 4", auto sub () { return pending("t_sort", short); });
out("sort of 250", auto sub () { return pending("t_sort", long); });
out("sort of 4 with code", auto sub () { return pending("t_sort_code", short); });
out("sort of 250 with code", auto sub () { return pending("t_sort_code", long); });
printf("the list: %y\n", (long.size(), long[0], long.last()));
# on_exit of the sandboxed code itself
out("on_exit, 99", auto sub () { return pending("t_on_exit", l[0..98], report); });
out("on_exit, 250", auto sub () { return pending("t_on_exit", l, report); });
# code that runs in another Program than the one that compiled it: the Program that compiled it decides
{
    string total = "{ list<auto> r = map $1 + 1, l; return r.size() + (foldl $1 + $2, l); }";
    # a class of the host that the sandbox imported
    Program h = new Program(PO_NEW_STYLE);
    h.parse("%modern\npublic class HostShared { public int total(list<int> l) " + total + " }\n"
        "sub export_to(Program target) { target.importClass(\"HostShared\"); }", "host class");
    Program q(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    q.setExecMode(p.getExecMode());
    q.setSandboxManager(sm);
    h.callFunction("export_to", q);
    q.parse("%modern\nauto sub t_host_class(list<int> l) { return new HostShared().total(l); }", "own");
    # a class of the sandbox that a Program of the host imported
    Program u(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    u.setExecMode(p.getExecMode());
    p.callFunction("t_export", u);
    u.parse("%modern\nauto sub own_class(list<int> l) { return new OwnShared().total(l); }\n"
        "auto sub own_class_deferred(list<int> l) {\n"
        "    return defer_thread_cancel(auto sub () { return new OwnShared().total(l); });\n}", "host");
    sm.requestInterrupt();
    on_exit sm.clearInterrupt();
    out("class of the host in the sandbox", auto sub () { return q.callFunction("t_host_class", l); });
    out("class of the sandbox in the host", auto sub () { return u.callFunction("own_class", l); });
    out("class of the sandbox in the host, deferred", auto sub () { return u.callFunction("own_class_deferred", l); });
}
# a cancelled thread finishes its cleanup, with and without a sandbox
foreach *SandboxManager m in ((NOTHING, sm)) {
    Program q = mk(m);
    Counter waiting(1);
    Queue never();
    Queue done();
    int tid = background (sub () {
        try {
            q.callFunction("t_wait", l, report, waiting, never);
            done.push("not cancelled");
        } catch (hash<ExceptionInfo> ex) {
            done.push(ex.err);
        }
    })();
    waiting.waitForZero();
    printf("cancelled thread, %s: ", m ? "sandboxed" : "no sandbox");
    cancel_thread(tid);
    printf("%s\n", done.get());
}
# code of a manager that trusts its code does not stop between elements
{
    SandboxManager g();
    g.setUncontrolledApiPolicy(True);
    Program q = mk(g);
    g.requestInterrupt();
    out("trusted (governed) Program", auto sub () { return q.callFunction("t_defer", l).size(); });
}
# limits of time: long operators end; the cleanup of a trusted module finishes after the end of the time
{
    SandboxManager t();
    t.setCPUTimeLimit(100);
    Program q = mk(t);
    out("time limit, map select over a long range", auto sub () { return q.callFunction("t_range", 2000000000); });
    out("time limit, sums", auto sub () { return q.callFunction("t_sum", range(1, 1000000)); });
    out("time limit, cleanup of a trusted module", auto sub () { return q.callFunction("t_spin", l, report); });
    out("time limit, no-call map over a long range", auto sub () { return q.callFunction("t_nocall_range_map", 2000000000); });
    out("time limit, no-call fold over a long range", auto sub () { return q.callFunction("t_nocall_range_fold", 2000000000); });
}
# thread cancellation on loops over an iterator without a position, a nested loop, and a body with no calls:
# these rows pass through the cancellation checks of foreach, not through the fused element-limit checks (qore#10249)
foreach hash<auto> row in ((
    {"label": "thread cancel, iterator without a position", "fn": "t_cancel_nopos_iter"},
    {"label": "thread cancel, nested loop", "fn": "t_cancel_nested"},
    {"label": "thread cancel, body that never calls anything", "fn": "t_cancel_nocall"},
)) {
    Program q = mk(sm);
    Counter waiting(1);
    Queue done();
    int tid = background (sub () {
        try {
            q.callFunction(row.fn, waiting);
            done.push("not cancelled");
        } catch (hash<ExceptionInfo> ex) {
            done.push(ex.err);
        }
    })();
    waiting.waitForZero();
    cancel_thread(tid);
    printf("%s: %s\n", row.label, done.get());
}
# more than 255 fusible loops in one function: from the 256th on, the unfused CheckCancelEvery check runs as before
{
    string src = "%modern\nint sub over_255(list<auto> u) {\n    list<auto> s = (1,);\n    int r = 0;\n";
    for (int i = 0; i < 256; ++i) {
        src += "    r += (map $1 + 1, s).size();\n";
    }
    src += "    r += (map $1 + 1, u).size();\n    return r;\n}\n";
    Program q(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    q.setExecMode(p.getExecMode());
    q.setSandboxManager(sm);
    q.parse(src, "over255");
    list<auto> u99 = l[0..98];
    list<auto> u100 = l[0..99];
    sm.requestInterrupt();
    on_exit sm.clearInterrupt();
    out("over 255 loops, 99", auto sub () { return q.callFunction("over_255", u99); });
    out("over 255 loops, 100", auto sub () { return q.callFunction("over_255", u100); });
}
