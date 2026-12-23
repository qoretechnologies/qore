# -*- mode: qore; indent-tabs-mode: nil -*-
# the checks of the caller-creation-<family>.qtest tests

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! An object that a builtin method creates and returns to its caller is the caller's (qore#9565)
/** A builtin method runs with its receiver as the current object, and an object that it creates took the sandbox
    provenance and owner of the code that created the receiver: an object that trusted code got from a method of a
    tenant's object was governed by the tenant's sandbox and could be deleted by the tenant, and a tenant owned the
    objects that another tenant got from its objects.  The objects that a method returns are created for the code that
    calls it (see @ref sandbox_object_ownership); the objects that the receiver keeps stay its own.

    Each family test gives the source of the functions that create a receiver (the "own" functions) and call a method of
    a receiver (the "make" functions), which are parsed into two sandboxed Programs (tenants A and B) and an unsandboxed
    one (trusted code), and its cases: (own function, make function, options): the options are "finish", a function that
    the Program that made the new object calls to end its use (a result set closes its statement), "owner_finish", a
    function that the Program that owns the receiver calls after the direction (to end the transaction of its
    statement), "undeletable", for an object of a class that code cannot delete, whose deletion is not checked,
    "internal_shared", for an object that the receiver keeps and also returns, which stays the receiver's (the inverted
    expectations of ExpectedShared; its deletion, which would delete the receiver's own object, is not checked),
    "shared_state", for a new object that shares changeable state with the receiver (the expectations of
    ExpectedSharedState; its deletion is not checked),
    "prepare", code of the test (trusted code) that prepares each receiver after its own function created it (a manager
    that only trusted code can set on a tenant's Program), "expected", the expected results of an object that is kept by
    the receiver but was not created by the code of its owner (in place of those of ExpectedShared), and "directions",
    the directions to check when the method is not available to the others (a method that sandboxed code cannot call:
    trusted code on A's receiver).  For each case:
    - trusted code calls the method on A's receiver: the new object is not governed, and A neither owns nor deletes it
    - B calls the method on A's receiver: B owns the new object, and A neither owns nor deletes it
    - A calls the method on the receiver of trusted code: the new object is governed, A owns it and B does not

    The first two directions fail without the fix; the third passed before it too (the frames of the calling tenant
    were captured as well), and checks that a creation scope keeps the calling code's sandbox.  B owned the new object
    of the second direction before the fix as well (with A), so the check of that direction is A's ownership.
*/
class CallerCreationTest inherits QUnit::Test {
    public {
        #! the exception of a refused change
        const Err = "SANDBOX-OBJECT-ACCESS-ERROR";

        #! the functions of every Program
        const BaseSource = "%modern
string sub run(code c) {
    try {
        c();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

bool sub owns(object o) {
    return SandboxManager::isObjectOwnedByCaller(o);
}

string sub del(object o) {
    return run(sub () { delete o; });
}
";

        #! the expected results of each case
        const Expected = {
            "trusted on A's": {"governed": False, "a_owns": False, "a_deletes": Err},
            "B on A's": {"b_owns": True, "a_owns": False, "a_deletes": Err},
            "A on trusted's": {"governed": True, "a_owns": True, "b_owns": False},
        };

        #! the expected results of a case whose object the receiver keeps and also returns: the receiver's
        const ExpectedShared = {
            "trusted on A's": {"governed": True, "a_owns": True},
            "B on A's": {"b_owns": False, "a_owns": True},
            "A on trusted's": {"governed": False, "a_owns": False, "b_owns": False},
        };

        #! the expected results of a case whose object shares changeable state with the receiver: the receiver's if a
        #! sandbox governs it, otherwise the caller's
        const ExpectedSharedState = {
            "trusted on A's": {"governed": True, "a_owns": True},
            "B on A's": {"b_owns": False, "a_owns": True},
            "A on trusted's": {"governed": True, "a_owns": True, "b_owns": False},
        };
    }

    private {
        #! the source of the own and make functions of the family
        string source;

        #! the parse options of the Programs in addition to PO_NEW_STYLE and PO_NO_CHILD_PO_RESTRICTIONS
        int parse_options;

        #! if the sandboxes of the tenants allow the uncontrolled API (SandboxManager::setUncontrolledApiPolicy())
        bool uncontrolled_api;
    }

    constructor(string name, string source, int parse_options = 0, bool uncontrolled_api = False)
            : QUnit::Test(name, "1.0") {
        self.source = source;
        self.parse_options = parse_options;
        self.uncontrolled_api = uncontrolled_api;
    }

    #! returns the results of each case, by name, with the context that the functions get
    hash<auto> checkCases(hash<auto> cases, hash<auto> ctx) {
        Program a = tenant();
        Program b = tenant();
        Program trusted = program();
        hash<auto> rv;
        foreach hash<auto> i in (cases.pairIterator()) {
            string own = i.value[0];
            string make = i.value[1];
            *hash<auto> opts = i.value[2];
            # the deletion of an object that the class does not let code delete is not an owner check
            bool deletable = !opts.undeletable && !opts.internal_shared && !opts.shared_state
                && !opts.expected;
            # ends the use of the new object in the Program that made it (also when a check deleted it)
            code finish = sub (Program maker, *object n, Program owner) {
                on_exit if (opts.owner_finish) {
                    owner.callFunction(opts.owner_finish);
                }
                if (opts.finish) {
                    maker.callFunction(opts.finish, n);
                }
            };
            # creates the receiver in the Program given, and prepares it with the code of the test (trusted code)
            code receiver = object sub (Program owner) {
                object r = owner.callFunction(own, ctx);
                if (opts.prepare) {
                    opts.prepare(r);
                }
                return r;
            };
            hash<string, code> directions = {
                # trusted code on A's receiver
                "trusted on A's": hash<auto> sub () {
                    object n = trusted.callFunction(make, receiver(a), ctx);
                    on_exit finish(trusted, n, a);
                    hash<auto> h;
                    h.governed = SandboxManager::isGovernedObject(n);
                    h.a_owns = a.callFunction("owns", n);
                    if (deletable) {
                        h.a_deletes = a.callFunction("del", n);
                    }
                    return h;
                },
                # B on A's receiver
                "B on A's": hash<auto> sub () {
                    object n = b.callFunction(make, receiver(a), ctx);
                    on_exit finish(b, n, a);
                    hash<auto> h;
                    h.b_owns = b.callFunction("owns", n);
                    h.a_owns = a.callFunction("owns", n);
                    if (deletable) {
                        h.a_deletes = a.callFunction("del", n);
                    }
                    return h;
                },
                # A on the receiver of trusted code
                "A on trusted's": hash<auto> sub () {
                    object n = a.callFunction(make, receiver(trusted), ctx);
                    on_exit finish(a, n, trusted);
                    return {
                        "governed": SandboxManager::isGovernedObject(n),
                        "a_owns": a.callFunction("owns", n),
                        "b_owns": b.callFunction("owns", n),
                    };
                },
            };
            hash<auto> r;
            foreach string dir in (opts.directions ?? keys directions) {
                r{dir} = run(directions{dir});
            }
            rv{i.key} = r;
        }
        return rv;
    }

    #! returns the results of one direction of a case, or the exception that it raised
    private static hash<auto> run(code c) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            return {"error": sprintf("%s: %s", ex.err, ex.desc)};
        }
    }

