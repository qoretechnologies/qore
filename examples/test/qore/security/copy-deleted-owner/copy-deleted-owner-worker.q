#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of copy-deleted-owner.qtest (qore#8108): a copy of an object is decided as a direct call of a method
# through the object is: refused once the Program that owns the object's class has been deleted, whatever makes the
# copy; takes the execution mode of the Programs that it creates as its argument and prints one "<case>=ok" line per
# check, or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%requires reflection
%requires restrictedbuiltinprobe

const ProgramError = "PROGRAM-ERROR";
const Copied = "copied";

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the Programs that own the classes: builtin classes that the Program adds to its namespace at run time
#! (as the classes of language bridge modules are) and user classes
const OwnerSource = "
sub add_classes(int fs) {
    RestrictedBuiltinProbe::addOwnedClass(\"Owned\");
    RestrictedBuiltinProbe::addCopyClass(\"CopyFs\", fs, True, False);
    RestrictedBuiltinProbe::addCopyClass(\"CopyPlain\", 0, True, False);
    RestrictedBuiltinProbe::addCopyClass(\"CopyFsNone\", fs, False, False);
    RestrictedBuiltinProbe::addCopyClass(\"CopyNone\", 0, False, False);
    RestrictedBuiltinProbe::addCopyClass(\"Derived\", 0, True, True);
}
object sub mk(string cls) { return RestrictedBuiltinProbe::makeOwned(cls); }
class UserNoCopy { bool plainTouch() { return True; } }
class UserCopy { bool plainTouch() { return True; } copy() {} }
object sub mk_user(bool with_copy) { return with_copy ? new UserCopy() : new UserNoCopy(); }
";

#! the builtin classes of the owner and if they have a copy method
const BuiltinClasses = {
    "Owned": True,
    "CopyFs": True,
    "CopyPlain": True,
    "CopyFsNone": False,
    "CopyNone": False,
    "Derived": True,
};

#! the ways that this code copies an object
const Paths = ("direct", "auto", "hash-member", "call-object-method", "call-object-method-args", "api");

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the code that it is given: "copied" for an object, otherwise its result or the error of its exception
auto sub run(code c) {
    try {
        auto v = c();
        return type(v) == "object" ? Copied : v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! copies the object in the way given
auto sub copy_by(string path, object o) {
    switch (path) {
        case "direct": return run(auto sub () { return o.copy(); });
        case "auto": return run(auto sub () { auto a = o; return a.copy(); });
        case "hash-member": return run(auto sub () { hash<auto> h = {"o": o}; return h.o.copy(); });
        case "call-object-method": return run(auto sub () { return call_object_method(o, "copy"); });
        case "call-object-method-args": return run(auto sub () { return call_object_method_args(o, "copy"); });
        case "api": return run(auto sub () { return RestrictedBuiltinProbe::apiCopy(o); });
    }
    throw "UNKNOWN-PATH", path;
}

#! copies the object with the copy method of its class through the reflection API
auto sub reflection_copy(object o) {
    return run(auto sub () { return Class::getClass(o).getCopyMethod().call(o); });
}

#! copies the object with the variant of the copy method of its class through the reflection API
auto sub reflection_variant_copy(object o) {
    return run(auto sub () {
        return cast<CopyMethodVariant>(Class::getClass(o).getCopyMethod().getVariants()[0]).call(o);
    });
}

#! copies the object with the copy method of RestrictedBuiltinProbe::CopyBase through the reflection API
auto sub reflection_base_copy(object o) {
    return run(auto sub () { return Class::forName("RestrictedBuiltinProbe::CopyBase").getCopyMethod().call(o); });
}

Program sub program(int po, string label) {
    Program p(PO_MODERN | po);
    p.setExecMode(mode);
    p.parse(OwnerSource, label);
    p.callFunction("add_classes", PO_NO_FILESYSTEM);
    return p;
}

#! checks every way of copying the objects: expected is the result of each
sub check_copies(string prefix, hash<string, object> objs, hash<string, object> user, auto expected) {
    foreach string c in (keys objs) {
        foreach string path in (Paths) {
            check(prefix + "-" + c + "-" + path, expected, copy_by(path, objs{c}));
        }
        if (BuiltinClasses{c}) {
            check(prefix + "-" + c + "-reflection", expected, reflection_copy(objs{c}));
            # the variant of the copy method of a class with a functional domain is checked against the domains of
            # the owner by the reflection API as well, which is not what this test is about
            if (c != "CopyFs") {
                check(prefix + "-" + c + "-reflection-variant", expected, reflection_variant_copy(objs{c}));
            }
        }
    }
    check(prefix + "-Derived-reflection-base", expected, reflection_base_copy(objs.Derived));
    foreach string c in (keys user) {
        check(prefix + "-" + c + "-direct", expected, copy_by("direct", user{c}));
    }
    check(prefix + "-UserCopy-reflection", expected, reflection_copy(user.UserCopy));
    check(prefix + "-UserCopy-reflection-variant", expected, reflection_variant_copy(user.UserCopy));
}

# a Program restricted from the filesystem domain and one without restrictions own the classes
foreach hash<auto> i in ({"name": "restricted", "po": PO_NO_FILESYSTEM}, {"name": "unrestricted", "po": 0}) {
    string n = i.name;
    Program dp = program(i.po, "owner-" + n);
    hash<string, object> objs = map {$1: dp.callFunction("mk", $1)}, keys BuiltinClasses;
    hash<string, object> user = {
        "UserNoCopy": dp.callFunction("mk_user", False),
        "UserCopy": dp.callFunction("mk_user", True),
    };

    # controls: the objects are copied while the owner exists
    check_copies(n + "-live", objs, user, Copied);
    check(n + "-live-method", True, run(auto sub () { return objs.CopyNone.plainTouch(); }));

    delete dp;

    # a direct call of a method through the object is refused: a copy is decided in the same way
    check(n + "-direct-method", ProgramError, run(auto sub () { return objs.CopyNone.plainTouch(); }));
    check(n + "-user-direct-method", ProgramError, run(auto sub () { return user.UserNoCopy.plainTouch(); }));
    check_copies(n + "-deleted", objs, user, ProgramError);
}

# the owner goes out of scope at the end of a block, with objects of its classes kept
{
    object o;
    object u;
    {
        Program p = program(0, "owner-scope");
        o = p.callFunction("mk", "CopyNone");
        u = p.callFunction("mk_user", False);
    }
    check("scope-direct-method", ProgramError, run(auto sub () { return o.plainTouch(); }));
    check("scope-copy", ProgramError, copy_by("direct", o));
    check("scope-user-copy", ProgramError, copy_by("direct", u));
}

# control: the code of the owner copies objects of its own classes while it is being deleted (from a destructor that
# its deletion runs), as it can call their methods then
our list<auto> teardown_log = ();
{
    Program rp(PO_MODERN);
    rp.setExecMode(mode);
    rp.importGlobalVariable("teardown_log");
    rp.parse(OwnerSource + "
class A { bool plainTouch() { return True; } }
auto sub try_run(code c) {
    try { auto v = c(); return type(v) == \"object\" ? True : v; } catch (hash<ExceptionInfo> ex) { return ex.err; }
}
class D {
    public { object a; object b; }
    constructor() { a = new A(); b = RestrictedBuiltinProbe::makeOwned(\"CopyNone\"); }
    destructor() {
        foreach object o in ((a, b)) {
            push teardown_log, (try_run(auto sub () { return o.plainTouch(); }),
                try_run(auto sub () { return o.copy(); }));
        }
    }
}
our D d();
", "owner-teardown");
    rp.callFunction("add_classes", PO_NO_FILESYSTEM);
    rp.run();
    delete rp;
    check("teardown-count", 2, teardown_log.size());
    # the method call and the copy (True for an object) are both made, for the user and for the builtin class
    check("teardown-user-copy", (True, True), teardown_log[0]);
    check("teardown-builtin-copy", (True, True), teardown_log[1]);
}

# controls: the objects of the classes of an owner that still exists are copied
{
    Program lp = program(0, "owner-live");
    hash<string, object> objs = map {$1: lp.callFunction("mk", $1)}, keys BuiltinClasses;
    hash<string, object> user = {
        "UserNoCopy": lp.callFunction("mk_user", False),
        "UserCopy": lp.callFunction("mk_user", True),
    };
    check_copies("other-live", objs, user, Copied);
}

map printf("%s\n", $1), results;
