#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of capi-method-owner-domain.qtest (qore#8086): a method call made through the public C++ API that takes
# the Program of the method (QoreExternalMethodFunction::evalStaticMethod() and evalNormalMethod(), called by the
# "restrictedbuiltinprobe" test module) is decided against the options of the Program that owns the class, as a direct
# call of the method is, whatever code makes it; takes the execution mode of the Programs that it creates as its
# argument and prints one "<case>=ok" line per check, or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires restrictedbuiltinprobe
%requires CApiDomainCaller

const Refused = "INVALID-FUNCTION-ACCESS";
const ProgramError = "PROGRAM-ERROR";

#! the class that the Programs own, in the namespace of the test module
const Cls = "Owned";

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the Programs that own the class
const OwnerSource = "
sub add_owned() { RestrictedBuiltinProbe::addOwnedClass(\"Owned\"); }
object sub mk() { return create_object(\"RestrictedBuiltinProbe::Owned\"); }
object sub mk_system() { return RestrictedBuiltinProbe::make(); }
object sub mk_owned_system() { return RestrictedBuiltinProbe::makeOwned(\"Owned\"); }
bool sub fs_func() [dom=FILESYSTEM] { return True; }
class UserFs { bool fs() [dom=FILESYSTEM] { return True; } }
object sub mk_user() { return new UserFs(); }
";

#! the code of a Program that calls the C++ API itself, and through module code
const CallerSource = "%requires restrictedbuiltinprobe
%requires CApiDomainCaller
auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
auto sub static_call(Program p, string m, bool fixed) {
    return run(auto sub () { return RestrictedBuiltinProbe::apiStaticCall(p, \"Owned\", m, fixed); });
}
auto sub normal_call(Program p, object o, string m, bool fixed) {
    return run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, o, m, fixed); });
}
auto sub module_static_call(Program p, string m, bool fixed) {
    return CApiDomainCaller::staticCall(p, \"Owned\", m, fixed);
}
auto sub module_normal_call(Program p, object o, string m, bool fixed) {
    return CApiDomainCaller::normalCall(p, o, m, fixed);
}
bool sub options_kept() { return (get_parse_options() & PO_NO_FILESYSTEM) == PO_NO_FILESYSTEM; }
auto sub function_call(Program p, string f, bool fixed) {
    return run(auto sub () { return RestrictedBuiltinProbe::apiFunctionCall(p, f, fixed); });
}
";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the code that it is given in code that is not module code
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

Program sub program(int po, string source, string label) {
    Program p(PO_MODERN | po);
    p.setExecMode(mode);
    p.parse(source, label);
    return p;
}

# a Program restricted from the filesystem domain and one without restrictions, each of which owns a builtin class
# that it adds to its namespace at run time
Program restricted_owner = program(PO_NO_FILESYSTEM, OwnerSource, "owner-restricted");
Program owner = program(0, OwnerSource, "owner");
Program owner2 = program(0, OwnerSource, "owner2");
restricted_owner.callFunction("add_owned");
owner.callFunction("add_owned");
owner2.callFunction("add_owned");

foreach hash<auto> i in ({"name": "restricted", "pgm": restricted_owner, "fs": Refused, "cwd": Refused},
        {"name": "unrestricted", "pgm": owner, "fs": True, "cwd": getcwd()}) {
    string n = i.name;
    Program p = i.pgm;
    # an object of the class with the Program, one without a Program, and one of a class whose source Program is the
    # Program (as the classes that language bridge modules create for a Program)
    object o = p.callFunction("mk");
    object oo = p.callFunction("mk_owned_system");
    object so = p.callFunction("mk_system");

    foreach bool fixed in (False, True) {
        # "-variant": the variant is fixed by the caller, otherwise it is selected for the arguments
        string v = fixed ? "-variant" : "";

        # code that is not module code
        check(n + "-static-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::apiStaticCall(p, Cls, "staticFsTouch", fixed); }));
        check(n + "-normal-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, o, "fsTouch", fixed); }));
        check(n + "-owned-object-normal-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, oo, "fsTouch", fixed); }));
        check(n + "-source-class-normal-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, so, "fsTouch", fixed); }));

        # module code
        check(n + "-module-static-call" + v, i.fs, CApiDomainCaller::staticCall(p, Cls, "staticFsTouch", fixed));
        check(n + "-module-normal-call" + v, i.fs, CApiDomainCaller::normalCall(p, o, "fsTouch", fixed));
        check(n + "-module-owned-object-normal-call" + v, i.fs,
            CApiDomainCaller::normalCall(p, oo, "fsTouch", fixed));
        check(n + "-module-source-class-normal-call" + v, i.fs,
            CApiDomainCaller::normalCall(p, so, "fsTouch", fixed));

        # the uncontrolled API domain, which both Programs allow
        check(n + "-allowed-domain-static-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiStaticCall(p, Cls, "staticTouch", fixed); }));
        check(n + "-allowed-domain-normal-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, o, "touch", fixed); }));
        check(n + "-allowed-domain-source-class-normal-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(p, so, "touch", fixed); }));
        check(n + "-allowed-domain-module-static-call" + v, True,
            CApiDomainCaller::staticCall(p, Cls, "staticTouch", fixed));
        check(n + "-allowed-domain-module-normal-call" + v, True,
            CApiDomainCaller::normalCall(p, oo, "touch", fixed));

        # the calls of the C++ API that take no Program are made from the calling code, as a direct call is
        # ("-ctx": the overload with a class context; the constructor overloads with type information and with the
        # class of the object)
        check(n + "-object-static-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(oo, "staticFsTouch", fixed, False); }));
        check(n + "-object-static-ctx-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(oo, "staticFsTouch", fixed, True); }));
        check(n + "-object-normal-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(oo, "fsTouch", fixed, False); }));
        check(n + "-object-normal-ctx-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(oo, "fsTouch", fixed, True); }));
        check(n + "-class-constructor-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, fixed, (1,), 0); }));
        check(n + "-class-constructor-type-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, fixed, (1,), 1); }));
        check(n + "-class-constructor-class-call" + v, i.fs,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, fixed, (1,), 2); }));
        check(n + "-allowed-domain-class-constructor-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, fixed, (), 0); }));

        # a builtin function called in the Program with QoreExternalFunction::evalFunction() without a caller: the call
        # is made from the Program, with its options
        check(n + "-function-call" + v, i.cwd,
            run(auto sub () { return RestrictedBuiltinProbe::apiFunctionCall(p, "getcwd", fixed); }));
    }

    # the calls of the C++ API that take a variant, called without one (nullptr), as module-jni does: the call selects
    # the variant for the arguments, as the call without a variant does (qore#8227)
    check(n + "-object-static-call-null-variant", i.fs,
        run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(oo, "staticFsTouch", False, False, True); }));
    check(n + "-object-static-ctx-call-null-variant", i.fs,
        run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(oo, "staticFsTouch", False, True, True); }));
    check(n + "-allowed-domain-object-static-call-null-variant", True,
        run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(oo, "staticTouch", False, True, True); }));
    check(n + "-object-normal-call-null-variant", i.fs,
        run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(oo, "fsTouch", False, False, True); }));
    check(n + "-object-normal-ctx-call-null-variant", i.fs,
        run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(oo, "fsTouch", False, True, True); }));
    check(n + "-allowed-domain-object-normal-call-null-variant", True,
        run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(oo, "touch", False, False, True); }));
    # a user method, whose declared domain is decided against the options of this code, which allow it
    check(n + "-user-method-call-null-variant", True, run(auto sub () {
        return RestrictedBuiltinProbe::objNormalCall(p.callFunction("mk_user"), "fs", False, False, True);
    }));
    check(n + "-class-constructor-call-null-variant", i.fs,
        run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, False, (1,), 3); }));
    check(n + "-allowed-domain-class-constructor-call-null-variant", True,
        run(auto sub () { return RestrictedBuiltinProbe::classConstruct(oo, False, (), 3); }));
}

# the Program given is not the one that owns the class: the call is decided against the options of the Program that
# owns the class and those of the calling code, as a direct call is, not against those of the Program given
{
    object ro = restricted_owner.callFunction("mk");
    object uo = owner.callFunction("mk");
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("other-program-normal-call" + v, Refused,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(owner, ro, "fsTouch", fixed); }));
        check("other-restricted-program-normal-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(restricted_owner, uo, "fsTouch", fixed); }));
        # a method of a class that no Program owns (a builtin class of the library): decided against the options of
        # the calling code
        check("system-class-normal-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(owner, new Dir(), "exists", fixed); }));
    }
}

# code of a Program restricted from the domain that calls into the Program without restrictions: its restrictions
# apply to the call as to a direct call of the method that it makes
{
    Program rc = program(PO_NO_FILESYSTEM, CallerSource, "restricted-caller");
    object o = owner.callFunction("mk");
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("restricted-caller-static-call" + v, Refused, rc.callFunction("static_call", owner, "staticFsTouch",
            fixed));
        check("restricted-caller-normal-call" + v, Refused, rc.callFunction("normal_call", owner, o, "fsTouch",
            fixed));
        check("restricted-caller-allowed-domain" + v, True, rc.callFunction("static_call", owner, "staticTouch",
            fixed));
        # the class of another Program without restrictions, given with a Program that does not own it
        check("restricted-caller-other-program-normal-call" + v, Refused, rc.callFunction("normal_call", owner,
            owner2.callFunction("mk"), "fsTouch", fixed));
        # a class that no Program owns, given with the calling Program and with another one
        check("restricted-caller-system-class-normal-call" + v, Refused, rc.callFunction("normal_call", rc,
            new Dir(), "exists", fixed));
        check("restricted-caller-system-class-other-program-normal-call" + v, Refused,
            rc.callFunction("normal_call", owner, new Dir(), "exists", fixed));
    }
    check("restricted-caller-options-kept", True, rc.callFunction("options_kept"));
}

# code of the restricted Program that calls module code that makes the call into the Program itself: the module code
# may not do it for the restricted code
{
    Program r = program(PO_NO_FILESYSTEM, CallerSource + OwnerSource, "restricted-module-caller");
    r.callFunction("add_owned");
    object o = r.callFunction("mk");
    object oo = r.callFunction("mk_owned_system");
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("restricted-via-module-static-call" + v, Refused, r.callFunction("module_static_call", r,
            "staticFsTouch", fixed));
        check("restricted-via-module-normal-call" + v, Refused, r.callFunction("module_normal_call", r, o, "fsTouch",
            fixed));
        check("restricted-via-module-owned-object-normal-call" + v, Refused, r.callFunction("module_normal_call", r,
            oo, "fsTouch", fixed));
        check("restricted-via-module-allowed-domain" + v, True, r.callFunction("module_static_call", r,
            "staticTouch", fixed));
    }
    check("restricted-via-module-options-kept", True, r.callFunction("options_kept"));
}

