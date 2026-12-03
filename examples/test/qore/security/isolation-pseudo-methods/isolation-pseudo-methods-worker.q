#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of isolation-pseudo-methods.qtest (qore#8174): in a trusted build (SandboxManager::createTrustedBuildCall())
# that sandboxed code of isolation domain "a" called, host code calls the pseudo-methods of <object> by name on objects
# of user classes of a Program of isolation domain "b", and calls their methods; each case prints one line
# "<case>=<result>"

%modern
%no-child-restrictions

#! the code of a tenant: user classes, and a function that calls the code it is given
const TenantSource = "%modern
class Maker {
    public {
        int pub = 7;
    }
    private {
        int priv = 9;
    }
    string make() {
        return \"made\";
    }
    static string smake() {
        return \"smade\";
    }
}
# a method with the name of a pseudo-method
class Overrider {
    string className() {
        return \"overridden\";
    }
}
# a member with the name of a pseudo-method that holds code
class Holder {
    public {
        code size = int sub () { return 42; };
    }
}
# a class with copy code
class Copier {
    public {
        int copies;
    }
    copy() {
        ++copies;
    }
}
# a member with the name of a pseudo-method that holds no code
class Sized {
    public {
        int size = 3;
    }
}
class Gated {
    auto methodGate(string m) {
        return \"gate \" + m;
    }
    string other() {
        return \"other\";
    }
}
class MyCounter inherits Counter {
    constructor() : Counter(5) {
    }
}
object sub mk_maker() { return new Maker(); }
object sub mk_overrider() { return new Overrider(); }
object sub mk_holder() { return new Holder(); }
object sub mk_gate() { return new Gated(); }
object sub mk_sized() { return new Sized(); }
object sub mk_copier() { return new Copier(); }
object sub mk_mycounter() { return new MyCounter(); }
auto sub call(code c, *softlist<auto> args) {
    return call_function_args(c, args);
}
";

#! the number of calls that each call site makes in the build: the first is uncached, the others warm
const Calls = 3;

#! returns a tenant Program of the given isolation domain
Program sub tenant(string domain) {
    SandboxManager m();
    m.setUncontrolledApiPolicy(True);
    m.setIsolationDomain(domain);
    Program p(PO_MODERN);
    p.setSandboxManager(m);
    p.parse(TenantSource, "tenant-" + domain);
    return p;
}

#! a value that can be compared: iterators are read out, call references described
auto sub norm(auto v) {
    if (v instanceof AbstractIterator) {
        list<auto> l = ();
        while (v.next()) {
            push l, v.getValue();
        }
        return {"class": v.className(), "values": l};
    }
    if (v.callp()) {
        return "<code>";
    }
    return v;
}

#! the result of one call: its value or the error
string sub run_one(code f, auto arg, *code build) {
    try {
        auto v = build ? build(f, arg) : f(arg);
        return sprintf("%y", norm(v));
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "SANDBOX-ISOLATION-ERROR") {
            # the operation refused
            return "refused(" + (ex.desc =~ x/^([^:]+):/)[0] + ")";
        }
        return ex.err + ": " + ex.desc;
    }
}

Program a = tenant("a");
Program b = tenant("b");
hash<string, object> objs = {
    "maker": b.callFunction("mk_maker"),
    "overrider": b.callFunction("mk_overrider"),
    "holder": b.callFunction("mk_holder"),
    "gate": b.callFunction("mk_gate"),
    "sized": b.callFunction("mk_sized"),
    "copier": b.callFunction("mk_copier"),
    "mycounter": b.callFunction("mk_mycounter"),
};

#! the host code of the build: runs the call site with the argument
auto sub build_run(code f, auto arg) {
    return f(arg);
}
code build = SandboxManager::createTrustedBuildCall(\build_run());
#! calls the build from sandboxed code of domain "a"
auto sub from_a(code f, auto arg) {
    return a.callFunction("call", build, (f, arg));
}

