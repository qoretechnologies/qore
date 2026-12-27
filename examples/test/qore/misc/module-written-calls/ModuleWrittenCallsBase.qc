# -*- mode: qore; indent-tabs-mode: nil -*-
# the cases of module-written-calls.qtest and module-written-calls-compiled.qtest

#! Tests the functional domains of the calls of builtin code that module code makes for a restricted caller
class ModuleWrittenCallsBase inherits QUnit::Test {
    private {
        #! the restrictions of the caller; the module has none of its own
        const Restrictions = PO_NO_THREAD_CLASSES | PO_NO_THREAD_CONTROL | PO_NO_EXTERNAL_INFO;

        const Code = "
auto sub run(string form) { return call(form); }
auto sub runGiven(string form, auto f) { return call(form, f); }
auto sub runOwnReference(string form) { auto q = getQueue(); return call(form, \\q.push()); }
auto sub own() { auto q = getQueue(); q.push(1); return 'ok'; }
";

        # the restricted code writes each call; the type of the receiver is not known when it is parsed
        const OwnCode = "
class Own {
    auto go(*auto a) { auto q = getQueue(); q.push(a); return 'ok'; }
}
auto sub push(*auto a) { return new Own().go(a); }
auto sub runOwn(string form) {
    auto q = getModuleQueue();
    auto a = 1;
    Runner r();
    code c = auto sub (*auto x) { q.push(a); return 'ok'; };
    switch (form) {
        case 'inherited method': q.push(a); return 'ok';
        case 'inherited method, typed argument': q.push(1); return 'ok';
        case 'inherited method, receiver from a hash': { hash<auto> h = {'q': q}; h.q.push(a); return 'ok'; }
        case 'closure': return r.run(c);
        case 'closure in map': return r.runInMap(c);
        case 'closure in an argument': return r.runInArgument(c);
        case 'closure, argument from the module':
            return r.run(auto sub (auto x) { q.push(r.run(auto sub (auto y) { return y; })); return 'ok'; });
        case 'method of an object': return r.runMethod(new Own());
        case 'reference to a method': { Own o(); return r.run(\\o.go()); }
        case 'reference to a function': return r.run(\\push());
    }
    return 'unknown form';
}
";

        const OwnForms = (
            "inherited method", "inherited method, typed argument", "inherited method, receiver from a hash", "closure",
            "closure in map", "closure in an argument", "closure, argument from the module", "method of an object",
            "reference to a method", "reference to a function",
        );
    }

    constructor(string name) : Test(name, "1.0", \ARGV) {
        addTestCase("calls with a written name", \writtenTest());
        addTestCase("calls of a method of the caller's object", \givenReceiverTest());
        addTestCase("calls by name and of references", \byNameTest());
        addTestCase("domains that are checked for every call", \externalTest());
        addTestCase("the caller's own calls", \ownCodeTest());
        addTestCase("a call that host code has made before", \hostFirstTest());
        addTestCase("a call that restricted code has made before", \restrictedFirstTest());
        set_return_value(main());
    }

    #! a Program with restrictions and a sandbox that uses the module
    private Program getProgram(int restrictions = Restrictions) {
        Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager sm();
        sm.setIsolationDomain("module-written-calls");
        p.setSandboxManager(sm);
        p.loadModule("WrittenCalls");
        p.setParseOptions(restrictions);
        p.disableParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
        p.parse(Code + OwnCode, "restricted code");
        return p;
    }

    #! returns "refused" if the call was refused for a functional domain, "ok" if it was made, or another error code
    private string result(code c) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            switch (ex.err) {
                case "INVALID-FUNCTION-ACCESS":
                    return "refused";
                # an object created by the name of its class
                case "CREATE-OBJECT-ERROR":
                    return ex.desc =~ /functional domain: THREAD_CLASS/ ? "refused" : ex.err;
                # the static method was called, and refuses code with a sandbox itself
                case "SANDBOX-REGISTRATION-ERROR":
                    return "ok";
            }
            return ex.err;
        }
    }

    writtenTest() {
        Program p = getProgram();
        foreach string form in (WrittenCalls::Written) {
            # more than once: the first call can leave the variant for the next one
            assertEq(("ok", "ok", "ok"), (map result(string sub () { return p.callFunction("run", form); }),
                xrange(3)), form);
        }
    }

    # the module writes the name of the method and declares no type for the object, so the caller chooses the class: the
    # call is checked as one whose variant is fixed; the domains that are always checked stay checked
    givenReceiverTest() {
        Program p = getProgram();
        foreach string form in (WrittenCalls::GivenReceiver) {
            Queue q();
            assertEq(("ok", "ok"), (map result(string sub () { return p.callFunction("runGiven", form, q); }),
                xrange(2)), form);
            assertEq(2, q.size(), form);
            # the restricted code cannot make the same call itself
            assertEq("refused", result(string sub () { return p.callFunction("push", 1); }), form);
        }
    }

    byNameTest() {
        Program p = getProgram();
        Program open = getProgram(0);
        foreach string form in (WrittenCalls::ByName) {
            foreach int i in (xrange(3)) {
                assertEq("refused", result(string sub () {
                    return form =~ /given/
                        ? p.callFunction("runGiven", form, \set_thread_name())
                        : p.callFunction("run", form);
                }), form + " " + i);
            }
            # the same form works for a caller without the restrictions
            assertEq("ok", result(string sub () {
                return form =~ /given/
                    ? open.callFunction("runGiven", form, \set_thread_name())
                    : open.callFunction("run", form);
            }), form + ", no restrictions");
        }
        # a reference that the restricted code makes
        assertEq("refused", result(string sub () {
            return p.callFunction("runOwnReference", "given reference");
        }));
    }

    externalTest() {
        Program p = getProgram();
        Program open = getProgram(0);
        foreach string form in (WrittenCalls::External) {
            assertEq("refused", result(string sub () { return p.callFunction("run", form); }), form);
            assertEq("ok", result(string sub () { return open.callFunction("run", form); }),
                form + ", no restrictions");
        }
    }

    ownCodeTest() {
        assertEq("refused", result(string sub () { return getProgram().callFunction("own"); }));
        assertEq("ok", result(string sub () { return getProgram(0).callFunction("own"); }));

        # also with a class of the module, and when code of the module calls the restricted code
        Program p = getProgram();
        Program open = getProgram(0);
        foreach string form in (OwnForms) {
            assertEq(("refused", "refused"), (map result(string sub () { return p.callFunction("runOwn", form); }),
                xrange(2)), form);
            assertEq("ok", result(string sub () { return open.callFunction("runOwn", form); }),
                form + ", no restrictions");
        }
    }

    hostFirstTest() {
        foreach string form in (WrittenCalls::ByName + WrittenCalls::External) {
            foreach int i in (xrange(3)) {
                assertEq("ok", result(string sub () { return WrittenCalls::call(form, \set_thread_name()); }),
                    form + ", host " + i);
            }
        }
        byNameTest();
        externalTest();
    }

    restrictedFirstTest() {
        byNameTest();
        writtenTest();
        foreach string form in (WrittenCalls::Written + WrittenCalls::ByName) {
            assertEq("ok", result(string sub () { return WrittenCalls::call(form, \set_thread_name()); }), form);
        }
    }
}
