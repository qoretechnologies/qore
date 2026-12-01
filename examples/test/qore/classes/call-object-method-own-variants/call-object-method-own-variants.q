%modern
# call_object_method() and call_object_method_args() in the code of a class with private:internal variants of a method
# select the variant that a call in the same code selects: the class's own method first when the object's class is the
# class or inherits it; see call-object-method-own-variants.qtest (qore#7456)

class B {
    private:internal int m(string s) { return 1; }
    string m(softstring s) { return "B::m(softstring)"; }

    private:internal static int sm(string s) { return 2; }
    static string sm(softstring s) { return "B::sm(softstring)"; }

    private string p() { return "B::p"; }
    private:internal string pi() { return "B::pi"; }

    # normal methods
    auto direct(B o) { string s = "x"; return o.m(s); }
    auto com(B o) { return call_object_method(o, "m", "x"); }
    auto coma(B o) { return call_object_method_args(o, "m", ("x",)); }
    # static methods through an object
    auto sdirect(B o) { string s = "x"; return o.sm(s); }
    auto scom(B o) { return call_object_method(o, "sm", "x"); }
    auto scoma(B o) { return call_object_method_args(o, "sm", ("x",)); }
    # a private method without private:internal variants by name: not callable through the builtins, as before
    auto pcom(B o) { return call_object_method(o, "p"); }
    # a method that is private:internal as a whole: not callable by name through the builtins, as before
    auto picom(B o) { return call_object_method(o, "pi"); }
}

class K inherits B {
    string m(softstring s) { return "K::m(softstring)"; }
    static string sm(softstring s) { return "K::sm(softstring)"; }

    # the code of K calls K's methods
    auto kcom(B o) { return call_object_method(o, "m", "x"); }
    auto kscom(B o) { return call_object_method(o, "sm", "x"); }
}

# an unrelated class: no access to B's private:internal variants
class U {
    auto ucom(B o) { return call_object_method(o, "m", "x"); }
}

#! a parent class of B: B's code calls the method of the object's class on an object of it
class P {
    string m(softstring s) { return "P::m(softstring)"; }
}
class B2 inherits P {
    private:internal int m(string s) { return 3; }
    string m(softstring s) { return "B2::m(softstring)"; }
    auto pcom(P o) { return call_object_method(o, "m", "x"); }
    auto pdirect(P o) { string s = "x"; return o.m(s); }
}

sub show(string name, code c) {
    try {
        printf("%s: %y\n", name, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", name, ex.err);
    }
}

K k();
B b();
# each case twice: the compiled modes compile the code on later calls
for (int i = 0; i < 2; ++i) {
    show("B on K: direct", auto sub () { return k.direct(k); });
    show("B on K: call_object_method", auto sub () { return k.com(k); });
    show("B on K: call_object_method_args", auto sub () { return k.coma(k); });
    show("B on K: static direct", auto sub () { return k.sdirect(k); });
    show("B on K: static call_object_method", auto sub () { return k.scom(k); });
    show("B on K: static call_object_method_args", auto sub () { return k.scoma(k); });
    show("B on B: direct", auto sub () { return b.direct(b); });
    show("B on B: call_object_method", auto sub () { return b.com(b); });
    show("B on B: call_object_method_args", auto sub () { return b.coma(b); });
    show("B on B: static call_object_method", auto sub () { return b.scom(b); });
    show("B on K: private method by name", auto sub () { return k.pcom(k); });
    show("B on B: private:internal method by name", auto sub () { return b.picom(b); });
    show("K on K: call_object_method", auto sub () { return k.kcom(k); });
    show("K on K: static call_object_method", auto sub () { return k.kscom(k); });
    show("U on K: call_object_method", auto sub () { return (new U()).ucom(k); });
    show("top level on K: call_object_method", auto sub () { return call_object_method(k, "m", "x"); });
    show("top level on K: call_object_method_args", auto sub () { return call_object_method_args(k, "m", ("x",)); });
    show("B2 on P: call_object_method", auto sub () { return (new B2()).pcom(new P()); });
    show("B2 on P: direct", auto sub () { return (new B2()).pdirect(new P()); });
}