# the pseudo-methods of <object> (and those of <value> that it inherits) called by name on an object of a user class
# of domain "b": each call site is a closure, called outside the build, then Calls times in the build, then outside the
# build again; the results in the build must be those outside it (parity with the operators, below)
hash<string, code> pseudo = {
    "typeCode": auto sub (object o) { return o.typeCode(); },
    "type": auto sub (object o) { return o.type(); },
    "complexType": auto sub (object o) { return o.complexType(); },
    "fullType": auto sub (object o) { return o.fullType(); },
    "isEnum": auto sub (object o) { return o.isEnum(); },
    "keys": auto sub (object o) { return o.keys(); },
    "firstKey": auto sub (object o) { return o.firstKey(); },
    "lastKey": auto sub (object o) { return o.lastKey(); },
    "empty": auto sub (object o) { return o.empty(); },
    "size": auto sub (object o) { return o.size(); },
    "className": auto sub (object o) { return o.className(); },
    "isSystem": auto sub (object o) { return o.isSystem(); },
    "val": auto sub (object o) { return o.val(); },
    "intp": auto sub (object o) { return o.intp(); },
    "strp": auto sub (object o) { return o.strp(); },
    "callp": auto sub (object o) { return o.callp(); },
    "lsize": auto sub (object o) { return o.lsize(); },
    "toString": auto sub (object o) { return o.toString(); },
    "toInt": auto sub (object o) { return o.toInt(); },
    "toFloat": auto sub (object o) { return o.toFloat(); },
    "toBool": auto sub (object o) { return o.toBool(); },
    "toNumber": auto sub (object o) { return o.toNumber(); },
    "iterator": auto sub (object o) { return o.iterator(); },
    "keyIterator": auto sub (object o) { return o.keyIterator(); },
    "pairIterator": auto sub (object o) { return o.pairIterator(); },
    "hasCallableMethod": auto sub (object o) { return o.hasCallableMethod("make"); },
    "hasCallableNormalMethod": auto sub (object o) { return o.hasCallableNormalMethod("make"); },
    "hasCallableStaticMethod": auto sub (object o) { return o.hasCallableStaticMethod("smake"); },
    "sizep": auto sub (object o) { return o.sizep(); },
    "uniqueHash": auto sub (object o) { return o.uniqueHash(); },
    "getCallReference": auto sub (object o) { return o.getCallReference("make"); },
    # other forms of a call by name
    "auto-className": auto sub (auto o) { return o.className(); },
    "call_object_method-className": auto sub (object o) { return call_object_method(o, "className"); },
    "call_object_method_args-keys": auto sub (object o) { return call_object_method_args(o, "keys"); },
    # a call reference to the pseudo-method made and called in the build
    "reference-className": auto sub (object o) { code c = \o.className(); return c(); },
    # call_object_method() from the code of a class (the lookup of a caller with a class context)
    "class-context-className": auto sub (object o) { return HostCaller::className(o); },
};

# the operators that read the same data as pseudo-methods: allowed in the build before and after qore#8174
hash<string, code> operators = {
    "op-keys": auto sub (object o) { return keys o; },
    "op-elements": auto sub (object o) { return elements o; },
    "op-member": auto sub (object o) { return o.pub; },
    "op-instanceof": auto sub (object o) { return o instanceof Counter; },
};

# a pseudo-method of a user subclass of a builtin class, called through a receiver of the builtin type (resolved at
# parse time) and by name
code subclass_typed = auto sub (Counter c) { return c.className(); };
code subclass_byname = auto sub (object c) { return c.className(); };

# a call site that called the pseudo-method of an object of a class of this Program first
code warm_site = auto sub (object o) { return o.className(); };

# negative: anything else of the object's class that a call by name would call is refused, every time
hash<string, list<auto>> refused = {
    # a method of the user class
    "method-make": (auto sub (object o) { return o.make(); }, "maker"),
    "static-method-smake": (auto sub (object o) { return o.smake(); }, "maker"),
    "call_object_method-make": (auto sub (object o) { return call_object_method(o, "make"); }, "maker"),
    # a method of the user class with the name of a pseudo-method
    "override-className": (auto sub (object o) { return o.className(); }, "overrider"),
    # a member with the name of a pseudo-method that holds code of the class's Program
    "member-code-size": (auto sub (object o) { return o.size(); }, "holder"),
    # a name that no method has: methodGate()
    "methodGate": (auto sub (object o) { return o.nosuch(); }, "gate"),
    # a builtin method of a user subclass of a builtin class
    "subclass-getCount": (auto sub (Counter c) { return c.getCount(); }, "mycounter"),
    # the call reference that the pseudo-method returns, to a method and to a static method
    "getCallReference-call": (auto sub (object o) { code c = o.getCallReference("make"); return c(); }, "maker"),
    "getCallReference-static-call": (auto sub (object o) { code c = o.getCallReference("smake"); return c(); },
        "maker"),
    # a copy of the object, which runs the copy code of the class
    "copy": (auto sub (object o) { o.copy(); return "copied"; }, "copier"),
    # a member with the name of a pseudo-method that the class declares is refused whatever it holds: the lookup
    # does not read the object
    "member-int-size": (auto sub (object o) { return o.size(); }, "sized"),
};

