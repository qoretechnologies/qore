#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of reflection-owner-domain.qtest (qore#8073): a call made through the reflection API of a builtin method
# or constructor of a class that a Program owns, whose variant is selected at run time, is decided against the
# options of that Program and those of the caller, whatever code calls it: code that is not module code, module code,
# or restricted code that calls module code; takes the execution mode of the Programs that it creates as its argument
# and prints one "<case>=ok" line per check, or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires reflection
%requires restrictedbuiltinprobe
%requires ReflectionDomainCaller

const Refused = "INVALID-FUNCTION-ACCESS";
const AccessError = "REFLECTION-ACCESS-ERROR";
const ProgramError = "PROGRAM-ERROR";

const Cls = "RestrictedBuiltinProbe::Owned";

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
restricted_owner.callFunction("add_owned");
owner.callFunction("add_owned");

foreach hash<auto> i in ({"name": "restricted", "pgm": restricted_owner, "fs": Refused},
        {"name": "unrestricted", "pgm": owner, "fs": True}) {
    string n = i.name;
    Program p = i.pgm;
    Class c = Class::forName(p, Cls);
    object o = p.callFunction("mk");

    # code that is not module code
    check(n + "-static-call", i.fs, run(auto sub () { return c.getStaticMethod("staticFsTouch").call(); }));
    check(n + "-static-call-args", i.fs,
        run(auto sub () { return c.getStaticMethod("staticFsTouch").callArgs(); }));
    check(n + "-normal-call", i.fs, run(auto sub () { return c.getNormalMethod("fsTouch").call(o); }));
    check(n + "-normal-call-args", i.fs, run(auto sub () { return c.getNormalMethod("fsTouch").callArgs(o); }));
    check(n + "-constructor-call", i.fs, run(auto sub () { return exists c.getConstructorMethod().call(1); }));
    check(n + "-constructor-call-args", i.fs,
        run(auto sub () { return exists c.getConstructorMethod().callArgs((1,)); }));
    check(n + "-new-object", i.fs, run(auto sub () { return exists c.newObject(1); }));
    check(n + "-new-object-args", i.fs, run(auto sub () { return exists c.newObjectArgs((1,)); }));
    check(n + "-call-constructor", i.fs, run(auto sub () { return exists c.callConstructor((1,)); }));
    # a variant fixed before the call is decided as before
    check(n + "-static-variant-call", i.fs,
        run(auto sub () {
            return cast<StaticMethodVariant>(c.getStaticMethod("staticFsTouch").getVariants()[0]).call();
        }));

    # module code
    check(n + "-module-static-call", i.fs, ReflectionDomainCaller::staticCall(p, Cls, "staticFsTouch"));
    check(n + "-module-static-call-args", i.fs, ReflectionDomainCaller::staticCallArgs(p, Cls, "staticFsTouch"));
    check(n + "-module-normal-call", i.fs, ReflectionDomainCaller::normalCall(p, Cls, o, "fsTouch"));
    check(n + "-module-constructor-call", i.fs, ReflectionDomainCaller::constructorCall(p, Cls, 1));
    check(n + "-module-new-object", i.fs, ReflectionDomainCaller::newObject(p, Cls, 1));
    check(n + "-module-static-handle", i.fs,
        ReflectionDomainCaller::callStaticHandle(c.getStaticMethod("staticFsTouch")));

    # the uncontrolled API domain, which both Programs allow
    check(n + "-allowed-domain-static-call", True,
        run(auto sub () { return c.getStaticMethod("staticTouch").call(); }));
    check(n + "-allowed-domain-normal-call", True, run(auto sub () { return c.getNormalMethod("touch").call(o); }));
    check(n + "-allowed-domain-constructor-call", True,
        run(auto sub () { return exists c.getConstructorMethod().call(); }));
    check(n + "-allowed-domain-new-object", True, run(auto sub () { return exists c.newObject(); }));
    check(n + "-allowed-domain-module-static-call", True,
        ReflectionDomainCaller::staticCall(p, Cls, "staticTouch"));
    check(n + "-allowed-domain-module-normal-call", True, ReflectionDomainCaller::normalCall(p, Cls, o, "touch"));
    check(n + "-allowed-domain-module-constructor-call", True,
        ReflectionDomainCaller::constructorCall(p, Cls, ()));
    # the copy method has no functional domain: allowed for every caller
    check(n + "-copy-method-call", True, run(auto sub () { return exists c.getCopyMethod().call(o); }));

    # an object of a class that the Program owns and that has no Program of its own (as the objects of language
    # bridge modules), whose class is reached through a reflection object of the object, which has no Program: a
    # variant fixed before the call is decided against the options of the Program that owns the class as well
    object so = p.callFunction("mk_system");
    check(n + "-object-class-variant-call", i.fs, run(auto sub () {
        return cast<NormalMethodVariant>(Class::getClass(so).getNormalMethod("fsTouch").getVariants()[0]).call(so);
    }));
    check(n + "-object-class-call", i.fs,
        run(auto sub () { return Class::getClass(so).getNormalMethod("fsTouch").call(so); }));
    check(n + "-module-object-class-variant-call", i.fs, ReflectionDomainCaller::objectVariantCall(so, "fsTouch"));
    check(n + "-allowed-domain-object-class-variant-call", True,
        ReflectionDomainCaller::objectVariantCall(so, "touch"));

    # an object without a Program of the class that the Program owns through its namespace: its class is reached
    # through a reflection object without a Program, so the Program that owns the class is not the reflection
    # object's; variants fixed before the call and variants selected for the arguments
    object oo = p.callFunction("mk_owned_system");
    check(n + "-owned-object-variant-call", i.fs, run(auto sub () {
        return cast<NormalMethodVariant>(Class::getClass(oo).getNormalMethod("fsTouch").getVariants()[0]).call(oo);
    }));
    check(n + "-owned-object-static-variant-call", i.fs, run(auto sub () {
        return cast<StaticMethodVariant>(Class::getClass(oo).getStaticMethod("staticFsTouch").getVariants()[0])
            .call();
    }));
    check(n + "-owned-object-constructor-variant-call", i.fs,
        run(auto sub () { return exists Class::getClass(oo).getConstructorVariant(IntType).call(1); }));
    check(n + "-owned-object-call", i.fs,
        run(auto sub () { return Class::getClass(oo).getNormalMethod("fsTouch").call(oo); }));
    check(n + "-owned-object-static-call", i.fs,
        run(auto sub () { return Class::getClass(oo).getStaticMethod("staticFsTouch").call(); }));
    check(n + "-module-owned-object-call", i.fs, ReflectionDomainCaller::objectCall(oo, "fsTouch"));
    check(n + "-module-owned-object-variant-call", i.fs, ReflectionDomainCaller::objectVariantCall(oo, "fsTouch"));
    check(n + "-allowed-domain-owned-object-variant-call", True,
        ReflectionDomainCaller::objectVariantCall(oo, "touch"));
}