# code of a Program that makes the call into its own Program: decided against its own options, refused for the
# restricted Program and allowed for the Program without restrictions; the options of the code are as before after
# the refused call
{
    Program rs = program(PO_NO_FILESYSTEM, CallerSource + OwnerSource, "restricted-self-caller");
    Program us = program(0, CallerSource + OwnerSource, "self-caller");
    rs.callFunction("add_owned");
    us.callFunction("add_owned");
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("restricted-self-static-call" + v, Refused, rs.callFunction("static_call", rs, "staticFsTouch", fixed));
        check("restricted-self-normal-call" + v, Refused, rs.callFunction("normal_call", rs, rs.callFunction("mk"),
            "fsTouch", fixed));
        check("restricted-self-allowed-domain" + v, True, rs.callFunction("static_call", rs, "staticTouch", fixed));
        check("self-static-call" + v, True, us.callFunction("static_call", us, "staticFsTouch", fixed));
        check("self-normal-call" + v, True, us.callFunction("normal_call", us, us.callFunction("mk"), "fsTouch",
            fixed));
    }
    check("restricted-self-options-kept", True, rs.callFunction("options_kept"));
}

# a user function of a Program with a declared domain called with QoreExternalFunction::evalFunction() without a
# caller: the domain is checked against the options of the calling code, as in a direct call, not against those of the
# Program that defines the function
{
    Program rc = program(PO_NO_FILESYSTEM, CallerSource, "restricted-function-caller");
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("restricted-caller-user-function-call" + v, Refused, rc.callFunction("function_call", owner, "fs_func",
            fixed));
        check("user-function-restricted-program-call" + v, True,
            run(auto sub () { return RestrictedBuiltinProbe::apiFunctionCall(restricted_owner, "fs_func", fixed); }));
        # a method of a user class with a declared domain, likewise
        check("restricted-caller-user-method-call" + v, Refused, rc.callFunction("normal_call", owner,
            owner.callFunction("mk_user"), "fs", fixed));
        check("user-method-restricted-program-call" + v, True, run(auto sub () {
            return RestrictedBuiltinProbe::apiNormalCall(restricted_owner, restricted_owner.callFunction("mk_user"),
                "fs", fixed);
        }));
    }
}