#! runs every case; returns the output lines
list<string> sub run_cases() {
    list<string> out = ();
    # each pseudo-method call site is called outside the build, then Calls times in the build, then outside the build
    # again
    foreach string k in (keys pseudo) {
        code f = pseudo{k};
        string host = run_one(f, objs.maker);
        list<string> in_build = map run_one(f, objs.maker, \from_a()), xrange(Calls);
        string host_after = run_one(f, objs.maker);
        bool ok = host_after == host && (foldl $1 && $2, (map $1 == host, in_build));
        push out, sprintf("%s=%s", k, ok ? "ok" : sprintf("MISMATCH host: %s build: %y after: %s", host, in_build,
            host_after));
    }

    # the pseudo-methods give what the operators give
    object o = objs.maker;
    push out, sprintf("parity-keys=%s", run_one(pseudo{"keys"}, o, \from_a())
        == run_one(operators{"op-keys"}, o, \from_a()) ? "ok" : "MISMATCH");
    push out, sprintf("parity-size=%s", run_one(pseudo{"size"}, o, \from_a())
        == run_one(operators{"op-elements"}, o, \from_a()) ? "ok" : "MISMATCH");

    foreach string k in (keys operators) {
        code f = operators{k};
        push out, sprintf("%s=%s", k, (map run_one(f, k == "op-instanceof" ? objs.mycounter : objs.maker,
            \from_a()), xrange(Calls)).join(","));
    }

    push out, sprintf("subclass-typed-className=%s", (map run_one(subclass_typed, objs.mycounter, \from_a()),
        xrange(Calls)).join(","));
    push out, sprintf("subclass-className=%s", (map run_one(subclass_byname, objs.mycounter, \from_a()),
        xrange(Calls)).join(","));
    push out, sprintf("subclass-host-className=%s", run_one(subclass_byname, objs.mycounter));

    push out, sprintf("warm-local-className=%s", run_one(warm_site, new Maker(), \from_a()));
    push out, sprintf("warm-other-className=%s", (map run_one(warm_site, objs.maker, \from_a()),
        xrange(Calls)).join(","));

    foreach string k in (keys refused) {
        code f = refused{k}[0];
        object ro = objs{refused{k}[1]};
        # called outside the build first, so that a call site that caches the target has it
        string host = run_one(f, ro);
        push out, sprintf("%s=%s host: %s", k, (map run_one(f, ro, \from_a()), xrange(Calls)).join(","), host);
    }

    # a pseudo-method on an object of a class with methodGate() is the pseudo-method, as outside the build
    push out, sprintf("gate-className=%s host: %s", (map run_one(pseudo{"className"}, objs.gate, \from_a()),
        xrange(Calls)).join(","), run_one(pseudo{"className"}, objs.gate));
    return out;
}

list<string> first = run_cases();
map printf("%s\n", $1), first;

# with a debug library, the call sites that the background compiler promoted meanwhile run as native code: their
# results are the same
try {
    call_function("dbg_wait_bg_compile_idle");
} catch (hash<ExceptionInfo> ex) {
    # not a debug library: no promotion to wait for
    if (ex.err != "NO-FUNCTION") {
        rethrow;
    }
}
list<string> second = run_cases();
printf("promoted=%s\n", second == first ? "ok" : sprintf("MISMATCH %y", second));

#! calls a pseudo-method by name from the code of a class
class HostCaller {
    static auto className(object o) {
        return call_object_method(o, "className");
    }
}

#! a class of this Program
class Maker {
    public {
        int pub = 1;
    }
}
