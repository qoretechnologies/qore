# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Base class for the tests of an application whose types sandboxed code reads before the application is registered
/** The schemas and action sets of the application are built once for every caller, with the output types left to be
    built on first use.  They are published when they are built, so that the types that sandboxed code builds first are
    not kept in them and the application can be registered with all of its actions afterwards, and so that sandboxed
    code cannot change them (qore#9872).  Each case has a process of its own
    (SandboxFirstApp/sandbox-first-app-worker.q), in the execution mode of the test, as an application is registered
    once in a process; the cases of an application are in two tests, as each one registers all of its actions.
*/
class SandboxFirstAppTest inherits QUnit::Test {
    public {
        #! The names of the cases by the order of the first readers of the types
        const hash<string, string> Orders = {
            "restricted-first": "code in a restricting sandbox first",
            "trusted-first": "code in a trusted sandbox first",
            "two-first": "code in two sandboxes at once first",
            "host-first": "the host first",
            "interrupted-first": "code in a sandbox that is interrupted afterwards first",
        };
    }

    private {
        string app;
        string module_name;
        string factory;
        hash<auto> opts;
        #! the number of actions of the application
        int actions;
    }

    constructor(string name, string module_name, string app, string factory, hash<auto> opts, int actions,
            list<string> orders) : QUnit::Test(name, "1.0", \ARGV) {
        self.module_name = module_name;
        self.app = app;
        self.factory = factory;
        self.opts = opts;
        self.actions = actions;
        foreach string order in (orders) {
            if (order == "interrupted-first") {
                addTestCase(Orders{order}, \interruptTest());
            } else {
                addTestCase(Orders{order}, \orderTest(), order);
            }
        }
        set_return_value(main());
    }

    orderTest(string order) {
        hash<auto> rv = runWorker(order);
        assertGt(1, rv.types.request, "request types");
        assertGt(1, rv.types.response, "response types");
        if (order == "host-first") {
            assertTrue(rv.published, "the schema is published before the application is registered");
            assertEq(actions, rv.actions_first, "actions before the sandboxed code");
        }
        assertEq((), rv.failures, "the application was registered without a failure");
        assertEq(actions, rv.actions, "actions");
        # neither sandbox can change the schema that every caller shares
        foreach string sandbox in ("restricted", "trusted") {
            assertEq({
                "results": {
                    "replace": "SCHEMA-PUBLISHED-ERROR",
                    "base-path": "SCHEMA-PUBLISHED-ERROR",
                    "field": "SANDBOX-REGISTRATION-ERROR",
                },
                "unchanged": True,
            }, rv.change{sandbox}, sandbox);
        }
    }

    #! An interrupt of the sandbox that read the types first does not reach the other users of the application's types
    interruptTest() {
        hash<auto> rv = runWorker("interrupted-first");
        assertGt(1, rv.types.response, "response types");
        # the interrupt is in effect for a type of the interrupted sandbox itself
        assertEq("accepted", rv.own_before, "own type before the interrupt");
        assertEq("PROGRAM-INTERRUPTED", rv.own_interrupted, "own type after the interrupt");
        assertTrue(rv.interrupt_requested, "the interrupt was not cleared");
        int uses = rv.types.request + rv.types.response;
        foreach string user in ("second_interrupted", "host_interrupted", "second_deleted", "host_deleted") {
            assertNothing(rv{user}."PROGRAM-INTERRUPTED", user + ": no use was interrupted");
            assertGt(0, rv{user}.accepted, user + ": accepted values");
            # the host also has the provider for calls without an API action, which sandboxed code is not offered
            int used = foldl $1 + $2, rv{user}.values();
            if (user =~ /^second/) {
                assertEq(uses, used, user + ": all types were used");
            } else {
                assertGe(uses, used, user + ": all types were used");
            }
        }
        assertEq(rv.second_interrupted, rv.second_deleted, "the same outcomes in the second sandbox");
        assertEq(rv.host_interrupted, rv.host_deleted, "the same outcomes in the host");
        assertEq(actions, rv.actions, "actions");
        assertNothing(rv.outputs."PROGRAM-INTERRUPTED", "no output type of an action was interrupted");
        assertGt(0, rv.outputs.accepted, "output types that accepted a value");
    }

    private hash<auto> runWorker(string order) {
        string dir = normalize_dir(get_script_dir() + "/../RestSchemaActions/SandboxFirstApp");
        string cmd = sprintf("%s %s %s %s %s %s %s %s 2>&1", quote(TestInterpreter::qore_interpreter()),
            TestInterpreter::quoted_child_interpreter_options(get_script_path(), ("-b",)),
            quote(dir + "/sandbox-first-app-worker.q"), quote(module_name), quote(app), quote(factory),
            quote(make_json(opts)), quote(order));
        int rc;
        string out = backquote(cmd, \rc);
        assertEq(0, rc, "worker exit code: " + out);
        return parse_json(out);
    }

    private static string quote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }
}
