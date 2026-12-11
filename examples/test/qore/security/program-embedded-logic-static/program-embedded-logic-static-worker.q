#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of program-embedded-logic-static.qtest (qore#9125): a static method of a class that inherits the
# functional domain of a builtin class, called through a call reference, call_static_method(),
# call_static_method_args() or the reflection API, which resolve the method at run time, or through the C++ API with
# a variant that the caller fixes (QoreObject::evalStaticMethodVariant(), called by the "restrictedbuiltinprobe" test
# module), is refused to code restricted from the domain, as the parse-time check refuses a typed call; takes the
# execution mode of the Programs that it creates as its argument and prints one "<caller>.<case>=ok" line per check,
# or "<caller>.<case>=<the difference>"; needs the directory of the test module and the qlib directory in
# QORE_MODULE_DIR, so that the modules are library modules, and the build's module directory of restrictedbuiltinprobe
# (run_tests.sh puts it there)

%modern
%no-child-restrictions
%allow-debugger
%requires DebugProgramControl
%requires PelProbeStatic

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the calling Programs: each route calls the static method on the given Program (for
#! DebugProgramControl::setTimeZone()) or without arguments, and returns its value or the error and the domains that
#! the error names
const CallerSource = "
%requires reflection
%requires DebugProgramControl
%requires PelProbeStatic
%requires restrictedbuiltinprobe

auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        list<string> doms = select (\"DEBUGGER\", \"EMBEDDED_LOGIC\", \"THREAD_CLASS\"),
            regex(ex.desc, \"\\\\b\" + $1 + \"\\\\b\");
        return ex.err + \":\" + doms.join(\",\");
    }
}

auto sub call(string route, string cls, string method, list<auto> args) {
    switch (route) {
        case \"ref\": return run(auto sub () {
            code c = get_call_reference(cls + \"::\" + method);
            return call_function_args(c, args);
        });
        case \"csm\": return run(auto sub () {
            return args ? call_static_method(cls, method, args[0], args[1]) : call_static_method(cls, method);
        });
        case \"csma\": return run(auto sub () { return call_static_method_args(cls, method, args); });
        case \"reflection\": return run(auto sub () { return (new StaticMethod(cls, method)).callArgs(args); });
    }
    throw \"UNKNOWN-ROUTE\", route;
}

# the static method of the class of each object through the C++ API, with the first variant fixed by the caller,
# without and with a class context
hash<auto> sub capi(object locked, object plain) {
    return {
        \"locked\": run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(locked, \"value\", True, False); }),
        \"locked-ctx\": run(auto sub () {
            return RestrictedBuiltinProbe::objStaticCall(locked, \"value\", True, True);
        }),
        \"plain\": run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(plain, \"value\", True, False); }),
        \"plain-ctx\": run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(plain, \"value\", True, True); }),
    };
}

hash<auto> sub t(string route, Program given) {
    return {
        \"dpc\": call(route, \"DebugProgramControl::DebugProgramControl\", \"setTimeZone\", (given, \"Asia/Tokyo\")),
        \"locked\": call(route, \"PelProbeStatic::Locked\", \"value\", ()),
        \"plain\": call(route, \"PelProbeStatic::Plain\", \"value\", ()),
    };
}
";

const Routes = ("ref", "csm", "csma", "reflection");

#! the callers: their options, whether a sandbox governs them, and the results of the routes: the value of the call
#! of DebugProgramControl::setTimeZone() ("dpc"), whether it changed the time zone of the given Program ("zone"), and
#! the values of the calls of PelProbeStatic::Locked::value() ("locked") and of PelProbeStatic::Plain::value()
#! ("plain"), which has no domain
const Callers = {
    "restricted": {
        "po": PO_NO_EMBEDDED_LOGIC | PO_ALLOW_DEBUGGER,
        "dpc": "INVALID-FUNCTION-ACCESS:EMBEDDED_LOGIC",
        "zone": "unchanged",
        "locked": 1,
    },
    "restricted-sandboxed": {
        "po": PO_NO_EMBEDDED_LOGIC | PO_ALLOW_DEBUGGER,
        "sandbox": True,
        "dpc": "INVALID-FUNCTION-ACCESS:EMBEDDED_LOGIC",
        "zone": "unchanged",
        "locked": 1,
    },
    "no-debugger": {
        "po": 0,
        "dpc": "INVALID-FUNCTION-ACCESS:DEBUGGER",
        "zone": "unchanged",
        "locked": 1,
    },
    "debugger": {
        "po": PO_ALLOW_DEBUGGER,
        "dpc": NOTHING,
        "zone": "changed",
        "locked": 1,
    },
    "no-thread-classes": {
        "po": PO_NO_THREAD_CLASSES | PO_ALLOW_DEBUGGER,
        "dpc": NOTHING,
        "zone": "changed",
        "locked": "INVALID-FUNCTION-ACCESS:THREAD_CLASS",
    },
};

sub check(string name, auto expected, auto actual) {
    printf("%s=%s\n", name, expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

foreach hash<auto> i in (Callers.pairIterator()) {
    Program c(PO_MODERN | i.value.po);
    c.setExecMode(mode);
    if (i.value.sandbox) {
        c.setSandboxManager(new SandboxManager());
    }
    c.parse(CallerSource, i.key);
    foreach string route in (Routes) {
        Program given(PO_MODERN);
        given.parse("int sub f() { return 1; }", "given");
        string zone = given.getTimeZone().region();
        hash<auto> r = c.callFunction("t", route, given);
        string name = i.key + "." + route;
        check(name + ".dpc", i.value.dpc, r.dpc);
        check(name + ".zone", i.value.zone, given.getTimeZone().region() == zone ? "unchanged" : "changed");
        check(name + ".locked", i.value.locked, r.locked);
        check(name + ".plain", 2, r.plain);
    }
    # the objects are created here, as the restricted callers cannot create an object of Locked
    hash<auto> r = c.callFunction("capi", new PelProbeStatic::Locked(), new PelProbeStatic::Plain());
    check(i.key + ".capi.locked", i.value.locked, r.locked);
    check(i.key + ".capi.locked-ctx", i.value.locked, r."locked-ctx");
    check(i.key + ".capi.plain", 2, r.plain);
    check(i.key + ".capi.plain-ctx", 2, r."plain-ctx");
}
