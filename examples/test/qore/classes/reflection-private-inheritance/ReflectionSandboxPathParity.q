# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# Reflection by a class that sandboxed code declares refuses the methods and members that a class that trusted code
# declares inherits privately, as the language does for the same class context: the related caller is in the object's
# class hierarchy, but its path to the declaring class goes through the private inheritance of a trusted class; its own
# private inheritance of a trusted class is not affected (qore#6613, qore#6843); see
# reflection-private-inheritance.qtest

%modern
%no-child-restrictions
%requires reflection

#! a class that trusted code declares
class X {
    public {
        string xpub = "xpub";
    }

    string xm() {
        return "xm";
    }
}

#! a class that trusted code declares, which inherits X privately
class D inherits private X {
}

const Opts = PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_STRONG_ENCAPSULATION;

# each operation natively and through reflection, in the class context of the class that contains it; prints
# "<label>: native <result> | reflected <result>"; a reflected method is the method itself, as a call of the method
# on the object (not a call by name, which refuses the methods of a privately inherited class in any context)
const Ops = "
    static string cmp(string label, code native, code reflected) {
        return sprintf(\"%s: native %s | reflected %s\", label, T::res(native), T::res(reflected));
    }
    static string res(code c) {
        try {
            return sprintf(\"%y\", c());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
    static list<string> ops(object o) {
        Class x = Class::forName(\"X\");
        NormalMethod m = x.getNormalMethod(\"xm\");
        NormalMember v = x.getMember(\"xpub\");
        auto a = o;
        return (
            T::cmp(\"method call\", auto sub () { return a.xm(); }, auto sub () { return m.call(o); }),
            T::cmp(\"method callArgs\", auto sub () { return a.xm(); },
                auto sub () { return m.callArgs(o); }),
            T::cmp(\"method variant call\", auto sub () { return a.xm(); },
                auto sub () { return m.getVariant().call(o); }),
            T::cmp(\"member read\", auto sub () { return a.xpub; }, auto sub () { return v.getValue(o); }),
            T::cmp(\"member write\", auto sub () { a.xpub = \"w\"; return a.xpub; },
                auto sub () { v.setValue(o, \"w\"); return v.getValue(o); }),
        );
    }
";

const Tenant = "
class T inherits D {
" + Ops + "
}

class U inherits private X {
" + replace(Ops, "T::", "U::") + "
}

string sub run() {
    list<string> l = ();
    l += (map \"T on T: \" + $1, T::ops(new T()));
    l += (map \"T on D: \" + $1, T::ops(new D()));
    l += (map \"U on U: \" + $1, U::ops(new U()));
    return l.join(\"\\n\");
}
";

Program p(Opts);
p.loadModule("reflection");
p.importClass("X");
p.importClass("D");
p.setSandboxManager(new SandboxManager());
p.parse(Tenant, "tenant");
printf("%s\n", p.callFunction("run"));
