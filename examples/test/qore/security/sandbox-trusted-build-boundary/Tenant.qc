# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The host and the sandboxed code of sandbox-trusted-build-boundary.qtest and its child process

#! host code that sandboxed code calls
class Host {
    object make(string cls) {
        return create_object("TrustedBuildBoundary::" + cls);
    }

    auto inConstructor(string how) {
        return new Thing().in_constructor{how};
    }

    auto inHostConstructor(string how) {
        return Thing::hostNew().in_constructor{how};
    }

    auto fromMethod(object obj, string how, string op, auto arg) {
        return obj.fromMethod(how, op, arg);
    }

    auto fromStatic(object obj, string how, string op, auto arg) {
        return Thing::fromStatic(obj, how, op, arg);
    }

    auto initFromMethod(Pool obj, list<string> ops, Queue gate) {
        return obj.initFromMethod(ops, gate);
    }

    auto initFromStatic(Pool obj, list<string> ops, Queue gate) {
        return Pool::initFromStatic(obj, ops, gate);
    }

    #! hands an object to the sandboxed code; only one that was created for that code can be
    auto transfer(object obj) {
        try {
            SandboxManager::transferObjectToCaller(obj);
            return "ok";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }

    #! has a method of the object call the given code
    auto codeFromMethod(CodeThing obj, code c) {
        return obj.fromMethod(c);
    }
}

#! an object that calls the given code from a method
class CodeThing {
    string fromMethod(code c) {
        return c(self);
    }
}

#! sandboxed code that calls the host
class Tenant {
    public {
        SandboxManager sm();
        Program pgm(PO_NEW_STYLE);
        Host host();

        const Source = "%modern
auto sub call(object host, string method, list<auto> args) {
    return call_object_method_args(host, method, args);
}
code sub make_closure(object host, string method, list<auto> args) {
    return auto sub () { return call_object_method_args(host, method, args); };
}
auto sub run(code c) {
    return c();
}
auto sub call_in_closure(object host, string method, list<auto> args) {
    return run(make_closure(host, method, args));
}
sub hold_thread(object started, object gate) {
    background sub () { started.push(True); gate.get(); }();
}
";
    }

    constructor(string domain) {
        sm.setIsolationDomain(domain);
        pgm.setSandboxManager(sm);
        pgm.parse(Source, domain);
    }

    object make(string cls) {
        return plain("make", cls);
    }

    auto plain(string method) {
        return pgm.callFunction("call", host, method, argv ?? ());
    }

    auto closure(string method) {
        return pgm.callFunction("call_in_closure", host, method, argv ?? ());
    }

    auto hostCallsClosure(string method) {
        return call_function(pgm.callFunction("make_closure", host, method, argv ?? ()));
    }

    #! calls the host method in each way: way -> result
    hash<auto> callAll(string method) {
        return map {$1: call_object_method_args(self, $1, (method,) + (argv ?? ()))}, Ways;
    }

    public {
        const Ways = ("plain", "closure", "hostCallsClosure");
    }

    #! holds every thread that the sandbox may have: that of its pool, and one that ends with the gate
    holdThreads(Queue gate) {
        sm.setMaxThreads(2);
        Queue started();
        pgm.callFunction("hold_thread", started, gate);
        started.get();
    }
}