    #! checks each case
    check(hash<auto> cases, hash<auto> ctx = {}) {
        hash<auto> expected;
        foreach hash<auto> i in (cases.pairIterator()) {
            *hash<auto> opts = i.value[2];
            expected{i.key} = opts.expected ?? (opts.internal_shared ? ExpectedShared
                : (opts.shared_state ? ExpectedSharedState : Expected));
            if (opts.undeletable && !opts.internal_shared) {
                expected{i.key}."trusted on A's" -= "a_deletes";
                expected{i.key}."B on A's" -= "a_deletes";
            }
            if (opts.directions) {
                expected{i.key} = expected{i.key}{opts.directions};
            }
        }
        assertEq(expected, checkCases(cases, ctx));
    }

    #! a sandboxed Program; \a prepare is called with it before its source is parsed
    private Program tenant(*code prepare) {
        SandboxManager sm();
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.setNetworkDefaultPolicy(True);
        sm.setNetworkBindDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        if (uncontrolled_api) {
            sm.setUncontrolledApiPolicy(True);
        }
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | parse_options);
        p.setSandboxManager(sm);
        if (prepare) {
            prepare(p);
        }
        p.parse(BaseSource + source, "tenant");
        p.run();
        return p;
    }

    #! a Program of trusted code, which no sandbox governs
    private Program program() {
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | parse_options);
        p.parse(BaseSource + source, "trusted");
        p.run();
        return p;
    }
}