# the Program that owns the class through its namespace has been deleted: a call of code of the class with a
# functional domain is refused, as a direct call is
{
    Program dp = program(PO_NO_FILESYSTEM, OwnerSource, "owner-deleted");
    dp.callFunction("add_owned");
    object doo = dp.callFunction("mk_owned_system");
    delete dp;
    check("deleted-owner-direct-call", ProgramError, run(auto sub () { return call_object_method(doo, "fsTouch"); }));
    foreach bool fixed in (False, True) {
        string v = fixed ? "-variant" : "";
        check("deleted-owner-normal-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::apiNormalCall(owner, doo, "fsTouch", fixed); }));
        check("deleted-owner-object-static-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(doo, "staticFsTouch", fixed, False); }));
        check("deleted-owner-object-static-ctx-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(doo, "staticFsTouch", fixed, True); }));
        check("deleted-owner-object-normal-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(doo, "fsTouch", fixed, False); }));
        check("deleted-owner-object-normal-ctx-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(doo, "fsTouch", fixed, True); }));
        check("deleted-owner-class-constructor-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(doo, fixed, (1,), 0); }));
        check("deleted-owner-class-constructor-type-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(doo, fixed, (1,), 1); }));
        check("deleted-owner-class-constructor-class-call" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::classConstruct(doo, fixed, (1,), 2); }));
        check("deleted-owner-allowed-domain" + v, ProgramError,
            run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(doo, "touch", fixed, False); }));
    }
    # the calls of the C++ API that take a variant, called without one (nullptr): refused as the call without a
    # variant is (qore#8227)
    check("deleted-owner-object-static-call-null-variant", ProgramError,
        run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(doo, "staticFsTouch", False, False, True); }));
    check("deleted-owner-object-static-ctx-call-null-variant", ProgramError,
        run(auto sub () { return RestrictedBuiltinProbe::objStaticCall(doo, "staticFsTouch", False, True, True); }));
    check("deleted-owner-object-normal-call-null-variant", ProgramError,
        run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(doo, "fsTouch", False, False, True); }));
    check("deleted-owner-object-normal-ctx-call-null-variant", ProgramError,
        run(auto sub () { return RestrictedBuiltinProbe::objNormalCall(doo, "fsTouch", False, True, True); }));
    check("deleted-owner-class-constructor-call-null-variant", ProgramError,
        run(auto sub () { return RestrictedBuiltinProbe::classConstruct(doo, False, (1,), 3); }));
}

# after the refused calls above, the options of this code are as before: the filesystem domain is still allowed
check("options-restored", getcwd(), run(auto sub () { return getcwd(); }));

map printf("%s\n", $1), results;
