#!/usr/bin/env qore
# a private variant of a class that trusted code declares does not implement an abstract method of a class that
# sandboxed code declares (qore#7651), and every path that binds a call of the method refuses it in the same way: a
# call through the class itself, through an object of the class and through a receiver that can have no value, with
# positional and named arguments, also once the abstract methods are resolved (qore#7644); run by
# ../sandbox-trusted-private-access.qtest in every execution mode

%modern
%enable-all-warnings

#! a class that trusted code declares, with private methods that have the names of abstract methods
class Trusted {
    private string helper() {
        return "trusted-private-helper";
    }

    private string named(string a) {
        return "trusted-private-named:" + a;
    }
}

#! a class that trusted code declares with the abstract methods
class TrustedAbstract {
    abstract private string helper();

    string callHelper() {
        return helper();
    }
}

#! trusted code: the private variant of a class that trusted code declares implements the abstract method
class TrustedImpl inherits Trusted, TrustedAbstract {
}

const Opts = PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_STRONG_ENCAPSULATION;

#! parses the code in a sandboxed Program and calls its function f(), printing the result or the error
sub run(string label, string code) {
    Program p(Opts);
    p.importClass("Trusted");
    p.importClass("TrustedAbstract");
    p.setSandboxManager(new SandboxManager());
    try {
        p.parse(code, label);
    } catch (hash<ExceptionInfo> ex) {
        # the description names the classes and the declaration, not the location
        printf("%s: parse: %s: %s\n", label, ex.err, ex.desc);
        return;
    }
    try {
        printf("%s: run: %y\n", label, p.callFunction("f"));
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: run: %s: %s\n", label, ex.err, ex.desc);
    }
}

#! a class that sandboxed code declares, whose abstract methods only private variants of the trusted class match
const Abs = "class AbsS {
    abstract string helper();
    abstract string named(string a);
}
class S inherits Trusted, AbsS {
";

#! a class that sandboxed code declares, which implements the abstract methods
const Impl = "class Impl {
    string helper() { return \"impl-helper\"; }
    string named(string a) { return \"impl-named:\" + a; }
}
";

const Cases = (
    "abstract-own-call": Abs + "string g() { return helper(); } }
        string sub f() { return \"unreachable\"; }",
    "abstract-object": Abs + "static string g(S s) { return s.helper(); } }
        string sub f() { return \"unreachable\"; }",
    "abstract-object-named": Abs + "static string g(S s) { return s.named(a: \"x\"); } }
        string sub f() { return \"unreachable\"; }",
    "abstract-or-nothing": Abs + "static string g(*S s) { return s.helper(); } }
        string sub f() { return \"unreachable\"; }",
    "abstract-or-nothing-named": Abs + "static string g(*S s) { return s.named(a: \"x\"); } }
        string sub f() { return \"unreachable\"; }",
    "abstract-new": Abs + "}
        string sub f() { S s(); return \"unreachable\"; }",
    "abstract-new-or-nothing-named": Abs + "}
        string sub f() { *S s = new S(); return \"unreachable\"; }",
    "trusted-abstract": "class S inherits Trusted, TrustedAbstract { }
        string sub f() { S s(); return s.callHelper(); }",
    # the abstract methods are implemented by another parent class or by a subclass
    "other-parent": Impl + "class AbsS { abstract string helper(); abstract string named(string a); }
        class S inherits Trusted, AbsS, Impl {
            static string g(S s) { return s.helper() + \",\" + s.named(a: \"x\"); }
            static string h(*S s) { return s.helper() + \",\" + s.named(a: \"y\"); }
        }
        string sub f() { S s(); return S::g(s) + \",\" + S::h(s); }",
    "subclass": Abs + "}
        class S2 inherits S {
            string helper() { return \"s2-helper\"; }
            string named(string a) { return \"s2-named:\" + a; }
            static string g(S2 s) { return s.helper() + \",\" + s.named(a: \"x\"); }
            static string h(*S2 s) { return s.helper() + \",\" + s.named(a: \"y\"); }
        }
        string sub f() { S2 s(); return S2::g(s) + \",\" + S2::h(s); }",
);

foreach hash<auto> i in (Cases.pairIterator()) {
    run(i.key, i.value);
}

# trusted code keeps the implementation of the abstract method by the private variant of the trusted class
printf("trusted-impl: %y\n", (new TrustedImpl()).callHelper());
