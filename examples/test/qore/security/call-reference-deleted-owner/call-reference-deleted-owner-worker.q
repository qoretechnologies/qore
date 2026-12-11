#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of call-reference-deleted-owner.qtest (qore#8098): a call through a call reference to a method of an
# object is decided as a direct call of the method through the object is: refused once the Program that owns the
# object's class has been deleted, whether the reference was created before or after that; takes the execution mode
# of the Programs that it creates as its argument and prints one "<case>=ok" line per check, or
# "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%requires restrictedbuiltinprobe

const Refused = "INVALID-FUNCTION-ACCESS";
const ProgramError = "PROGRAM-ERROR";

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the Programs that own the classes: a builtin class that the Program adds to its namespace at run time
#! (as the classes of language bridge modules are) and a user class
const OwnerSource = "
sub add_owned() { RestrictedBuiltinProbe::addOwnedClass(\"Owned\"); }
object sub mk_owned_system() { return RestrictedBuiltinProbe::makeOwned(\"Owned\"); }
code sub owner_ref(object o) { return \\o.fsTouch(); }
code sub owner_static_ref(object o) { return \\o.staticFsTouch(); }
code sub owner_runtime_static_ref(string m) { return get_call_reference(\"RestrictedBuiltinProbe::Owned::\" + m); }
class UserC {
    bool fs() [dom=FILESYSTEM] { return True; }
    bool plain() { return True; }
    static bool staticFs() [dom=FILESYSTEM] { return True; }
}
object sub mk_user() { return new UserC(); }
";

#! the methods and static methods of the builtin class, in the UNCONTROLLED_API, FILESYSTEM and default domains
const Methods = ("touch", "fsTouch", "plainTouch", "staticTouch", "staticFsTouch", "staticPlainTouch");

#! creates a call reference to each method of the builtin class with the \ operator in this code
hash<string, code> MakeRef = {
    "touch": code sub (object o) { return \o.touch(); },
    "fsTouch": code sub (object o) { return \o.fsTouch(); },
    "plainTouch": code sub (object o) { return \o.plainTouch(); },
    "staticTouch": code sub (object o) { return \o.staticTouch(); },
    "staticFsTouch": code sub (object o) { return \o.staticFsTouch(); },
    "staticPlainTouch": code sub (object o) { return \o.staticPlainTouch(); },
};

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the code that it is given and returns its result or the error of the exception that it raises
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! calls the call reference in each way that this code can call it: the result if all agree, otherwise a description
auto sub call_all(code r) {
    auto direct = run(r);
    auto args = run(auto sub () { return call_function_args(r, ()); });
    auto fn = run(auto sub () { return call_function(r); });
    auto mapped = run(auto sub () { return (map r(), (1,))[0]; });
    if (direct === args && direct === fn && direct === mapped) {
        return direct;
    }
    return sprintf("direct: %y call_function_args: %y call_function: %y map: %y", direct, args, fn, mapped);
}

Program sub program(int po, string label) {
    Program p(PO_MODERN | po);
    p.setExecMode(mode);
    p.parse(OwnerSource, label);
    p.callFunction("add_owned");
    return p;
}

#! the result of a call of a method of the builtin class while its owner exists
auto sub live_result(string m, bool restricted) {
    return (restricted && (m == "fsTouch" || m == "staticFsTouch")) ? Refused : True;
}

# a Program restricted from the filesystem domain and one without restrictions own the classes
foreach hash<auto> i in ({"name": "restricted", "po": PO_NO_FILESYSTEM}, {"name": "unrestricted", "po": 0}) {
    string n = i.name;
    bool restricted = i.po != 0;
    Program dp = program(i.po, "owner-" + n);
    object doo = dp.callFunction("mk_owned_system");
    object uo = dp.callFunction("mk_user");

    # call references created while the owner exists: in this code, with getCallReference() and in the owner's code
    hash<string, code> before = map {$1: MakeRef{$1}(doo)}, Methods;
    hash<string, code> get_before = map {$1: doo.getCallReference($1)}, Methods;
    code owner_ref = dp.callFunction("owner_ref", doo);
    code owner_static_ref = dp.callFunction("owner_static_ref", doo);
    hash<string, code> owner_runtime_static_ref = map {$1: dp.callFunction("owner_runtime_static_ref", $1)},
        ("staticFsTouch", "staticPlainTouch");
    code named_before = \doo.argTouch();
    code user_fs = \uo.fs();
    code user_plain = \uo.plain();
    code user_static = \uo.staticFs();

    # controls: the references are decided against the options of the owner while it exists
    foreach string m in (Methods) {
        check(n + "-live-ref-" + m, live_result(m, restricted), call_all(before{m}));
        check(n + "-live-get-ref-" + m, live_result(m, restricted), call_all(get_before{m}));
    }
    check(n + "-live-owner-ref", live_result("fsTouch", restricted), call_all(owner_ref));
    check(n + "-live-named-ref", True, run(auto sub () { return named_before(i: 1); }));
    # a declared domain of a user method is checked against the calling code, which has no restrictions
    check(n + "-live-user-ref", True, call_all(user_fs));
    check(n + "-live-user-plain-ref", True, call_all(user_plain));

    delete dp;

    # a direct call through the object is refused: the calls through the references are decided in the same way
    foreach string m in (Methods) {
        check(n + "-direct-" + m, ProgramError, run(auto sub () { return call_object_method(doo, m); }));
        check(n + "-ref-before-" + m, ProgramError, call_all(before{m}));
        check(n + "-get-ref-before-" + m, ProgramError, call_all(get_before{m}));
        check(n + "-ref-after-" + m, ProgramError, call_all(MakeRef{m}(doo)));
    }
    # a reference made after the deletion by code that made none before (no cached method of the class), to a static
    # method and to a method that the class does not have: refused as a direct call through the object is (qore#8592)
    check(n + "-fresh-static-ref-after", ProgramError, run(auto sub () { return call_all(\doo.staticPlainTouch()); }));
    check(n + "-fresh-unknown-ref-after", ProgramError, run(auto sub () { return call_all(\doo.noSuchMethod()); }));
    # control: a static method of the user class; refused through the source Program of the user class, which does
    # not depend on qore_class_private::ownerDeleted()
    check(n + "-fresh-user-static-ref-after", ProgramError, run(auto sub () { return call_all(\uo.staticFs()); }));
    check(n + "-direct-unknown", ProgramError, run(auto sub () { return call_object_method(doo, "noSuchMethod"); }));
    check(n + "-get-ref-after", ProgramError, run(auto sub () { return doo.getCallReference("fsTouch"); }));
    check(n + "-owner-ref", ProgramError, call_all(owner_ref));
    check(n + "-owner-static-ref", ProgramError, call_all(owner_static_ref));
    foreach string m in (keys owner_runtime_static_ref) {
        check(n + "-owner-runtime-static-ref-" + m, ProgramError, call_all(owner_runtime_static_ref{m}));
    }
    # a call with named arguments
    check(n + "-named-ref-before", ProgramError, run(auto sub () { return named_before(i: 1); }));
    check(n + "-named-ref-after", ProgramError, run(auto sub () { code r = \doo.argTouch(); return r(i: 1); }));
    # refused before the arguments are evaluated, as a direct call is
    {
        int evaluated = 0;
        auto direct = run(auto sub () { return doo.argTouch(++evaluated); });
        auto by_ref = run(auto sub () { return named_before(++evaluated); });
        check(n + "-ref-args-not-evaluated", (ProgramError, ProgramError, 0), (direct, by_ref, evaluated));
    }
    # a call of a hash member that holds the reference
    {
        hash<auto> h = {"m": before.plainTouch};
        check(n + "-hash-member-ref", ProgramError, run(auto sub () { return h.m(); }));
    }
    # controls: a user class of the deleted Program
    check(n + "-user-ref-before", ProgramError, call_all(user_fs));
    check(n + "-user-plain-ref-before", ProgramError, call_all(user_plain));
    check(n + "-user-static-ref-before", ProgramError, call_all(user_static));
    check(n + "-user-plain-ref-after", ProgramError, call_all(\uo.plain()));
}

# a user class of the owner that inherits the builtin class: a call of an inherited method or static method or of its
# own method through the object is refused once the owner has been deleted, as a direct call is (a reference to an
# inherited method of an object of a subclass looks the method up by name when it is called)
{
    Program sp(PO_MODERN | PO_ALLOW_REPARSE);
    sp.setExecMode(mode);
    sp.parsePending(OwnerSource, "owner-subclass");
    sp.parseCommit();
    sp.callFunction("add_owned");
    sp.parsePending("class Sub inherits RestrictedBuiltinProbe::Owned { bool userm() { return True; } }
object sub mk_sub() { return new Sub(); }", "owner-subclass-2");
    sp.parseCommit();
    object so = sp.callFunction("mk_sub");
    hash<string, code> refs = {
        "inherited": \so.plainTouch(),
        "inherited-static": \so.staticPlainTouch(),
        "own": \so.userm(),
    };
    foreach string k in (keys refs) {
        check("subclass-live-ref-" + k, True, call_all(refs{k}));
    }
    delete sp;
    check("subclass-direct", ProgramError, run(auto sub () { return so.plainTouch(); }));
    foreach string k in (keys refs) {
        check("subclass-ref-before-" + k, ProgramError, call_all(refs{k}));
    }
    check("subclass-ref-after", ProgramError, call_all(\so.plainTouch()));
}

# control: the code of the owner calls a reference to a method of its own user class while it is being deleted (from a
# destructor that its deletion runs), as it can call the method directly then
our list<auto> teardown_log = ();
{
    Program rp(PO_MODERN);
    rp.setExecMode(mode);
    rp.importGlobalVariable("teardown_log");
    rp.parse("
class A { string m() { return \"A::m\"; } }
class D {
    public { code c; object a; }
    constructor() { a = new A(); c = \\a.m(); }
    destructor() {
        try { push teardown_log, c(); } catch (hash<ExceptionInfo> ex) { push teardown_log, ex.err; }
        try { push teardown_log, a.m(); } catch (hash<ExceptionInfo> ex) { push teardown_log, ex.err; }
    }
}
our D d();
", "owner-teardown");
    rp.run();
    delete rp;
    check("teardown-owner-ref", ("A::m", "A::m"), teardown_log);
}

# the owner goes out of scope at the end of a block, with an object of its class kept
{
    object o;
    {
        Program p = program(0, "owner-scope");
        o = p.callFunction("mk_owned_system");
    }
    check("scope-direct", ProgramError, run(auto sub () { return o.plainTouch(); }));
    code c = \o.plainTouch();
    check("scope-ref-after", ProgramError, call_all(c));
}

# controls: a reference to a method of a class whose owner still exists is not affected by the refused calls
{
    Program lp = program(0, "owner-live");
    object lo = lp.callFunction("mk_owned_system");
    foreach string m in (Methods) {
        check("other-live-ref-" + m, True, call_all(MakeRef{m}(lo)));
    }
}

map printf("%s\n", $1), results;
