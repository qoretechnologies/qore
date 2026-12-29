#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# calls of functions that are defined in another Program, imported from it or inherited by a child Program, from each
# kind of code that makes calls, with the Program that defines them alive, and deleted at different times; and of a static
# method that a child Program inherits, with the Program that defines it alive

%modern
%no-child-restrictions

# every function returns 3: one with local variables and a parameter of any type, one that writes its parameter, one
# that takes only a scalar and does not depend on where it is called, and one whose parameter has no type restriction,
# so that parsing chooses the variant also for an argument whose type is not known
const Src = "
public int sub locals(auto v) { int x = 1; x += 2; return x; }
public auto sub writes(auto v) { v = 3; return v; }
public int sub scalar(int v) { int x = 1; x += 2; return x; }
public int sub untyped(any v) { int x = 1; x += 2; return x; }
public class S { public static int locals(auto v) { int x = 1; x += 2; return x; } }
sub export_to(Program p, string name) { p.importFunction(name); }
Program sub get_child() { return new Program(PO_MODERN); }
";

# the code that calls the function: loops over a reference made in the same function, loops over a list given to the
# function, whose elements can be of any type, a method, a closure, a function and top-level code
const Callers = "
auto sub loop() { auto o = 0; auto rv; foreach auto r in ((\\o,)) { rv = NAME(r); } return rv; }
auto sub loop_try() {
    auto o = 0;
    auto rv;
    foreach auto r in ((\\o,)) {
        try {
            rv = NAME(r);
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
    }
    return rv;
}
auto sub read_loop(auto l) { auto rv; foreach auto r in (l) { rv = NAME(r); } return rv; }
auto sub list_loop() { return read_loop((0,)); }
auto sub read_loop_try(auto l) {
    auto rv;
    foreach auto r in (l) {
        try {
            rv = NAME(r);
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
    }
    return rv;
}
auto sub list_loop_try() { return read_loop_try((0,)); }
class M { auto m() { return NAME(1); } }
auto sub method() { M m(); return m.m(); }
auto sub closure() { code c = auto sub () { return NAME(1); }; return c(); }
auto sub plain() { return NAME(1); }
our auto Result;
try { Result = NAME(1); } catch (hash<ExceptionInfo> ex) { Result = ex.err; }
auto sub top_level() { return Result; }
";

const CallerNames = ("loop", "loop_try", "list_loop", "list_loop_try", "method", "closure", "plain");

# the mode of the Programs made here
our enum<ExecMode> Mode = (new Program(PO_MODERN)).getExecMode();

# ast: the defining Program runs in ast mode, so that its functions are not lowered when it is parsed
Program sub get_source(bool ast) {
    Program p(PO_MODERN);
    if (ast) {
        p.setExecMode(EM_AST);
    }
    p.parse(Src, "source");
    return p;
}

# the Program that calls the function, with the mode of the Programs made here
Program sub get_caller(Program p, bool inherited, string name) {
    if (!inherited) {
        Program importing(PO_MODERN);
        p.callFunction("export_to", importing, name);
        return importing;
    }
    Program child = p.callFunction("get_child");
    child.setExecMode(Mode);
    return child;
}

string sub call(Program p, string name) {
    try {
        return p.callFunction(name).toString();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# alive: the defining Program is not deleted; called: it is deleted after the calls were made, which are made again;
# parsed: it is deleted after the calling code was parsed; deleted: it is deleted before the calling code is parsed
sub check(bool inherited, bool ast, string when, string name) {
    *Program p = get_source(ast);
    Program caller = get_caller(p, inherited, name);
    if (when == "deleted") {
        delete p;
    }
    caller.parse(replace(Callers, "NAME", name), "caller");
    list<string> l;
    if (when == "called") {
        caller.run();
        # often enough for the compilation of the code
        for (int i = 0; i < 3; ++i) {
            l = map $1 + " " + call(caller, $1), CallerNames;
        }
        l += "top_level " + call(caller, "top_level");
        printf("%s%s, before the deletion, %s: %s\n", inherited ? "inherited" : "imported", ast ? " (ast)" : "", name,
            l.join(", "));
    }
    if (when == "called" || when == "parsed") {
        delete p;
    }
    l = map $1 + " " + call(caller, $1), CallerNames;
    if (when != "called") {
        caller.run();
        l += "top_level " + call(caller, "top_level");
    }
    printf("%s%s, %s, %s: %s\n", inherited ? "inherited" : "imported", ast ? " (ast)" : "", when, name, l.join(", "));
}

# the compiled modes need the options of %modern, which the Programs do not get from this one
{
    Program p = get_source(True);
    printf("mode: %d %d %d\n", Mode, get_caller(p, False, "locals").getExecMode(),
        get_caller(p, True, "locals").getExecMode());
}
foreach bool inherited in ((False, True)) {
    foreach bool ast in ((False, True)) {
        foreach string when in (("alive", "called", "parsed", "deleted")) {
            foreach string name in (("locals", "writes", "scalar", "untyped")) {
                check(inherited, ast, when, name);
            }
            if (inherited && when == "alive") {
                check(inherited, ast, when, "S::locals");
            }
        }
    }
}
printf("end\n");