# code of a Program restricted from the domain that makes the call through the reflection API itself into the
# Program without restrictions: the caller has fewer privileges than that Program, so it cannot run code there
{
    Program rc = program(PO_NO_FILESYSTEM, "%requires reflection
auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
auto sub static_call(Program p) {
    return run(auto sub () { return Class::forName(p, \"" + Cls + "\").getStaticMethod(\"staticFsTouch\").call(); });
}
auto sub normal_call(Program p, object o) {
    return run(auto sub () { return Class::forName(p, \"" + Cls + "\").getNormalMethod(\"fsTouch\").call(o); });
}
auto sub constructor_call(Program p) {
    return run(auto sub () { return exists Class::forName(p, \"" + Cls + "\").newObject(1); });
}
auto sub allowed(Program p) {
    return run(auto sub () { return Class::forName(p, \"" + Cls + "\").getStaticMethod(\"staticTouch\").call(); });
}
", "restricted-caller");
    check("restricted-caller-static-call", AccessError, rc.callFunction("static_call", owner));
    check("restricted-caller-normal-call", AccessError,
        rc.callFunction("normal_call", owner, owner.callFunction("mk")));
    check("restricted-caller-constructor-call", AccessError, rc.callFunction("constructor_call", owner));
    check("restricted-caller-allowed-domain", AccessError, rc.callFunction("allowed", owner));
}

# code of a Program restricted from the domain that calls module code that makes the call through the reflection API
# into the Program itself: the module code may not do it for the restricted code
{
    Program r = program(PO_NO_FILESYSTEM, "%requires ReflectionDomainCaller\n" + OwnerSource + "
auto sub via_module_static(Program p) { return ReflectionDomainCaller::staticCall(p, \"" + Cls
        + "\", \"staticFsTouch\"); }
auto sub via_module_normal(Program p) { return ReflectionDomainCaller::normalCall(p, \"" + Cls
        + "\", mk(), \"fsTouch\"); }
auto sub via_module_constructor(Program p) { return ReflectionDomainCaller::constructorCall(p, \"" + Cls
        + "\", 1); }
auto sub via_module_new_object(Program p) { return ReflectionDomainCaller::newObject(p, \"" + Cls + "\", 1); }
auto sub via_module_object_class_variant() { return ReflectionDomainCaller::objectVariantCall(mk_system(),
    \"fsTouch\"); }
auto sub via_module_allowed(Program p) { return ReflectionDomainCaller::staticCall(p, \"" + Cls
        + "\", \"staticTouch\"); }
", "restricted-module-caller");
    r.callFunction("add_owned");
    check("restricted-via-module-static-call", Refused, r.callFunction("via_module_static", r));
    check("restricted-via-module-normal-call", Refused, r.callFunction("via_module_normal", r));
    check("restricted-via-module-constructor-call", Refused, r.callFunction("via_module_constructor", r));
    check("restricted-via-module-new-object", Refused, r.callFunction("via_module_new_object", r));
    check("restricted-via-module-object-class-variant-call", Refused,
        r.callFunction("via_module_object_class_variant"));
    check("restricted-via-module-allowed-domain", True, r.callFunction("via_module_allowed", r));
}

# code of the restricted Program that makes the call through the reflection API into the Program itself: refused by
# its own restrictions; the options of the code are as before after the refused call
{
    Program rs = program(PO_NO_FILESYSTEM, "%requires reflection\n" + OwnerSource + "
auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
auto sub static_call(Program p) {
    return run(auto sub () { return Class::forName(p, \"" + Cls + "\").getStaticMethod(\"staticFsTouch\").call(); });
}
auto sub normal_call(Program p) {
    return run(auto sub () { return Class::forName(p, \"" + Cls + "\").getNormalMethod(\"fsTouch\").call(mk()); });
}
bool sub options_kept() { return (get_parse_options() & PO_NO_FILESYSTEM) == PO_NO_FILESYSTEM; }
", "restricted-self-caller");
    rs.callFunction("add_owned");
    check("restricted-self-static-call", Refused, rs.callFunction("static_call", rs));
    check("restricted-self-normal-call", Refused, rs.callFunction("normal_call", rs));
    check("restricted-self-options-kept", True, rs.callFunction("options_kept"));
}

# after the refused calls above, the options of this code are as before: the filesystem domain is still allowed
check("options-restored", getcwd(), run(auto sub () { return getcwd(); }));

# the other options of the Program of a reflection object do not apply to a call of a builtin function or of a system
# class through it, which is not code of that Program: a caller without PO_STRICT_ARGS gets the result of a call that
# it makes itself, through a reflection object of a Program with PO_STRICT_ARGS as through one of its own
{
    Program strict = program(PO_STRICT_ARGS, "", "strict-target");
    # code without PO_STRICT_ARGS runs only in the AST interpreter
    Program lax(PO_NEW_STYLE | PO_REQUIRE_TYPES);
    lax.parse("%requires reflection
auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
auto sub function_call(*Program p) {
    return run(auto sub () { return (p ? Function::forName(p, \"abs\") : Function::forName(\"abs\")).call(-1, 2); });
}
auto sub function_direct() { return run(auto sub () { return call_function(\"abs\", -1, 2); }); }
auto sub system_class(*Program p) {
    return run(auto sub () {
        Class c = p ? Class::forName(p, \"Qore::Thread::Mutex\") : Class::forName(\"Qore::Thread::Mutex\");
        return c.newObject(1, 2).className();
    });
}
auto sub system_class_direct() {
    return run(auto sub () { return create_object(\"Qore::Thread::Mutex\", 1, 2).className(); });
}
", "lax-caller");
    auto fd = lax.callFunction("function_direct");
    check("target-options-function-call", fd, lax.callFunction("function_call", strict));
    check("own-options-function-call", fd, lax.callFunction("function_call"));
    auto cd = lax.callFunction("system_class_direct");
    check("target-options-system-class", cd, lax.callFunction("system_class", strict));
    check("own-options-system-class", cd, lax.callFunction("system_class"));
}

# module code that makes the call through the reflection API into its own Program: decided against its own options
check("module-own-program-static-call", True, ReflectionDomainCaller::ownStaticCall("staticFsTouch"));
check("module-own-program-normal-call", True, ReflectionDomainCaller::ownNormalCall("fsTouch"));

# a builtin function of the filesystem domain through a handle of each Program: decided against its options
check("function-restricted", Refused, ReflectionDomainCaller::functionCall(restricted_owner, "getcwd"));
check("function-unrestricted", getcwd(), ReflectionDomainCaller::functionCall(owner, "getcwd"));

# the Program that owns the class through its namespace has been deleted: there is no Program to decide a call of code
# of the class with a functional domain against, so the call is refused, as a direct call is
{
    Program dp = program(PO_NO_FILESYSTEM, OwnerSource, "owner-deleted");
    dp.callFunction("add_owned");
    object doo = dp.callFunction("mk_owned_system");
    Class h = Class::getClass(doo);
    delete dp;
    check("deleted-owner-direct-call", ProgramError, run(auto sub () { return call_object_method(doo, "fsTouch"); }));
    check("deleted-owner-static-call", ProgramError,
        run(auto sub () { return h.getStaticMethod("staticFsTouch").call(); }));
    check("deleted-owner-static-variant-call", ProgramError, run(auto sub () {
        return cast<StaticMethodVariant>(h.getStaticMethod("staticFsTouch").getVariants()[0]).call();
    }));
    check("deleted-owner-normal-call", ProgramError,
        run(auto sub () { return h.getNormalMethod("fsTouch").call(doo); }));
    check("deleted-owner-normal-variant-call", ProgramError, run(auto sub () {
        return cast<NormalMethodVariant>(h.getNormalMethod("fsTouch").getVariants()[0]).call(doo);
    }));
    check("deleted-owner-constructor-call", ProgramError,
        run(auto sub () { return exists h.getConstructorMethod().call(1); }));
    check("deleted-owner-constructor-variant-call", ProgramError,
        run(auto sub () { return exists h.getConstructorVariant(IntType).call(1); }));
    check("deleted-owner-new-object", ProgramError, run(auto sub () { return exists h.newObject(1); }));
    check("deleted-owner-static-call-args", ProgramError,
        run(auto sub () { return h.getStaticMethod("staticFsTouch").callArgs(); }));
    check("deleted-owner-normal-call-args", ProgramError,
        run(auto sub () { return h.getNormalMethod("fsTouch").callArgs(doo); }));
    check("deleted-owner-constructor-call-args", ProgramError,
        run(auto sub () { return exists h.getConstructorMethod().callArgs((1,)); }));
    check("deleted-owner-new-object-args", ProgramError, run(auto sub () { return exists h.newObjectArgs((1,)); }));
    check("deleted-owner-call-constructor", ProgramError,
        run(auto sub () { return exists h.callConstructor((1,)); }));
    # module code
    check("deleted-owner-module-object-variant-call", ProgramError,
        ReflectionDomainCaller::objectVariantCall(doo, "fsTouch"));
    check("deleted-owner-module-object-call", ProgramError, ReflectionDomainCaller::objectCall(doo, "fsTouch"));
    check("deleted-owner-module-static-handle", ProgramError,
        ReflectionDomainCaller::callStaticHandle(h.getStaticMethod("staticFsTouch")));
    # every functional domain is refused, also one that the Program allowed; a copy of the object is refused as a
    # direct call of a method through the object is, although the copy method has no domain (qore#8108)
    check("deleted-owner-allowed-domain", ProgramError,
        run(auto sub () { return h.getNormalMethod("touch").call(doo); }));
    check("deleted-owner-copy-method-call", ProgramError,
        run(auto sub () { return exists h.getCopyMethod().call(doo); }));
    check("deleted-owner-direct-copy", ProgramError, run(auto sub () { return exists doo.copy(); }));
}

map printf("%s\n", $1), results;
