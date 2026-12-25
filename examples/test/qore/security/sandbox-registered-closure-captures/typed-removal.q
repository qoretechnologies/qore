#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

#! The removal of a variable of a fixed scalar type that a closure registered process-wide captured (qore#7937)
/** Run by sandbox-registered-closure-captures.qtest in every execution mode with ExecModeHarness, so that the closures
    run in the AST interpreter, in the IR interpreter and as native code.  A closure removes or deletes a variable
    that the registered closure captured, or returns the value that it removes: the variable is left with no value
    (NOTHING), as without the registration; one of type int, float or bool not with 0, 0.0 or False.  The variables of
    other types (*int, list, a hash in an auto variable) check that the value removed is still released (valgrind).  The IR interpreter and
    native code remove the variable through its lvalue, whose registered write is committed when the lvalue ends.
    Each row is run with new variables of the same closures several times, so that the closures run on each tier that
    the execution mode gives them.  The closures run in a Program that a sandbox governs (the tenant) and in code that
    no sandbox governs (the host); the tenant's variables are registered by the host, which stores references to them
    in a registered object of its own (qore#9117).  The script prints one line for each row: "ok", or the first wrong
    result.
*/

#! an object whose destruction is counted: a value removed that is not released is never destroyed
class Tracked {
    public {
        static int destroyed = 0;
    }

    destructor() {
        ++destroyed;
    }
}

#! an object of the host that the host registers; its member holds references to the variables of the tenant
class Box {
    public {
        auto m;
    }
}

#! the closures over a new variable of the type given in code that no sandbox governs: the getter, which
#! is registered, and closures that remove the variable, delete it and return the value that they remove
hash<auto> sub host_typed_closures(string tname) {
    switch (tname) {
        case "int": {
            int v = 5;
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "float": {
            float v = 2.5;
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "bool": {
            bool v = True;
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "*int": {
            *int v = 5;
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "list": {
            list<auto> v = (1, "a");
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "auto": {
            auto v = {"a": 1};
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
        case "object": {
            auto v = new Tracked();
            return {"get": auto sub () { return v; }, "remove": sub () { remove v; }, "delete": sub () { delete v; },
                "value": auto sub () { return remove v; }};
        }
    }
    throw "TEST-ERROR", sprintf("unknown type %y", tname);
}

#! the same in the tenant, whose code runs its closures
const TenantSource = "
our hash<auto> kept;

#! keeps closures over a new variable of the type given that remove it, delete it, return the value that they remove
#! and read it; returns a list with a reference to the variable, which the host stores in a registered object
list<auto> sub typed_closures(string key, string tname) {
    switch (tname) {
        case 'int': {
            int v = 5;
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
        case 'float': {
            float v = 2.5;
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
        case 'bool': {
            bool v = True;
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
        case '*int': {
            *int v = 5;
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
        case 'list': {
            list<auto> v = (1, 'a');
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
        case 'auto': {
            auto v = {'a': 1};
            kept{key} = {'remove': sub () { remove v; }, 'delete': sub () { delete v; },
                'value': auto sub () { return remove v; }, 'get': auto sub () { return v; }};
            list<auto> refs = ();
            push refs, \\v;
            return refs;
        }
    }
    throw 'TEST-ERROR', sprintf('unknown type %y', tname);
}

#! runs the closure of kind what that typed_closures() kept, and returns what it returns
auto sub typed_remove(string key, string what) {
    return kept{key}{what}();
}
";

#! the types of the variables: those of a fixed scalar type, and others, whose value the removal releases
const Types = ("int", "float", "bool", "*int", "list", "auto");

#! the types of the host's variables: also an object, which the host may remove from a registered variable and which
#! must then be destroyed
const HostTypes = Types + "object";

#! the calls of each row, each with new variables: the first call can run on another tier than the later ones
const Calls = 3;

#! the value of each type before the removal
const Init = {"int": 5, "float": 2.5, "bool": True, "*int": 5, "list": (1, "a"), "auto": {"a": 1}};

#! runs a row and returns "ok" or the first wrong result
/** with a Program, its closures over its variables are run by its own code; without, those of host_typed_closures()
*/
string sub typed_removals(*Program p, string key, string tname, string what) {
    on_exit {
        set_app_registry(key, NOTHING);
    }
    for (int i = 0; i < Calls; ++i) {
        int destroyed = Tracked::destroyed;
        code get;
        auto rv;
        if (p) {
            # a closure of the tenant's code is code that its sandbox governs, which no registration accepts
            # (qore#6948): the host registers the tenant's variable by storing a reference to it in a registered
            # object of its own (qore#9117)
            Box b();
            set_app_registry(key, b);
            b.m = p.callFunction("typed_closures", key, tname);
            get = auto sub () { return p.callFunction("typed_remove", key, "get"); };
            rv = p.callFunction("typed_remove", key, what);
        } else {
            hash<auto> h = host_typed_closures(tname);
            get = h.get;
            set_app_registry(key, get);
            rv = h{what}();
        }
        auto nv = get();
        if (nv !== NOTHING) {
            return sprintf("call %d: left %y", i, nv);
        }
        if (tname != "object") {
            # the value removed is returned
            auto expected = what == "value" ? Init{tname} : NOTHING;
            if (rv !== expected) {
                return sprintf("call %d: returned %y", i, rv);
            }
            continue;
        }
        # the object removed is returned, and destroyed when it is released; the object deleted is destroyed at once
        if (what == "value") {
            if (!(rv instanceof Tracked)) {
                return sprintf("call %d: returned %y", i, rv);
            }
            if (Tracked::destroyed != destroyed) {
                return sprintf("call %d: the object returned was destroyed", i);
            }
            remove rv;
        } else if (exists rv) {
            return sprintf("call %d: returned %y", i, rv);
        }
        if (Tracked::destroyed != destroyed + 1) {
            return sprintf("call %d: the object removed was not destroyed", i);
        }
    }
    return "ok";
}

SandboxManager sm();
sm.setFilesystemDefaultPolicy(True);
sm.setNetworkDefaultPolicy(True);
sm.setUncontrolledApiPolicy(True);
Program tenant(PO_MODERN);
tenant.setSandboxManager(sm);
tenant.parse(TenantSource, "tenant");

foreach string tname in (HostTypes) {
    foreach string what in ("remove", "delete", "value") {
        string row = what + " " + tname;
        if (tname != "object") {
            printf("tenant %s: %s\n", row, typed_removals(tenant, "q7937-tenant-" + row, tname, what));
        }
        printf("host %s: %s\n", row, typed_removals(NOTHING, "q7937-host-" + row, tname, what));
    }
}
