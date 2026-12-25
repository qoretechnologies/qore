# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ConnectionSchemePendingSandbox-<n>.qtest tests: each runs one part of them (see addPartCase()), and
# together they run every case.  Part 1 has the rows of the sandbox kinds; part 2 the rows of trusted code and of a
# default sandbox only.  The rows of code restricted by PO_NO_PROCESS_CONTROL make the modules that it loads fail for
# the whole process, after which every trusted getLoadAll() parses the modules of SchemeMap again for over a minute,
# so the rows of trusted getLoadAll() calls run in part 2, in a process that has no such row.

#! a function of the host that looks up a scheme, which the rows import into the Programs of restricted code
bool sub pending_sandbox_host_lookup(string scheme) {
    return exists ConnectionSchemeCache::getScheme(scheme);
}

#! a function of the host that ends a savepoint of its own on the thread, as a module load does, and then looks up a
#! scheme outside a module load (qore#9062)
/** @param scheme the scheme
    @param how \c commit: the savepoint is committed after a module load; \c rollback: it is rolled back
*/
bool sub pending_sandbox_host_ended_savepoint_lookup(string scheme, string how) {
    int sp = ImplicitModuleTransaction::savepoint();
    if (how == "commit") {
        load_module("ConnectionProvider");
        ImplicitModuleTransaction::commit(sp);
    } else {
        ImplicitModuleTransaction::rollback(sp);
    }
    return exists ConnectionSchemeCache::getScheme(scheme);
}

#! the pending schemes that the host registers survive the calls of sandboxed code (qore#9062)
/** ConnectionSchemeCache::getLoadAll() took every pending initialization off the registry and ran it directly, not as
    a lookup does: for a restricted caller, the registration of the initialization was refused, and the scheme was gone
    from the cache, the pending schemes and listAllSchemeNames() for the whole process; one failed initialization also
    dropped the others.  Each row registers pending schemes in the host, lets sandboxed code of one kind make the call,
    and checks that the host still has the schemes and can use them.
*/
public class ConnectionSchemePendingSandboxBase inherits QUnit::Test {
    public {
        #! the sandbox kinds: every kind that the registry distinguishes
        const Kinds = (
            # a default sandbox (restricted): the initialization runs as trusted deferred initialization
            "default",
            # a restricted sandbox whose Program cannot load modules
            "sandbox+po-no-modules",
            # a restricted sandbox whose Program is also restricted from process control
            "sandbox+po-no-proc",
            # a sandbox with an isolation domain, which cannot run code detached
            "isolation-domain",
            # code restricted by its parse options only, with no sandbox manager
            "po-no-proc-only",
            # a trusted (governed) sandbox: the initialization runs detached from it
            "uncontrolled",
            # a code-safety sandbox
            "code-safety",
            # a closure of a default sandbox, called by the host
            "sandbox-provenance",
            # a background thread of a default sandbox
            "background-thread",
        );

        #! the kinds that sandboxes govern; "po-no-proc-only" is restricted, but not sandboxed
        const SandboxedKinds = select Kinds, $1 != "po-no-proc-only";

        #! the bound of a row's wait for a lookup that another thread makes (see getBounded())
        const LookupTimeout = 120s;

        #! the bound of a row's wait for a change of the registry that another thread makes (see getBounded())
        const ChangeTimeout = 30s;

        #! the bound of a row's join of a thread of the caller's own (a bound, not a wait: the join returns when the
        #! thread ends); a getLoadAll() of restricted code with the modules loaded from source takes more than a minute
        const JoinTimeout = 300s;

        #! the sandbox kinds of the ways that a sandboxed lookup runs the host's initialization (see
        #! ConnectionSchemeCache::runPendingInit()): restricted, with an isolation domain, and trusted (governed), for
        #! which it runs detached
        const TrustedInitKinds = ("default", "isolation-domain", "uncontrolled");

        #! the registrants of a pending initialization that a sandbox governs (see governedRegistrantInitTest()): a
        #! trusted (governed) sandbox and a code-safety sandbox that register a closure of the host (qore#7838), and a
        #! closure of the host that the code of a trusted sandbox calls to register the host's initialization
        #! a closure and an object of a trusted sandbox that the host calls, and which register it
        const GovernedRegistrants = ("uncontrolled", "code-safety", "uncontrolled-host-call", "uncontrolled-closure",
            "uncontrolled-object");

        #! the sandboxes with an isolation domain: the host's initialization has the authority of the host for each,
        #! also if the parse options of the Program restrict it from uncontrolled APIs, and with all the parse options
        #! and policies of an application server's workspace (qore#9620)
        const DomainKinds = ("isolation-domain", "isolation-domain+po-no-uncontrolled", "workspace");

        #! the ways that code of a sandbox makes a lookup on the thread of its caller (qore#9620)
        const LookupWays = ("program", "closure", "object");

        #! the parse options that an application server gives the code of a workspace
        const WorkspaceOptions = 1163388878337963028;

        #! the code of a sandbox that registers a pending initialization, and of a tenant that calls an object
        const RegistrantSource = "
nothing sub register_pending(string scheme, code init) {
    ConnectionSchemeCache::registerPendingScheme(scheme, init);
}
code sub make_register() {
    return nothing sub (string scheme, code init) { ConnectionSchemeCache::registerPendingScheme(scheme, init); };
}
class PendingRegistrant {
    nothing register(string scheme, code init) { ConnectionSchemeCache::registerPendingScheme(scheme, init); }
}
object sub make_registrant() {
    return new PendingRegistrant();
}
nothing sub call_register(code reg, string scheme, code init) {
    reg(scheme, init);
}
object sub make(code factory) {
    return factory();
}
auto sub call_obj(object o, string scheme) {
    return o.lookup(scheme);
}
auto sub call_domain(object o) {
    return o.domain();
}
";

        #! the changes that the host makes to a scheme while its initialization runs for a sandbox, before it fails
        const ChangesInInit = ("deregistered", "registered", "registered as pending again");

        #! the sandboxed code
        const SandboxSource = "
auto sub call(string what, string scheme) {
    switch (what) {
        case \"getLoadAll\": return ConnectionSchemeCache::getLoadAll().hasKey(scheme);
        case \"getScheme\": return exists ConnectionSchemeCache::getScheme(scheme);
        case \"getSchemeEx\": return exists ConnectionSchemeCache::getSchemeEx(scheme);
    }
    throw \"TEST-ERROR\", what;
}
auto sub call_loader(string scheme, code loader) {
    return ConnectionSchemeCache::getSchemeImpl(scheme, False, loader);
}
code sub make_cb(string what, string scheme) {
    return auto sub () { return call(what, scheme); };
}
auto sub run_bg(string what, string scheme) {
    Queue q();
    background sub () {
        try {
            q.push({\"ok\": True, \"val\": call(what, scheme)});
        } catch (hash<ExceptionInfo> ex) {
            q.push({\"ok\": False, \"err\": ex.err, \"desc\": ex.desc});
        }
    }();
    hash<auto> h = q.get(60s);
    if (!h.ok) {
        throw h.err, h.desc;
    }
    return h.val;
}
int sub lookup_tid(string scheme) {
    return background sub () {
        call(\"getScheme\", scheme);
        throw \"TEST-THREAD-DEATH\", \"the thread ends with an exception\";
    }();
}
int sub die_bg(string what, list<string> schemes) {
    return background sub () {
        if (what == \"getLoadAll\") {
            ConnectionSchemeCache::getLoadAll();
        } else {
            map call(what, $1), schemes;
        }
        throw \"TEST-THREAD-DEATH\", \"the thread ends with an exception\";
    }();
}
";

        #! the code of a tenant that makes a lookup itself, in a closure and in an object; every kind can parse it
        const LookupSource = "
auto sub call(string what, string scheme) {
    switch (what) {
        case \"getScheme\": return exists ConnectionSchemeCache::getScheme(scheme);
        case \"getSchemeEx\": return exists ConnectionSchemeCache::getSchemeEx(scheme);
        case \"getLoadAll\": return ConnectionSchemeCache::getLoadAll().hasKey(scheme);
    }
    throw \"TEST-ERROR\", what;
}
code sub make_cb(string what, string scheme) {
    return auto sub () { return call(what, scheme); };
}
class SandboxLookup {
    auto look(string what, string scheme) { return call(what, scheme); }
}
object sub make_lookup() {
    return new SandboxLookup();
}
";

        #! the sandboxed code that calls the savepoints of ImplicitModuleTransaction; not for the kinds restricted from
        #! process control, which cannot parse it
        const TxSource = "
auto sub tx(string what) {
    switch (what) {
        case \"rollback\":
            ImplicitModuleTransaction::rollback(0);
            return \"rolled back\";
        case \"commit\":
            ImplicitModuleTransaction::commit(0);
            return \"committed\";
        case \"savepoint\":
            return ImplicitModuleTransaction::savepoint();
        case \"keepRegistrations\":
            return ImplicitModuleTransaction::keepRegistrations();
    }
    throw \"TEST-ERROR\", what;
}
string sub try_tx(string what) {
    try {
        return sprintf(\"%y\", tx(what));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub try_rollback(int sp) {
    try {
        ImplicitModuleTransaction::rollback(sp);
        return \"rolled back\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

        #! the restricted code that adds rollback closures of its own (see sandboxAddTest()); every kind can parse it
        const AddSource = "
sub add_closure(Queue ran) {
    # a closure of restricted code that would run in the host's rollback, and make it fail
    ImplicitModuleTransaction::add(sub () {
        ran.push(True);
        throw \"TEST-SANDBOX-CLOSURE\", \"the sandbox's closure ran\";
    });
}
sub add_through(code host_add, Queue ran) {
    # the same closure, which a function of the host adds
    host_add(sub () {
        ran.push(True);
        throw \"TEST-SANDBOX-CLOSURE\", \"the sandbox's closure ran\";
    });
}
";

        #! the kinds of the rows of a sandbox's own thread and of the savepoint calls: the sandbox managers, and the
        #! parse options that restrict a sandbox further
        const ThreadKinds = ("default", "sandbox+po-no-modules", "sandbox+po-no-proc", "isolation-domain",
            "uncontrolled", "code-safety", "po-no-proc-only");

        #! the calls of the savepoint rows
        const TxCalls = ("rollback", "commit", "savepoint", "keepRegistrations");
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        #! the manager whose sandbox the host's initialization interrupts (see domainInterruptTest())
        *SandboxManager interrupt_manager;
        #! a counter for unique scheme names
        int seq = 0;
        #! a prefix for the scheme names of this process
        string prefix = "pend9062-" + get_random_string(6).lwr() + "-";
        #! the runs of the initializations of the schemes: scheme -> count
        hash<string, int> init_runs = {};
        #! the exceptions raised by the changes that the initializations make: scheme -> error
        hash<string, string> init_errors = {};
        #! the schemes whose initialization that the host registered again in an initialization ran: a member of the
        #! object that the host's closures are bound to, its own state, which a registration does not mark, unlike a
        #! local variable that a registered closure captures, which code that a sandbox governs cannot change, also
        #! when it runs the host's closure (qore#6948)
        hash<string, bool> pending_again_ran = {};
        #! what the initialization's savepoint gave, per scheme (initSavepointOwnThreadTest()): a member of the object
        #! that the host's closures are bound to, as above, as the lookup runs on a thread that the sandboxed code
        #! started, where its sandbox governs the host's code (the documented limit of that case, see
        #! "Process-Wide Registries" in the sandboxing documentation, sandbox_process_wide_registries): there the
        #! initialization cannot change a variable that it captured under an isolation domain, which its registration
        #! marks (qore#6948), also with the authority of the host that it runs with on the caller's own thread
        #! (qore#9620)
        hash<string, string> own_thread_sp_res = {};
        #! what the initializations of registerAuthorityProbe() give, per scheme: \c read (\c "read" or the error of
        #! the read of a file) and \c captured (@ref True or the error of the change of a captured variable)
        hash<string, hash<auto>> probe_res = {};
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        # one test case per row, so that every row is checked on its own
        foreach string kind in (Kinds) {
            addPartCase(1, kind + ": a sandboxed getLoadAll() initializes the host's pending scheme for the host",
                bindCase(\loadAllKeepsSchemeTest(), kind));
        }
        foreach string kind in (SandboxedKinds) {
            addPartCase(1, kind + ": a sandboxed getLoadAll() keeps the host's pending scheme whose initialization "
                "fails for it", bindCase(\loadAllFailedInitKeptTest(), kind));
            foreach string what in (("getScheme", "getSchemeEx")) {
                addPartCase(1, kind + ": a sandboxed " + what + "() keeps the host's pending scheme whose "
                    "initialization fails for it", bindCase(\lookupFailedInitKeptTest(), kind, what));
            }
        }
        foreach string kind in (SandboxedKinds) {
            foreach string what in (("getScheme", "getSchemeEx", "getLoadAll")) {
                addPartCase(1, kind + ": a failed initialization that a sandboxed " + what + "() puts back leaves the "
                    "registry revision as it was", bindCase(\failedInitRevisionTest(), kind, what));
            }
            foreach string what in (("getScheme", "getLoadAll")) {
                foreach string change in (ChangesInInit) {
                    addPartCase(1, kind + ": a failed initialization run by a sandboxed " + what + "() is not put back "
                        "after the scheme was " + change + " while it ran", bindCase(\changedInInitTest(), kind, what,
                        change));
                }
            }
        }
        foreach string kind in (TrustedInitKinds) {
            addPartCase(1, kind + ": the host's initialization run by a sandboxed lookup registers a pending "
                "initialization that reaches what code restricted only by parse options created",
                bindCase(\trustedInitReachesRestrictedTest(), kind));
        }
        foreach string kind in (TrustedInitKinds) {
            addPartCase(2, kind + ": the host's initialization run by a sandboxed lookup has the authority of the "
                "host only under an isolation domain", bindCase(\hostAuthorityInitTest(), kind));
        }
        addPartCase(2, "the initialization that a sandboxed lookup in the host's initialization runs under an "
            "isolation domain does not have the authority of the host", \nestedDomainInitTest());
        foreach string kind in (DomainKinds) {
            foreach string way in (LookupWays) {
                addPartCase(2, kind + ": the host's initialization run by a lookup of the sandbox's " + way
                    + " has the authority of the host", bindCase(\domainLookupTest(), kind, way));
            }
            addPartCase(2, kind + ": an initialization of the host that fails gives each lookup of the sandbox its "
                "exception and stays pending", bindCase(\domainFailedInitTest(), kind));
            foreach string left in (("pending", "registered")) {
                foreach string how in (("interrupt", "wall time limit")) {
                    addPartCase(2, sprintf("%s: the host's initialization that the sandbox's %s ends leaves the scheme "
                        "%s, as it was then", kind, how, left),
                        bindCase(\domainInterruptTest(), kind, how, left));
                }
            }
        }
        addPartCase(2, "the code of a sandbox that the host's initialization calls is governed by its sandbox",
            \domainCallbackTest());
        addPartCase(2, "each registration of a scheme decides itself whether its initialization has the authority of "
            "the host", \registrantOrderTest());
        addPartCase(2, "an initialization that code a sandbox governs registers for the same scheme while the host's "
            "initialization runs is governed by the isolation domain of a later lookup", \registeredAgainInRunTest());
        foreach string registrant in (GovernedRegistrants) {
            addPartCase(2, registrant + ": an initialization that code a sandbox governs registered is governed by the "
                "isolation domain of a lookup", bindCase(\governedRegistrantInitTest(), registrant));
        }
        foreach string kind in (("isolation-domain", "uncontrolled-isolation")) {
            addPartCase(2, kind + ": an initialization that the host's initialization registered while it ran for a "
                "sandboxed lookup is governed by the isolation domain of a later lookup",
                bindCase(\barrierRegistrantInitTest(), kind));
        }
        addPartCase(2, "the host's initialization run by a lookup of code that the sandboxes of two tenants govern "
            "together is governed by them", \mixedTenantInitTest());
        addPartCase(1, "a sandboxed getLoadAll() raises the first exception of its initializations",
            \sandboxedFirstExceptionTest());
        addPartCase(1, "a failed initialization does not drop the others for trusted code", \trustedFailedInitTest());
        foreach string kind in (("trusted", "default")) {
            addPartCase(1, kind + ": the scheme stays pending, with the revision unchanged, while its "
                "initialization runs without the lock of the registry", bindCase(\runningVisibleTest(), kind));
        }
        addPartCase(1, "a failed initialization run by trusted code does not drop the pending initialization that "
            "replaced it while it ran", \trustedReplacedInInitTest());
        foreach string kind in (ThreadKinds) {
            foreach string what in (("getScheme", "getLoadAll")) {
                addPartCase(1, kind + ": the host's schemes that a sandbox's " + what + "() on a thread of its own "
                    "initialized stay registered when the thread ends with an exception",
                    bindCase(\threadDeathTest(), kind, what));
            }
        }
        foreach string kind in (ThreadKinds) {
            # code restricted from process control cannot parse the calls
            if (kind == "sandbox+po-no-proc" || kind == "po-no-proc-only") {
                continue;
            }
            foreach string what in (TxCalls) {
                addPartCase(1, kind + ": sandboxed code that calls " + what + " does not reach the rollback of the "
                    "host's registrations on the thread", bindCase(\sandboxTransactionTest(), kind, what));
            }
            # the code of a sandbox that trusts its code is not restricted (see sandboxAddTest())
            if (kind != "uncontrolled" && kind != "code-safety") {
                addPartCase(1, kind + ": a rollback closure of sandboxed code that a function of the host adds on the "
                    "host's thread is not recorded", bindCase(\sandboxAddTest(), kind, "through"));
            }
            foreach string mode in (("later registrations", "host rollback")) {
                addPartCase(1, kind + ": sandboxed code leaves no scope of rollback closures open on the host's "
                    "thread (" + mode + ")", bindCase(\staleScopeTest(), kind, mode));
            }
            addPartCase(1, kind + ": the host's initialization run for a sandboxed lookup reaches only the rollback "
                "closures of its own run, and sandboxed code that it calls reaches none",
                bindCase(\initScopeTest(), kind));
        }
        foreach string kind in (ThreadKinds) {
            # also the code restricted from process control, without a sandbox too (it calls no savepoint)
            addPartCase(1, kind + ": a rollback closure that restricted code adds on the host's thread is not "
                "recorded", bindCase(\sandboxAddTest(), kind, "direct"));
        }
        foreach string kind in (ThreadKinds) {
            addPartCase(1, kind + ": the host's initialization run for a lookup on a thread of the caller's own "
                "opens a savepoint of its own only if no sandbox governs the caller (a documented limit)",
                bindCase(\initSavepointOwnThreadTest(), kind));
        }
        foreach string kind in (("po-no-proc-only", "default")) {
            addPartCase(1, kind + ": the host's scheme that a lookup through a function of the host on a thread of "
                "the caller's own initialized stays registered when the thread ends with an exception",
                bindCase(\hostFunctionThreadDeathTest(), kind));
        }
        foreach string kind in (("trusted", "po-no-proc-only")) {
            foreach string how in (("commit", "rollback")) {
                addPartCase(1, kind + ": the host's scheme that a lookup outside a module load initialized, on a "
                    "thread that opened and ended (" + how + ") a savepoint before, stays registered when the thread "
                    "ends with an exception", bindCase(\endedSavepointThreadDeathTest(), kind, how));
            }
        }
        foreach string kind in (ThreadKinds) {
            foreach string how in (("cancel", "interrupt")) {
                # code restricted only by its parse options has no sandbox to interrupt
                if (how == "interrupt" && kind == "po-no-proc-only") {
                    continue;
                }
                foreach string thread in (("own thread", "host thread")) {
                    addPartCase(1, sprintf("%s: a %s that arrives after the host's pending initialization registered "
                        "its scheme leaves no closure of the registration on the caller's thread (%s)", kind,
                        how == "cancel" ? "cancellation" : "sandbox interrupt", thread),
                        bindCase(\signalAfterRegistrationTest(), kind, how, thread));
                }
            }
        }
        addPartCase(2, "a lookup whose initialization is cancelled takes the lock of the registry again",
            \cancelledInitTest());
        addPartCase(2, "a lookup of a scheme from its own initialization does not run it again",
            \ownLookupInInitTest());
        addPartCase(2, "a lookup of a scheme whose initialization another thread runs gets the registered scheme",
            \concurrentLookupTest());
        foreach string who in (("trusted", "default")) {
            foreach string what in (("getScheme", "getSchemeEx", "getLoadAll")) {
                foreach string change in (("deregistered", "registered as pending again")) {
                    addPartCase(2, who + ": a scheme that the host " + change + " while its initialization ran for a "
                        + what + "() is not registered again by the initialization",
                        bindCase(\hostChangedInRunTest(), who, what, change));
                }
            }
            foreach string how in (("registerPendingScheme", "scheme_loader")) {
                addPartCase(2, who + ": the initialization of a scheme that the host deregistered while it ran "
                    "does not register it with " + how, bindCase(\endedRunRegistrationTest(), who, how));
            }
        }
        addPartCase(2, "a thread registers a scheme as any other after the run of its initialization on the thread",
            \threadAfterRunTest());
        foreach string who in (("trusted", "default")) {
            foreach string what in (("getScheme", "getLoadAll")) {
                addPartCase(2, who + ": an initialization that registers itself as pending again runs once per "
                    + what + "()", bindCase(\selfRependTest(), who, what));
            }
            addPartCase(2, who + ": a lookup follows one replacement of the scheme by another thread, not two",
                bindCase(\twoReplacementsTest(), who));
        }
        foreach string who in (("trusted", "default")) {
            foreach string what in (("getScheme", "getLoadAll")) {
                addPartCase(2, who + ": an initialization that returns without registering its scheme "
                    + (who == "trusted" ? "is consumed by a " : "stays pending after a ") + what + "()",
                    bindCase(\unregisteredInitTest(), who, what));
            }
        }
        addPartCase(2, "default: an initialization that returns without registering its scheme when the sandbox "
            "refuses its optional module stays pending for the host", \optionalModuleInitTest());
        addPartCase(2, "the lookup of a sandbox whose scheme loader is cancelled takes the lock of the registry again",
            \cancelledLoaderTest());
        addPartCase(2, "a lookup that waits for an initialization that waits for a lock that the lookup's thread holds "
            "raises THREAD-DEADLOCK", \userLockDeadlockTest());
        foreach string who in (("trusted", "default")) {
            addPartCase(2, who + ": an initialization that registers, deregisters and registers its scheme again "
                "leaves it registered", bindCase(\reregisterInInitTest(), who));
        }
        addPartCase(2, "the rollback of a failed module initialization in an initialization that a lookup runs with "
            "the lock of the registry held removes the module's scheme", \rollbackUnderLockTest());
        foreach string how in (("interrupt", "wall time limit")) {
            foreach string what in (("getScheme", "getLoadAll")) {
                addPartCase(2, "default: the sandbox's " + how + " ends the host's initialization that its " + what
                    + "() runs while another thread holds the lock of the registry, and the scheme stays pending",
                    bindCase(\interruptInInitTest(), how, what));
            }
        }
        foreach string who in (("trusted", "default")) {
            addPartCase(2, who + ": a deregistration that the host makes on another thread after the initialization "
                "registered its scheme stands", bindCase(\hostChangeAfterOwnChangeTest(), who));
        }
        foreach string what in (("getScheme", "getLoadAll")) {
            addPartCase(2, "a " + what + "() whose taking of the lock of the registry after the initialization raises "
                "THREAD-DEADLOCK changes nothing without the lock, and the next lookup runs the initialization again",
                bindCase(\relockDeadlockTest(), what));
        }
        foreach string who in (("trusted", "default")) {
            foreach string how in (("deregisterScheme", "rollback")) {
                addPartCase(2, who + ": a " + how + " that the initialization makes after the host deregistered and "
                    "registered the scheme on another thread leaves the host's registration, and the host's thread "
                    "changes the scheme as any thread after the run", bindCase(\endedDeregisterTest(), who, how));
            }
        }
        addPartCase(2, "a rollback of the initialization's registration that runs after the run has ended leaves the "
            "registration that the host made while the initialization ran", sub () { lateRollbackTest(True); });
        addPartCase(2, "a rollback of the initialization's registration that runs after the run has ended removes the "
            "registration when the scheme was not changed meanwhile", sub () { lateRollbackTest(False); });
        addPartCase(2, "a rollback of a registration that the host deregistered leaves the run of the pending "
            "initialization that the host registered afterwards", \staleRollbackTest());
        set_return_value(main());
    }

    #! Adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! every kind: getLoadAll() runs the host's initialization, which registers the scheme for every caller
    loadAllKeepsSchemeTest(string kind) {
        string scheme = registerPending(kind);
        hash<auto> res = invoke(kind, "getLoadAll", scheme);
        assertEq({"ok": True, "val": True}, res, kind + ": the sandboxed getLoadAll() returns the scheme");
        checkRegistered(kind, scheme);
    }

    #! every sandboxed kind: an initialization that fails for the sandbox stays pending for the host, and the other
    #! one of the same call, registered after it, is registered
    loadAllFailedInitKeptTest(string kind) {
        string failing = registerPending(kind + "-fail", True);
        string other = registerPending(kind + "-ok");
        hash<auto> res = invoke(kind, "getLoadAll", other);
        assertEq(False, res.ok, kind + ": the sandboxed getLoadAll() fails");
        assertEq("TEST-SANDBOX-INIT", res.err, kind + ": the initialization's exception is raised");
        checkPending(kind, failing);
        assertTrue(inlist(other, ConnectionSchemeCache::listSchemes()),
            kind + ": the other initialization of the call registered its scheme");
        checkRegistered(kind, other);
        checkRegistered(kind, failing);
    }

    #! every sandboxed kind: a lookup whose initialization fails for the sandbox leaves the scheme pending
    lookupFailedInitKeptTest(string kind, string what) {
        string label = kind + " " + what;
        string scheme = registerPending(label, True);
        hash<auto> res = invoke(kind, what, scheme);
        assertEq(False, res.ok, label + ": the sandboxed lookup fails");
        assertEq("TEST-SANDBOX-INIT", res.err, label + ": the initialization's exception is raised");
        checkPending(label, scheme);
        checkRegistered(label, scheme);
    }

    #! every sandboxed kind: a failed initialization that is put back is no change of the registry: its revision is
    #! unchanged, a snapshot of the registry taken before stays valid, and a sandbox that fails it again and again
    #! does not advance it either (qore#9062)
    failedInitRevisionTest(string kind, string what) {
        string label = kind + " " + what + " revision";
        string scheme = registerPending(label, True);
        int revision = ConnectionSchemeCache::getRegistryRevision();
        for (int i = 0; i < 3; ++i) {
            hash<auto> res = invoke(kind, what, scheme);
            assertEq("TEST-SANDBOX-INIT", res.err, label + ": the initialization's exception is raised");
        }
        assertEq(3, init_runs{scheme}, label + ": each lookup runs the initialization again");
        assertEq(revision, ConnectionSchemeCache::getRegistryRevision(), label + ": the revision is unchanged");
        assertEq("published", ConnectionSchemeCache::publishStableRegistrySnapshot(revision,
            string sub () { return "published"; }), label + ": a snapshot taken before is still valid");
        checkPending(label, scheme);
        checkRegistered(label, scheme);
    }

    #! every sandboxed kind: the host changes the scheme in the initialization that a sandboxed lookup runs, and then
    #! the initialization fails for the sandbox: the change is kept, and the initialization is not put back
    changedInInitTest(string kind, string what, string change) {
        string label = kind + " " + what + " " + change;
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        code change_code;
        switch (change) {
            case "deregistered":
                change_code = sub (string s) { ConnectionSchemeCache::deregisterScheme(s); };
                break;
            case "registered":
                change_code = sub (string s) { ConnectionSchemeCache::registerScheme(s, info); };
                break;
            case "registered as pending again":
                change_code = sub (string s) {
                    ConnectionSchemeCache::registerPendingScheme(s, sub () {
                        pending_again_ran{s} = True;
                        ConnectionSchemeCache::registerScheme(s, info);
                    });
                };
                break;
        }
        string scheme = registerPending(label, True, NOTHING, change_code);
        hash<auto> res = invoke(kind, what, scheme);
        assertEq("TEST-SANDBOX-INIT", res.err, label + ": the initialization's exception is raised");
        assertEq(NOTHING, init_errors{scheme}, label + ": the host's change was made");
        switch (change) {
            case "deregistered":
                assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
                    label + ": the scheme stays removed");
                break;
            case "registered":
                assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the scheme is registered");
                checkRegistered(label, scheme);
                assertEq(1, init_runs{scheme}, label + ": the failed initialization is not pending");
                break;
            case "registered as pending again":
                checkPending(label, scheme);
                checkRegistered(label, scheme);
                assertTrue(pending_again_ran{scheme}, label + ": the new initialization is the pending one");
                assertEq(1, init_runs{scheme}, label + ": the failed initialization is not pending");
                break;
        }
    }

    #! registers a pending scheme whose initialization reads this file, and then changes a variable that it captured,
    #! which its registration marks; it records both in @ref probe_res (a member, which a registration does not mark)
    private string registerAuthorityProbe(string label) {
        string path = get_script_path();
        *bool captured;
        string scheme;
        scheme = registerPending(label, NOTHING, NOTHING, sub (string s) {
            try {
                ReadOnlyFile f(path);
                probe_res{s}.read = "read";
            } catch (hash<ExceptionInfo> ex) {
                probe_res{s}.read = ex.err;
            }
            try {
                captured = True;
                probe_res{s}.captured = captured;
            } catch (hash<ExceptionInfo> ex) {
                probe_res{s}.captured = ex.err;
            }
        });
        return scheme;
    }

    #! the host's initialization that a sandboxed lookup runs under an isolation domain, with the authority of the
    #! host, calls the sandbox, whose lookup runs the host's initialization of another scheme: that one runs as it is
    #! called, governed by the domain: stricter, never looser (qore#8245, qore#9620)
    nestedDomainInitTest() {
        string label = "nested domain init";
        Program sp = makeProgram("isolation-domain");
        string inner = registerAuthorityProbe(label + " inner");
        *hash<auto> outer_res;
        string outer = registerPending(label + " outer", NOTHING, NOTHING, sub (string s) {
            try {
                outer_res = {"ok": True, "val": sp.callFunction("call", "getScheme", inner)};
            } catch (hash<ExceptionInfo> ex) {
                outer_res = {"ok": False, "err": ex.err, "desc": ex.desc};
            }
        });
        hash<auto> res = invoke("isolation-domain", "getScheme", outer);
        assertEq({"ok": True, "val": True}, res, label + ": the sandboxed lookup runs the host's initialization");
        assertEq(NOTHING, init_errors{outer}, label + ": the outer initialization raises no error");
        assertEq({"ok": True, "val": True}, outer_res, label + ": the sandbox's lookup in the initialization runs the "
            "host's initialization of the other scheme");
        assertEq(1, init_runs{inner}, label + ": the inner initialization ran once");
        assertEq("FILESYSTEM-ACCESS-DENIED", probe_res{inner}.read, label + ": the policy of the sandbox governs the "
            "inner initialization");
        assertEq("SANDBOX-REGISTRATION-ERROR", probe_res{inner}.captured, label + ": the inner initialization cannot "
            "change the variable that it captured");
        checkRegistered(label + " outer", outer);
        checkRegistered(label + " inner", inner);
    }

    #! returns the initialization of a pending scheme of the host that reports what it can do in an exception
    /** It reads this file and changes a variable that it captured, which its registration marks, and registers the
        scheme; then it raises \c TEST-AUTHORITY-PROBE, whose description gives, separated by \c "|": \c read
        (\c "read" or the error of the read), \c captured (\c "changed" or the error), \c governed
        (SandboxManager::isGoverned()) and \c domain (the caller's isolation domain, \c "none", or the error of its
        resolution); see probeReport().  It changes nothing
        in the test object, as a registration by code that a sandbox governs marks every object that the closure
        captures (qore#9620)
    */
    private code authorityProbeInit(string scheme) {
        string path = get_script_path();
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        *bool captured;
        return sub () {
            hash<auto> h;
            try {
                ReadOnlyFile f(path);
                h.read = "read";
            } catch (hash<ExceptionInfo> ex) {
                h.read = ex.err;
            }
            try {
                captured = True;
                h.captured = "changed";
            } catch (hash<ExceptionInfo> ex) {
                h.captured = ex.err;
            }
            h.governed = SandboxManager::isGoverned();
            try {
                h.domain = SandboxManager::getCallerIsolationDomain() ?? "none";
            } catch (hash<ExceptionInfo> ex) {
                h.domain = ex.err;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
            throw "TEST-AUTHORITY-PROBE", sprintf("%s|%s|%s|%s", h.read, h.captured, h.governed ? "governed" : "-",
                h.domain);
        };
    }

    #! returns a new scheme name of this test
    private string newScheme(string label) {
        return prefix + (++seq) + "-" + (label =~ s/[^a-z0-9]+/-/g);
    }

    #! returns the report of authorityProbeInit() from the result of a lookup
    private hash<auto> probeReport(string label, hash<auto> res) {
        assertEq("TEST-AUTHORITY-PROBE", res.err, label + ": the lookup runs the initialization");
        if (res.err != "TEST-AUTHORITY-PROBE") {
            return {};
        }
        list<string> l = res.desc.split("|");
        return {"read": l[0], "captured": l[1], "governed": l[2] == "governed", "domain": l[3]};
    }

    #! checks that the initialization of authorityProbeInit() ran governed by the sandbox of the lookup: the policy of
    #! the sandbox refused its read of a file and it could not change the variable that it captured; the scheme that it
    #! registered is the host's
    private checkGovernedProbe(string label, string scheme, hash<auto> res) {
        hash<auto> h = probeReport(label, res);
        assertEq("FILESYSTEM-ACCESS-DENIED", h.read, label + ": the policy of the sandbox governs the initialization");
        assertEq("SANDBOX-REGISTRATION-ERROR", h.captured, label + ": the initialization cannot change the variable "
            "that it captured");
        assertTrue(h.governed, label + ": a sandbox's policy applies to the initialization");
        checkRegistered(label, scheme);
    }

    #! code that a sandbox governs registers the initialization of a pending scheme that is the host's closure, which
    #! #7838 allows a trusted sandbox; a lookup under an isolation domain runs it governed by the domain, as before
    #! qore#9620: sandboxed code cannot choose which code of the host runs with the authority of the host (qore#9620)
    governedRegistrantInitTest(string registrant) {
        string label = registrant + " governed registrant";
        string scheme = newScheme(label);
        code init = authorityProbeInit(scheme);
        Program rp = makeProgram(registrant == "code-safety" ? registrant : "uncontrolled", NOTHING,
            RegistrantSource);
        registerGoverned(registrant, rp, scheme, init);
        assertTrue(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()), label + ": pending");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": not registered yet");

        checkGovernedProbe(label, scheme, invoke("isolation-domain", "getScheme", scheme));

        # the same for each way that a tenant makes the lookup (qore#9620)
        foreach string kind in (DomainKinds) {
            foreach string way in (LookupWays) {
                string l = sprintf("%s %s %s", label, kind, way);
                string s = newScheme(l);
                registerGoverned(registrant, rp, s, authorityProbeInit(s));
                checkGovernedProbe(l, s, domainLookup(makeDomainProgram(kind), way, s));
            }
        }
    }

    #! the host's initialization of a scheme lets the code of a trusted sandbox register an initialization of the host
    #! for the same scheme again, on the same thread (qore#9620)
    /** - run by a tenant's lookup, the registration is refused, as the tenant is restricted, and the host's
          initialization stays pending
        - run by the host's lookup, the registration replaces the host's while that runs, and a later lookup of a tenant
          runs it governed by the domain
    */
    registeredAgainInRunTest() {
        string label = "registered again in run";
        string scheme = newScheme(label);
        code again = authorityProbeInit(scheme);
        Program rp = makeProgram("uncontrolled", NOTHING, RegistrantSource);
        list<string> reg_res = ();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            try {
                rp.callFunction("register_pending", scheme, again);
                reg_res += "ok";
            } catch (hash<ExceptionInfo> ex) {
                reg_res += ex.err;
            }
        });

        assertEq({"ok": True, "val": False}, domainLookup(makeDomainProgram("isolation-domain"), "program", scheme),
            label + ": the tenant's lookup finds no scheme");
        assertEq(("DATA-PROVIDER-REGISTRATION-DENIED",), reg_res, label + ": refused in the tenant's lookup");
        checkPending(label + " tenant", scheme);

        assertNothing(ConnectionSchemeCache::getScheme(scheme), label + ": the host's lookup finds no scheme");
        assertEq(("DATA-PROVIDER-REGISTRATION-DENIED", "ok"), reg_res, label + ": registered in the host's lookup");
        checkPending(label + " host", scheme);

        checkGovernedProbe(label, scheme, domainLookup(makeDomainProgram("workspace"), "program", scheme));
        assertEq(2, reg_res.size(), label + ": the last lookup runs the new initialization");
    }

    #! registers the initialization of a pending scheme through code that a sandbox governs (see
    #! @ref GovernedRegistrants)
    private registerGoverned(string registrant, Program rp, string scheme, code init) {
        switch (registrant) {
            case "uncontrolled-host-call":
                rp.callFunction("call_register", sub (string s, code i) {
                    ConnectionSchemeCache::registerPendingScheme(s, i);
                }, scheme, init);
                break;
            case "uncontrolled-closure": {
                code reg = rp.callFunction("make_register");
                reg(scheme, init);
                break;
            }
            case "uncontrolled-object": {
                object reg = rp.callFunction("make_registrant");
                reg.register(scheme, init);
                break;
            }
            default:
                rp.callFunction("register_pending", scheme, init);
                break;
        }
    }

    #! a scheme that the host registers after code of a trusted sandbox did, and the other way round: only the
    #! registration that is pending decides, and neither can take the place of the other while it is (qore#9620)
    registrantOrderTest() {
        Program rp = makeProgram("uncontrolled", NOTHING, RegistrantSource);
        foreach bool host_last in ((True, False)) {
            string label = host_last ? "host after sandbox" : "sandbox after host";
            string scheme = newScheme(label);
            code host_reg = sub () {
                ConnectionSchemeCache::registerPendingScheme(scheme, authorityProbeInit(scheme));
            };
            code governed_reg = sub () {
                registerGoverned("uncontrolled", rp, scheme, authorityProbeInit(scheme));
            };
            code first = host_last ? governed_reg : host_reg;
            code last = host_last ? host_reg : governed_reg;
            first();
            assertThrows("SCHEMA-ERROR", last, NOTHING, label + ": the scheme is pending");
            ConnectionSchemeCache::deregisterScheme(scheme);
            last();
            hash<auto> res = domainLookup(makeDomainProgram("workspace"), "program", scheme);
            if (host_last) {
                hash<auto> h = probeReport(label, res);
                assertEq("read", h.read, label);
                assertEq("changed", h.captured, label);
                checkRegistered(label, scheme);
            } else {
                checkGovernedProbe(label, scheme, res);
            }
        }
    }

    #! the host's initialization, which a lookup under an isolation domain runs with the authority of the host,
    #! registers the initialization of another pending scheme: a sandbox governs the code that registers it (through
    #! the policy barrier, also for an uncontrolled sandbox with an isolation domain where isRestricted() is False), so
    #! a later lookup under the isolation domain runs that one governed by the domain (qore#9620)
    barrierRegistrantInitTest(string kind) {
        string label = kind + " barrier registrant";
        string inner = newScheme(label + " inner");
        code inner_init = authorityProbeInit(inner);
        *hash<auto> reg_res;
        string outer = registerPending(label + " outer", NOTHING, NOTHING, sub (string s) {
            try {
                ConnectionSchemeCache::registerPendingScheme(inner, inner_init);
                reg_res = {"ok": True};
            } catch (hash<ExceptionInfo> ex) {
                reg_res = {"ok": False, "err": ex.err, "desc": ex.desc};
            }
        });
        hash<auto> res = invoke(kind, "getScheme", outer);
        assertEq({"ok": True, "val": True}, res, label + ": the lookup runs the host's initialization");
        assertEq({"ok": True}, reg_res, label + ": the host's initialization registers the other pending scheme");
        checkRegistered(label + " outer", outer);
        assertTrue(inlist(inner, ConnectionSchemeCache::listAllSchemeNames()), label + ": the other scheme is pending");
        assertFalse(inlist(inner, ConnectionSchemeCache::listSchemes()), label + ": not registered yet");

        checkGovernedProbe(label + " inner", inner, invoke("isolation-domain", "getScheme", inner));
    }

    #! an object of the host that a call of one tenant created (its provenance), called by another tenant, looks up a
    #! pending scheme of the host: the sandboxes of both tenants govern the lookup together, so it belongs to no
    #! isolation domain (\c SANDBOX-ISOLATION-ERROR) and the host's initialization runs governed by them, as before
    #! qore#9620 (fails closed)
    mixedTenantInitTest() {
        string label = "mixed tenants";
        Program a = makeProgram("isolation-domain", NOTHING, RegistrantSource);
        SandboxManager bsm();
        bsm.setIsolationDomain("pend9620-other-tenant");
        Program b = makeProgram("default", bsm, RegistrantSource);
        object o = a.callFunction("make", object sub () { return new PendingSchemeLookup(); });

        assertEq("pend9062-tenant", a.callFunction("call_domain", o), label + ": the object's tenant has its domain");
        assertEq("SANDBOX-ISOLATION-ERROR", b.callFunction("call_domain", o), label + ": the object called by another "
            "tenant belongs to no isolation domain");

        string scheme = newScheme(label);
        ConnectionSchemeCache::registerPendingScheme(scheme, authorityProbeInit(scheme));
        *hash<auto> res;
        try {
            res = {"ok": True, "val": b.callFunction("call_obj", o, scheme)};
        } catch (hash<ExceptionInfo> ex) {
            res = {"ok": False, "err": ex.err, "desc": ex.desc};
        }
        hash<auto> h = probeReport(label, res);
        assertEq("SANDBOX-ISOLATION-ERROR", h.domain, label + ": the initialization runs for code of no tenant");
        checkGovernedProbe(label, scheme, res);
    }

    #! every kind with an isolation domain: the host's initialization has the authority of the host for a lookup that
    #! the sandbox's code makes itself, and for one of a closure and an object that it created, which the host calls:
    #! the tenant gives nothing but the name of the scheme (qore#9620)
    domainLookupTest(string kind, string way) {
        string label = kind + " " + way;
        string scheme = registerAuthorityProbe(label);
        hash<auto> res = domainLookup(makeDomainProgram(kind), way, scheme);
        assertEq({"ok": True, "val": True}, res, label + ": the lookup runs the host's initialization");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertEq(NOTHING, init_errors{scheme}, label + ": the initialization raises no error");
        assertEq("read", probe_res{scheme}.read, label + ": the initialization has the authority of the host");
        assertEq(True, probe_res{scheme}.captured, label + ": the initialization changes the variable that it "
            "captured");
        checkRegistered(label, scheme);
    }

    #! every kind with an isolation domain: each lookup gets the exception of the host's initialization, the same as
    #! the host's own lookup, and the scheme stays pending for the host (qore#9620)
    domainFailedInitTest(string kind) {
        string label = kind + " failed init";
        Program sp = makeDomainProgram(kind);
        string scheme = registerPending(label, NOTHING, True);
        foreach string way in (LookupWays) {
            assertEq({"ok": False, "err": "TEST-HOST-INIT", "desc": scheme}, domainLookup(sp, way, scheme),
                label + " " + way);
            checkPending(label + " " + way, scheme);
        }
        assertEq(LookupWays.size(), init_runs{scheme}, label + ": each lookup runs the initialization again");
        assertThrows("TEST-HOST-INIT", scheme, \ConnectionSchemeCache::getScheme(), scheme);
    }

    #! every kind with an isolation domain: an interrupt and a limit of the sandbox end the host's initialization,
    #! which keeps the interrupts and limits of the caller; the scheme is pending or registered after that, and the
    #! host's lookup works (qore#9620)
    domainInterruptTest(string kind, string how, string left) {
        string label = sprintf("%s %s %s", kind, how, left);
        bool registered = left == "registered";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        SandboxManager sm();
        Program sp = makeDomainProgram(kind, sm);
        string scheme = newScheme(label);
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            if (init_runs{scheme} == 1) {
                if (registered) {
                    ConnectionSchemeCache::registerScheme(scheme, info);
                }
                if (how == "interrupt") {
                    interrupt_manager.requestInterrupt();
                }
                # ends with the interrupt; bounded, so that an initialization that is not interrupted fails the row
                date limit = now_us() + 30s;
                while (now_us() < limit) {
                }
                init_errors{scheme} = "not interrupted";
            }
            if (!registered) {
                ConnectionSchemeCache::registerScheme(scheme, info);
            }
        });
        if (how == "interrupt") {
            interrupt_manager = sm;
        } else {
            sm.setWallTimeLimit(500);
        }
        on_exit remove interrupt_manager;
        hash<auto> res = domainLookup(sp, "program", scheme);
        assertEq(False, res.ok, label + ": the lookup fails");
        assertEq(NOTHING, init_errors{scheme}, label + ": the initialization is interrupted");
        if (registered) {
            assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": registered");
        } else {
            checkPending(label, scheme);
        }
        checkRegistered(label, scheme);
    }

    #! the host's initialization, which a lookup under an isolation domain runs, calls an object of the sandbox: its
    #! method is governed by the sandbox, also with the initialization's authority below it (qore#9620)
    domainCallbackTest() {
        string path = get_script_path();
        # the code of a workspace cannot name the file classes at all
        foreach string kind in (select DomainKinds, $1 != "workspace") {
            string label = kind + " callback";
            Program sp = makeDomainProgram(kind, NOTHING, "
class SandboxReader {
    string read(string path) {
        try {
            ReadOnlyFile f(path);
            return \"read\";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
}
object sub make_reader() {
    return new SandboxReader();
}
");
            # taken by the initialization when it runs: one that reaches an object of the sandbox is not registered
            RestrictedHolder::obj = sp.callFunction("make_reader");
            on_exit remove RestrictedHolder::obj;
            string scheme = registerPending(label, NOTHING, NOTHING, sub (string s) {
                probe_res{s}.read = RestrictedHolder::obj.read(path);
            });
            hash<auto> res = domainLookup(sp, "program", scheme);
            assertEq({"ok": True, "val": True}, res, label + ": the lookup runs the host's initialization");
            assertEq(NOTHING, init_errors{scheme}, label + ": no error");
            assertEq("FILESYSTEM-ACCESS-DENIED", probe_res{scheme}.read, label + ": the sandbox governs its object");
            checkRegistered(label, scheme);
        }
    }

    #! makes a lookup with code of a sandbox with an isolation domain (see @ref LookupWays)
    private hash<auto> domainLookup(Program sp, string way, string scheme) {
        try {
            auto v;
            switch (way) {
                case "closure": {
                    code cb = sp.callFunction("make_cb", "getScheme", scheme);
                    v = cb();
                    break;
                }
                case "object": {
                    object o = sp.callFunction("make_lookup");
                    v = o.look("getScheme", scheme);
                    break;
                }
                default:
                    v = sp.callFunction("call", "getScheme", scheme);
                    break;
            }
            return {"ok": True, "val": v};
        } catch (hash<ExceptionInfo> ex) {
            return {"ok": False, "err": ex.err, "desc": ex.desc};
        }
    }

    #! returns a Program with the code of a tenant (see @ref DomainKinds)
    private Program makeDomainProgram(string kind, *SandboxManager given, *string extra) {
        SandboxManager sm = given ?? new SandboxManager();
        sm.setIsolationDomain("pend9620-tenant");
        int po = PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES;
        switch (kind) {
            case "isolation-domain+po-no-uncontrolled":
                po |= PO_NO_UNCONTROLLED_APIS;
                break;
            case "workspace":
                po = WorkspaceOptions;
                sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
                sm.setRawDatasourcePolicy(False);
                sm.setFilesystemDefaultPolicy(False);
                sm.setNetworkDefaultPolicy(True);
                sm.blockPrivateNetworks();
                break;
        }
        Program sp(po | PO_NO_CHILD_PO_RESTRICTIONS);
        sp.setSandboxManager(sm);
        sp.loadModule("ConnectionProvider");
        if (kind == "workspace") {
            sp.setParseOptions(PO_NO_MODULES);
            sp.disableParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
        }
        sp.parse(LookupSource + extra, "tenant-" + kind);
        return sp;
    }

    #! the sandboxed kinds of TrustedInitKinds: the host's initialization that a sandboxed lookup runs on the caller's
    #! own thread changes a variable that it captured, which its registration marks, and reads a file that the
    #! policy of the sandbox refuses only with the authority of the host, which it has under an isolation domain
    #! (qore#9620)
    hostAuthorityInitTest(string kind) {
        string label = kind + " host authority";
        string path = get_script_path();
        # set by the host's initialization
        *bool captured_set;
        *string read_res;
        string scheme = registerPending(label, NOTHING, NOTHING, sub (string s) {
            captured_set = True;
            try {
                ReadOnlyFile f(path);
                read_res = "read";
            } catch (hash<ExceptionInfo> ex) {
                read_res = ex.err;
            }
        });

        hash<auto> res = invoke(kind, "getScheme", scheme);
        assertEq({"ok": True, "val": True}, res, label + ": the sandboxed lookup runs the host's initialization");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertEq(NOTHING, init_errors{scheme}, label + ": the initialization raises no error");
        assertTrue(captured_set, label + ": the initialization changes the variable that it captured");
        if (kind == "isolation-domain") {
            assertEq("read", read_res, label + ": the initialization has the authority of the host");
        } else {
            assertEq("FILESYSTEM-ACCESS-DENIED", read_res, label + ": the policy of the sandbox governs the "
                "initialization");
        }
        checkRegistered(label, scheme);
    }

    #! the sandboxed kinds of TrustedInitKinds: the host's initialization, which a sandboxed lookup runs as the trusted
    #! initialization of the host, registers two pending schemes: one whose initialization reaches an object that code
    #! restricted only by parse options created, and one that reaches nothing of it; both are registered, as such
    #! restrictions refuse nothing without a sandbox (qore#8245)
    trustedInitReachesRestrictedTest(string kind) {
        string label = kind + " trusted init";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        # an object that restricted code created, of a class that it declared, which holds only data; the host's
        # initialization takes it when it runs, so that only the initialization that it registers reaches it
        Program rp(PO_NEW_STYLE | PO_NO_TERMINAL_IO);
        rp.parse("class RestrictedBox { public { int n = 1; } }\nobject sub make() { return new RestrictedBox(); }\n",
            "restricted-box");
        RestrictedHolder::program = rp;
        RestrictedHolder::obj = rp.callFunction("make");
        on_exit {
            remove RestrictedHolder::obj;
            remove RestrictedHolder::program;
        }

        string reaching = prefix + (++seq) + "-reaches-restricted";
        string clean = prefix + (++seq) + "-clean";
        # set by the host's initialization, which the lookup of a sandbox with an isolation domain runs with the
        # authority of the host (qore#9620)
        *string reaching_err;
        string scheme = registerPending(label, NOTHING, NOTHING, sub (string s) {
            object restricted_obj = RestrictedHolder::obj;
            try {
                ConnectionSchemeCache::registerPendingScheme(reaching, sub () {
                    if (restricted_obj.n != 1) {
                        throw "TEST-ERROR", "unexpected restricted object";
                    }
                    ConnectionSchemeCache::registerScheme(reaching, info);
                });
            } catch (hash<ExceptionInfo> ex) {
                reaching_err = ex.err;
            }
            ConnectionSchemeCache::registerPendingScheme(clean, sub () {
                ConnectionSchemeCache::registerScheme(clean, info);
            });
        });

        hash<auto> res = invoke(kind, "getScheme", scheme);
        assertEq({"ok": True, "val": True}, res, label + ": the sandboxed lookup runs the host's initialization");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertEq(NOTHING, reaching_err,
            label + ": the pending initialization that reaches the restricted object is accepted");
        assertEq(NOTHING, init_errors{scheme}, label + ": the host's initialization did not fail");
        checkPending(label + " reaching", reaching);
        checkRegistered(label + " reaching", reaching);
        checkPending(label + " clean", clean);
        checkRegistered(label + " clean", clean);
        checkRegistered(label, scheme);
    }

    #! a sandboxed getLoadAll() with two initializations that fail for it raises the first one's exception, and keeps
    #! both pending
    sandboxedFirstExceptionTest() {
        # the pending schemes that the failed rows of a broken registry left behind would run first
        resolveLeftovers();
        string first = registerPending("first-exception-1", True);
        string second = registerPending("first-exception-2", True);
        hash<auto> res = invoke("default", "getLoadAll", first);
        assertEq("TEST-SANDBOX-INIT", res.err, "the initialization's exception is raised");
        assertEq(first, res.desc, "the first initialization's exception is raised");
        assertEq(1, init_runs{second}, "the second initialization ran too");
        checkPending("first exception 1", first);
        checkPending("first exception 2", second);
        checkRegistered("first exception 1", first);
        checkRegistered("first exception 2", second);
    }

    #! trusted code: the first exception of a failed initialization is raised, the others are registered, and the
    #! failed one is not kept, as before
    trustedFailedInitTest() {
        string failing = registerPending("trusted-fail", False, True);
        string other1 = registerPending("trusted-ok1");
        string failing2 = registerPending("trusted-fail2", False, True);
        string other2 = registerPending("trusted-ok2");
        assertThrows("TEST-HOST-INIT", failing, \ConnectionSchemeCache::getLoadAll());
        assertEq(1, init_runs{failing2}, "trusted: the second failing initialization ran too");
        assertFalse(inlist(failing2, ConnectionSchemeCache::listAllSchemeNames()),
            "trusted: the second failed initialization of trusted code is not kept");
        assertTrue(inlist(other1, ConnectionSchemeCache::listSchemes()), "trusted: the other scheme is registered");
        assertTrue(inlist(other2, ConnectionSchemeCache::listSchemes()), "trusted: the other scheme is registered");
        assertFalse(inlist(failing, ConnectionSchemeCache::listAllSchemeNames()),
            "trusted: the failed initialization of trusted code is not kept");

        # a trusted lookup does not keep its failed initialization either
        failing = registerPending("trusted-fail-lookup", False, True);
        int rev = ConnectionSchemeCache::getRegistryRevision();
        assertThrows("TEST-HOST-INIT", \ConnectionSchemeCache::getScheme(), failing);
        assertTrue(ConnectionSchemeCache::getRegistryRevision() > rev,
            "trusted lookup: consuming the failed initialization advances the revision");
        assertFalse(inlist(failing, ConnectionSchemeCache::listAllSchemeNames()),
            "trusted lookup: the failed initialization of trusted code is not kept");
    }

    #! the initialization of a pending scheme runs without the lock of the registry: another thread sees the scheme
    #! pending and the revision unchanged while it runs, and a failure for a sandbox leaves both so
    runningVisibleTest(string kind) {
        string label = kind + " running";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        int rev = ConnectionSchemeCache::getRegistryRevision();
        string scheme = prefix + (++seq) + "-running-" + kind;
        # what another thread sees while the initialization runs
        hash<auto> seen;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            Queue q();
            # another thread: it would block on the lock of the registry if the initialization held it
            background sub () {
                try {
                    q.push({
                        "names": ConnectionSchemeCache::listAllSchemeNames(),
                        "registered": ConnectionSchemeCache::listSchemes(),
                        "revision": ConnectionSchemeCache::getRegistryRevision(),
                        "snapshot": ConnectionSchemeCache::publishStableRegistrySnapshot(rev,
                            string sub () { return "published"; }),
                    });
                } catch (hash<ExceptionInfo> ex) {
                    q.push({"err": ex.err});
                }
            }();
            # bounded: the other thread waits until the initialization ends if it holds the lock of the registry
            try {
                seen = q.get(30s);
            } catch (hash<ExceptionInfo> ex) {
                seen = {"err": ex.err};
            }
            if (SandboxManager::isSandboxed()) {
                throw "TEST-SANDBOX-INIT", scheme;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        rev = ConnectionSchemeCache::getRegistryRevision();
        if (kind == "trusted") {
            hash<ConnectionSchemeInfo> rv = ConnectionSchemeCache::getSchemeEx(scheme);
            assertEq(info.cls, rv.cls, label + ": the scheme is resolved");
        } else {
            hash<auto> res = invoke(kind, "getScheme", scheme);
            assertEq("TEST-SANDBOX-INIT", res.err, label + ": the initialization's exception is raised");
        }
        assertEq(NOTHING, seen.err, label + ": the other thread's calls succeed");
        assertTrue(inlist(scheme, seen.names), label + ": the other thread sees the scheme as known");
        assertFalse(inlist(scheme, seen.registered), label + ": the other thread sees the scheme as not registered");
        assertEq(rev, seen.revision, label + ": the other thread sees the revision unchanged while it runs");
        assertEq("published", seen.snapshot, label + ": a snapshot taken before is valid while it runs");
        if (kind == "trusted") {
            assertTrue(ConnectionSchemeCache::getRegistryRevision() > rev, label + ": the registration advances the "
                "revision");
        } else {
            assertEq(rev, ConnectionSchemeCache::getRegistryRevision(), label + ": the revision is unchanged");
            assertEq("published", ConnectionSchemeCache::publishStableRegistrySnapshot(rev,
                string sub () { return "published"; }), label + ": a snapshot taken before is still valid");
            checkPending(label, scheme);
            checkRegistered(label, scheme);
        }
    }

    #! trusted code: the host registers the scheme as pending again in its initialization, which then fails; the new
    #! initialization stays pending, and the failed one is consumed
    trustedReplacedInInitTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        bool new_init_ran;
        string scheme = registerPending("trusted-replaced", False, True, sub (string s) {
            ConnectionSchemeCache::registerPendingScheme(s, sub () {
                new_init_ran = True;
                ConnectionSchemeCache::registerScheme(s, info);
            });
        });
        int rev = ConnectionSchemeCache::getRegistryRevision();
        assertThrows("TEST-HOST-INIT", scheme, \ConnectionSchemeCache::getScheme(), scheme);
        assertEq(NOTHING, init_errors{scheme}, "the host's change was made");
        assertTrue(ConnectionSchemeCache::getRegistryRevision() > rev, "the new registration advances the revision");
        checkPending("trusted replaced", scheme);
        checkRegistered("trusted replaced", scheme);
        assertTrue(new_init_ran, "the new initialization is the pending one");
        assertEq(1, init_runs{scheme}, "the failed initialization ran once");
    }

    #! the thread of a lookup is cancelled while the initialization runs without the lock of the registry: the lock
    #! is taken again for the end of the run and released by the lookup, and the registry stays usable
    cancelledInitTest() {
        string scheme = prefix + (++seq) + "-cancelled";
        Counter started(1);
        Counter gate(1);
        on_exit gate.dec();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            started.dec();
            # the cancellation request ends the wait
            gate.waitForZero();
        });
        Queue q();
        int tid = background sub () {
            list<string> errs = ();
            try {
                ConnectionSchemeCache::getSchemeEx(scheme);
            } catch (hash<ExceptionInfo> ex) {
                # the loop below is a cancellation point
                clear_thread_cancel();
                *hash<ExceptionInfo> e = ex;
                while (e) {
                    errs += e.err + ": " + e.desc;
                    e = e.next;
                }
            }
            clear_thread_cancel();
            q.push(errs);
        }();
        # bounded, so that a broken registry fails the row instead of hanging it
        if (started.waitForZero(30s)) {
            fail("the initialization does not start");
            return;
        }
        cancel_thread(tid, "test");
        *list<string> errs = getBounded(q, "cancelled initialization");
        if (!exists errs) {
            return;
        }
        assertTrue(errs[0] =~ /^THREAD-CANCELLED/, "the cancellation is raised: " + errs.join("; "));
        assertEq((), (select errs, $1 !~ /^THREAD-CANCELLED/), "no other error is raised: " + errs.join("; "));
        assertEq(1, init_runs{scheme}, "the initialization ran once");
        # the failed initialization of trusted code is consumed, and the registry is usable
        assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            "the cancelled initialization of trusted code is not kept");
        string other = registerPending("after-cancelled");
        checkRegistered("after cancelled", other);
    }

    #! a lookup of a scheme from its own initialization does not run the initialization again, nor wait for itself
    ownLookupInInitTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-own-lookup";
        *hash<auto> inner;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            inner = ConnectionSchemeCache::getScheme(scheme);
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        hash<ConnectionSchemeInfo> rv = ConnectionSchemeCache::getSchemeEx(scheme);
        assertEq(info.cls, rv.cls, "the scheme is resolved");
        assertEq(NOTHING, inner, "the scheme is not resolved in its own initialization");
        assertEq(1, init_runs{scheme}, "the initialization ran once");
    }

    #! an initialization that returns without registering its scheme: the lookup returns unresolved; trusted code
    #! consumes it, once, while it stays pending, with the revision unchanged, after the lookup of a sandbox, whose
    #! policies can make the host's initialization return early (qore#9062)
    unregisteredInitTest(string who, string what) {
        string label = who + " " + what + " unregistered";
        if (what == "getLoadAll") {
            # the pending schemes that the failed rows of a broken registry left behind would run first
            resolveLeftovers();
        }
        string scheme = prefix + (++seq) + "-unregistered-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
        });
        int rev = ConnectionSchemeCache::getRegistryRevision();
        hash<auto> res;
        if (who == "trusted") {
            try {
                switch (what) {
                    case "getLoadAll":
                        res = {"ok": True, "val": ConnectionSchemeCache::getLoadAll().hasKey(scheme)};
                        break;
                    case "getScheme":
                        res = {"ok": True, "val": exists ConnectionSchemeCache::getScheme(scheme)};
                        break;
                }
            } catch (hash<ExceptionInfo> ex) {
                res = {"ok": False, "err": ex.err, "desc": ex.desc};
            }
        } else {
            res = invoke(who, what, scheme);
        }
        assertEq({"ok": True, "val": False}, res, label + ": the lookup returns unresolved");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        if (who != "trusted") {
            checkPending(label, scheme);
            assertEq(rev, ConnectionSchemeCache::getRegistryRevision(), label + ": the revision is unchanged");
            # the host's lookup consumes it
            assertEq(NOTHING, ConnectionSchemeCache::getScheme(scheme), label + ": the host's lookup returns "
                "unresolved");
            assertEq(2, init_runs{scheme}, label + ": the host's lookup runs the initialization");
        }
        assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            label + ": the initialization is consumed");
        assertTrue(ConnectionSchemeCache::getRegistryRevision() > rev, label + ": the revision advances");
    }

    #! the host's initialization gives up when its optional module cannot be loaded, and the policies of a default
    #! sandbox refuse the load: the scheme stays pending after the sandbox's getScheme() and getLoadAll(), with the
    #! revision unchanged, and the host's lookup then loads the module and resolves the scheme (qore#9062)
    optionalModuleInitTest() {
        string label = "optional module";
        string mod = "SchemeInitDeadlockZ";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        # the pending schemes that the failed rows of a broken registry left behind would run first in getLoadAll()
        resolveLeftovers();
        assertFalse(get_module_hash().hasKey(mod), label + ": the module is not loaded yet");
        string scheme = prefix + (++seq) + "-optional-module";
        list<string> load_errs = ();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            try {
                load_module(mod);
            } catch (hash<ExceptionInfo> ex) {
                # the module is optional: without it, there is no scheme
                load_errs += ex.err;
                return;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        int rev = ConnectionSchemeCache::getRegistryRevision();
        foreach string what in (("getScheme", "getLoadAll")) {
            hash<auto> res = invoke("default", what, scheme);
            assertEq({"ok": True, "val": False}, res, label + " " + what + ": the sandbox's lookup returns unresolved");
            checkPending(label + " " + what, scheme);
            assertEq(rev, ConnectionSchemeCache::getRegistryRevision(), label + " " + what
                + ": the revision is unchanged");
        }
        assertEq(2, init_runs{scheme}, label + ": each lookup of the sandbox runs the initialization");
        assertEq(2, load_errs.size(), label + ": the sandbox refuses the load of the module: " + load_errs.join(", "));
        assertFalse(get_module_hash().hasKey(mod), label + ": the module is not loaded by the sandbox's lookups");
        checkRegistered(label, scheme);
        assertTrue(get_module_hash().hasKey(mod), label + ": the host's lookup loads the module");
        assertEq(3, init_runs{scheme}, label + ": the host's lookup runs the initialization");
    }

    #! every kind of caller: an initialization that registers itself as pending again (to retry later) is run once by
    #! a lookup, which returns unresolved, and the next lookup runs the new initialization (qore#9062)
    /** The initialization registers itself again at most 50 times, then registers the scheme, so that a registry that
        runs the new initialization in the same lookup ends the row with a failed check instead of looping
    */
    selfRependTest(string who, string what) {
        string label = who + " " + what + " self-repend";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-self-repend-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        code init;
        init = sub () {
            if (++init_runs{scheme} < 50) {
                ConnectionSchemeCache::registerPendingScheme(scheme, init);
            } else {
                ConnectionSchemeCache::registerScheme(scheme, info);
            }
        };
        ConnectionSchemeCache::registerPendingScheme(scheme, init);
        # the initialization, which registers itself again on every run, is not left to the getLoadAll() calls of the
        # later rows, whose checks of the revision of the registry it would change
        on_exit ConnectionSchemeCache::deregisterScheme(scheme);
        hash<auto> res = lookup(who, what, scheme);
        assertEq(1, init_runs{scheme}, label + ": the lookup runs the initialization once");
        assertEq({"ok": True, "val": False}, res, label + ": the lookup returns unresolved");
        checkPending(label, scheme);
        res = lookup(who, what, scheme);
        assertEq(2, init_runs{scheme}, label + ": the next lookup runs the new initialization once");
        checkPending(label, scheme);
    }

    #! every kind of caller: another thread replaces the scheme with a new pending initialization while the lookup's
    #! run of it runs, and again while the run of the replacement runs: the lookup runs the first replacement, and
    #! leaves the second pending for the next lookup (qore#9062)
    twoReplacementsTest(string who) {
        string label = who + " two replacements";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-two-replacements-" + who;
        Counter started1(1);
        Counter gate1(1);
        Counter started2(1);
        Counter gate2(1);
        # the initializations are released also when an assertion fails before their gates are opened
        on_exit {
            if (gate1.getCount()) {
                gate1.dec();
            }
            if (gate2.getCount()) {
                gate2.dec();
            }
        }
        hash<string, int> runs = {};
        code init3 = sub () {
            ++runs."3";
            ConnectionSchemeCache::registerScheme(scheme, info);
        };
        code init2 = sub () {
            ++runs."2";
            started2.dec();
            gate2.waitForZero();
            ConnectionSchemeCache::registerScheme(scheme, info);
        };
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++runs."1";
            started1.dec();
            gate1.waitForZero();
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue lq();
        background sub () {
            lq.push(lookup(who, "getScheme", scheme));
        }();
        # the waits are bounded, so that a registry that does not run a replacement fails the row instead of
        # blocking it
        assertEq(0, started1.waitForZero(30s), label + ": the lookup runs the first initialization");
        # another thread replaces the initialization that the lookup's thread runs
        if (!changeBounded(label + ": the first replacement",
                sub () { ConnectionSchemeCache::registerPendingScheme(scheme, init2); })) {
            return;
        }
        gate1.dec();
        if (started2.waitForZero(30s)) {
            fail(label + ": the lookup does not run the first replacement; runs: " + sprintf("%y", runs));
            return;
        }
        if (!changeBounded(label + ": the second replacement",
                sub () { ConnectionSchemeCache::registerPendingScheme(scheme, init3); })) {
            return;
        }
        gate2.dec();
        *hash<auto> res = getBounded(lq, label + ": the lookup");
        if (!exists res) {
            return;
        }
        assertEq({"1": 1, "2": 1}, runs, label + ": the lookup runs the first replacement only");
        assertEq({"ok": True, "val": False}, res, label + ": the lookup returns unresolved");
        checkPending(label, scheme);
        checkRegistered(label, scheme);
        assertEq({"1": 1, "2": 1, "3": 1}, runs, label + ": the next lookup runs the second replacement");
    }

    #! a lookup of a kind of caller
    private hash<auto> lookup(string who, string what, string scheme) {
        if (who != "trusted") {
            return invoke(who, what, scheme);
        }
        try {
            switch (what) {
                case "getLoadAll":
                    return {"ok": True, "val": ConnectionSchemeCache::getLoadAll().hasKey(scheme)};
                case "getScheme":
                    return {"ok": True, "val": exists ConnectionSchemeCache::getScheme(scheme)};
            }
        } catch (hash<ExceptionInfo> ex) {
            return {"ok": False, "err": ex.err, "desc": ex.desc};
        }
        throw "TEST-ERROR", what;
    }

    #! after the run of an initialization on a thread has ended, the thread's registrations of the scheme are made as
    #! any other's (qore#9062)
    threadAfterRunTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = registerPending("thread-after-run");
        # the initialization runs on this thread
        assertEq(info.cls, ConnectionSchemeCache::getSchemeEx(scheme).cls, "the scheme is resolved");
        assertEq(info.cls, ConnectionSchemeCache::deregisterScheme(scheme).cls, "the scheme is deregistered");
        assertTrue(ConnectionSchemeCache::registerScheme(scheme, info), "the thread registers the scheme again");
        assertEq(info.cls, ConnectionSchemeCache::deregisterScheme(scheme).cls, "the scheme is deregistered again");
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        assertTrue(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            "the thread registers the scheme as pending again");
        checkRegistered("thread after run", scheme);
    }

    #! the host deregisters the scheme on another thread while its initialization runs, and the initialization then
    #! registers a new pending initialization of the scheme, or registers it with a scheme loader: neither is made
    #! (qore#9062)
    endedRunRegistrationTest(string who, string how) {
        string label = who + " " + how + " after deregistration";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-ended-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        Counter started(1);
        Counter gate(1);
        # the initialization is released also when an assertion fails before the gate is opened
        on_exit if (gate.getCount()) {
            gate.dec();
        }
        *string init_err;
        *bool loader_ran;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            started.dec();
            gate.waitForZero();
            try {
                if (how == "registerPendingScheme") {
                    ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
                        ConnectionSchemeCache::registerScheme(scheme, info);
                    });
                } else {
                    ConnectionSchemeCache::getSchemeImpl(scheme, False, *hash<ConnectionSchemeInfo> sub (string s) {
                        loader_ran = True;
                        return info;
                    });
                }
            } catch (hash<ExceptionInfo> ex) {
                init_err = sprintf("%s: %s", ex.err, ex.desc);
            }
        });
        Queue lq();
        background sub () {
            if (who == "trusted") {
                try {
                    lq.push({"ok": True, "val": exists ConnectionSchemeCache::getScheme(scheme)});
                } catch (hash<ExceptionInfo> ex) {
                    lq.push({"ok": False, "err": ex.err, "desc": ex.desc});
                }
            } else {
                lq.push(invoke(who, "getScheme", scheme));
            }
        }();
        # the waits are bounded, so that a registry that makes the host's change wait for the initialization fails
        # the row instead of hanging it
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        # the host's change is made on a thread of its own (see hostChangedInRunTest())
        Queue cq();
        background sub () {
            try {
                ConnectionSchemeCache::deregisterScheme(scheme);
                cq.push("done");
            } catch (hash<ExceptionInfo> ex) {
                cq.push(sprintf("%s: %s", ex.err, ex.desc));
            }
        }();
        *string changed = getBounded(cq, label + ": the host's deregistration", ChangeTimeout);
        assertEq("done", changed, label + ": the host's change is made while the initialization runs");
        gate.dec();
        *hash<auto> res = getBounded(lq, label + ": the lookup");
        if (!exists changed) {
            getBounded(cq, label + ": the host's deregistration after the initialization");
        }
        if (!exists res) {
            return;
        }
        assertEq(NOTHING, init_err, label + ": the initialization's registration raises no error");
        if (how == "scheme_loader") {
            assertTrue(loader_ran, label + ": the scheme loader ran");
        }
        assertEq({"ok": True, "val": False}, res, label + ": the lookup does not get the deregistered scheme");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            label + ": the scheme stays deregistered");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
    }

    #! a lookup of a scheme whose initialization another thread runs gets the scheme that the initialization
    #! registers, and does not run it again
    concurrentLookupTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-concurrent";
        Counter started(1);
        Counter gate(1);
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            started.dec();
            gate.waitForZero();
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue q();
        background sub () {
            try {
                q.push({"cls": ConnectionSchemeCache::getSchemeEx(scheme).cls});
            } catch (hash<ExceptionInfo> ex) {
                q.push({"err": ex.err, "desc": ex.desc});
            }
        }();
        if (started.waitForZero(30s)) {
            fail("the initialization does not start");
            return;
        }
        # the other lookup, while the initialization runs or after it ended, gets the registered scheme
        background sub () {
            try {
                q.push({"cls": ConnectionSchemeCache::getSchemeEx(scheme).cls});
            } catch (hash<ExceptionInfo> ex) {
                q.push({"err": ex.err, "desc": ex.desc});
            }
        }();
        gate.dec();
        *hash<auto> r1 = getBounded(q, "the first lookup");
        *hash<auto> r2 = getBounded(q, "the second lookup");
        assertEq(info.cls, r1.cls, "the first lookup gets the scheme: " + (r1.desc ?? ""));
        assertEq(info.cls, r2.cls, "the second lookup gets the scheme: " + (r2.desc ?? ""));
        assertEq(1, init_runs{scheme}, "the initialization ran once");
    }

    #! the host deregisters the scheme, or registers it as pending again, on another thread while its initialization
    #! runs, and the initialization then registers the scheme: the host's change stands (qore#9062)
    /** The initialization waits on a gate after it starts; the host's change is made while it waits, and the gate is
        opened only then, so the order is the same in every run.  The change is made on a thread of its own, and waited
        for with a bound, so that a registry that makes it wait for the initialization fails the row instead of
        hanging it
    */
    hostChangedInRunTest(string who, string what, string change) {
        string label = who + " " + what + " " + change + " in run";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-host-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        Counter started(1);
        Counter gate(1);
        # the initialization is released also when an assertion fails before the gate is opened
        on_exit if (gate.getCount()) {
            gate.dec();
        }
        # the result of the registration that the initialization makes after the change
        *bool reg_result;
        bool new_init_ran;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            started.dec();
            gate.waitForZero();
            reg_result = ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue lq();
        background sub () {
            if (who == "trusted") {
                try {
                    auto v;
                    switch (what) {
                        case "getLoadAll": v = ConnectionSchemeCache::getLoadAll().hasKey(scheme); break;
                        case "getScheme": v = exists ConnectionSchemeCache::getScheme(scheme); break;
                        case "getSchemeEx": v = exists ConnectionSchemeCache::getSchemeEx(scheme); break;
                    }
                    lq.push({"ok": True, "val": v});
                } catch (hash<ExceptionInfo> ex) {
                    lq.push({"ok": False, "err": ex.err, "desc": ex.desc});
                }
            } else {
                lq.push(invoke(who, what, scheme));
            }
        }();
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        Queue cq();
        background sub () {
            try {
                if (change == "deregistered") {
                    ConnectionSchemeCache::deregisterScheme(scheme);
                } else {
                    ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
                        new_init_ran = True;
                        ConnectionSchemeCache::registerScheme(scheme, info);
                    });
                }
                cq.push("done");
            } catch (hash<ExceptionInfo> ex) {
                cq.push(sprintf("%s: %s", ex.err, ex.desc));
            }
        }();
        *string changed;
        try {
            changed = cq.get(ChangeTimeout);
        } catch (hash<ExceptionInfo> ex) {
            # the change waits for the initialization
        }
        assertEq("done", changed, label + ": the host's change is made while the initialization runs");
        gate.dec();
        *hash<auto> res = getBounded(lq, label + ": the lookup");
        if (!exists changed) {
            getBounded(cq, label + ": the host's change after the initialization");
        }
        if (!exists res) {
            return;
        }
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertEq(False, reg_result, label + ": the registration of the initialization after the change is ignored");
        if (change == "deregistered") {
            if (what == "getSchemeEx") {
                assertEq("SCHEME-ERROR", res.err, label + ": the lookup does not get the deregistered scheme");
            } else {
                assertEq({"ok": True, "val": False}, res, label + ": the lookup does not get the deregistered scheme");
            }
            assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
                label + ": the scheme stays deregistered");
            assertFalse(ConnectionSchemeCache::get().hasKey(scheme), label + ": the scheme is not in the cache");
        } else {
            assertEq({"ok": True, "val": True}, res,
                label + ": the lookup gets the scheme from the initialization that replaced it");
            assertTrue(new_init_ran, label + ": the initialization that replaced it ran");
            checkRegistered(label, scheme);
        }
    }

    #! the thread of a sandbox's lookup is cancelled while the scheme loader, which runs without the lock of the
    #! registry for a caller that cannot register schemes, runs: the lock is taken again for the lookup, which releases
    #! it, and the registry stays usable (qore#9062)
    cancelledLoaderTest() {
        string scheme = prefix + (++seq) + "-cancelled-loader";
        Program sp = makeProgram("default");
        Counter started(1);
        Counter gate(1);
        on_exit gate.dec();
        Queue q();
        int tid = background sub () {
            list<string> errs = ();
            *bool loader_ran;
            try {
                sp.callFunction("call_loader", scheme, *hash<ConnectionSchemeInfo> sub (string s) {
                    loader_ran = True;
                    started.dec();
                    # the cancellation request ends the wait
                    gate.waitForZero();
                    return NOTHING;
                });
            } catch (hash<ExceptionInfo> ex) {
                # the loop below is a cancellation point
                clear_thread_cancel();
                *hash<ExceptionInfo> e = ex;
                while (e) {
                    errs += e.err + ": " + e.desc;
                    e = e.next;
                }
            }
            clear_thread_cancel();
            q.push({"errs": errs, "loader_ran": loader_ran});
        }();
        if (started.waitForZero(30s)) {
            fail("the scheme loader does not start");
            return;
        }
        cancel_thread(tid, "test");
        *hash<auto> h = getBounded(q, "cancelled scheme loader");
        if (!exists h) {
            return;
        }
        assertTrue(h.loader_ran, "the scheme loader ran");
        assertTrue(h.errs[0] =~ /^THREAD-CANCELLED/, "the cancellation is raised: " + h.errs.join("; "));
        assertEq((), (select h.errs, $1 !~ /^THREAD-CANCELLED/), "no other error is raised: " + h.errs.join("; "));
        # the registry is usable
        string other = registerPending("after-cancelled-loader");
        checkRegistered("after cancelled loader", other);
    }

    #! the interrupt or the wall time limit of a default sandbox ends the host's initialization that the sandbox's
    #! lookup runs without the lock of the registry, while another thread holds that lock in a trusted scheme loader:
    #! the lookup raises the sandbox's error, the lock is taken again on the way out (no LOCK-ERROR), and the scheme
    #! stays pending, with the revision unchanged, for the host, which then resolves it (qore#9062)
    /** The other thread releases the lock as soon as the interrupt is requested (for the wall time limit, which fires
        later, at once), as the end of the run needs the lock, and nothing tells when the run waits for it: the run
        takes it again whether or not the other thread still holds it then; seen from the other side, the interrupt
        and the wall time limit are pending while the run takes the lock again
    */
    interruptInInitTest(string how, string what) {
        string label = "default " + how + " " + what;
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        if (what == "getLoadAll") {
            # the pending schemes that the failed rows of a broken registry left behind would run first
            resolveLeftovers();
        }
        string scheme = prefix + (++seq) + "-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        Counter started(1);
        Counter gate(1);
        on_exit if (gate.getCount()) {
            gate.dec();
        }
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            if (++init_runs{scheme} == 1) {
                started.dec();
                # the sandbox's interrupt or wall time limit ends the wait; bounded, so that a registry that misses
                # them fails the row instead of hanging it
                gate.waitForZero(LookupTimeout);
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        SandboxManager sm();
        if (how == "wall time limit") {
            # long enough for the lookup to reach the initialization on a loaded machine or under valgrind
            sm.setWallTimeLimit(5000);
        }
        Program sp = makeProgram("default", sm);
        int rev = ConnectionSchemeCache::getRegistryRevision();
        Queue q();
        background sub () {
            try {
                q.push({"ok": True, "val": sp.callFunction("call", what, scheme)});
            } catch (hash<ExceptionInfo> ex) {
                q.push({"ok": False, "err": ex.err, "desc": ex.desc});
            }
        }();
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        # another thread takes the lock of the registry in a trusted scheme loader, and holds it
        string other = prefix + (++seq) + "-lock-holder";
        Counter loading(1);
        Counter release(1);
        on_exit if (release.getCount()) {
            release.dec();
        }
        Queue lq();
        background sub () {
            try {
                ConnectionSchemeCache::getSchemeImpl(other, False, *hash<ConnectionSchemeInfo> sub (string s) {
                    loading.dec();
                    release.waitForZero(LookupTimeout);
                    return NOTHING;
                });
                lq.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                lq.push(ex.err + ": " + ex.desc);
            }
        }();
        if (loading.waitForZero(30s)) {
            fail(label + ": the scheme loader does not start");
            return;
        }
        if (how == "interrupt") {
            sm.requestInterrupt();
        }
        release.dec();
        assertEq("ok", getBounded(lq, label + ": the thread that holds the lock"),
            label + ": the thread that holds the lock goes on");
        *hash<auto> res = getBounded(q, label + ": the sandbox's lookup");
        if (!exists res) {
            return;
        }
        string err = how == "interrupt" ? "PROGRAM-INTERRUPTED" : "SANDBOX-TIMEOUT";
        assertEq({"ok": False, "err": err}, res - "desc", label + ": the lookup raises the sandbox's error: "
            + res.desc);
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        checkPending(label, scheme);
        assertEq(rev, ConnectionSchemeCache::getRegistryRevision(), label + ": the revision is unchanged");
        # the host's lookup runs the initialization again, and it registers the scheme
        gate.dec();
        checkRegistered(label, scheme);
        assertEq(2, init_runs{scheme}, label + ": the host's lookup runs the initialization");
    }

    #! a thread that holds a user lock looks up a scheme whose initialization another thread runs, and the
    #! initialization takes the user lock: Qore's deadlock detection sees the wait of the lookup, and raises
    #! THREAD-DEADLOCK in the thread whose lock call closes the cycle, so that both threads go on (qore#9062)
    /** Before qore#9062 the initialization ran with the lock of the registry held, and the lookup waited for that lock,
        which the detection sees; a wait that it does not see would block both threads for good.  Which thread raises
        the error depends on which of them blocks first; either way, exactly one of them raises it.  The lock of the
        initialization is bounded, so that a registry whose wait the detection does not see fails the row instead of
        hanging it
    */
    userLockDeadlockTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-user-lock";
        Mutex user_lock();
        Counter started(1);
        Counter locked(1);
        # the initialization is released also when an assertion fails before the lock is taken
        on_exit if (locked.getCount()) {
            locked.dec();
        }
        *string init_result;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            started.dec();
            locked.waitForZero();
            try {
                if (user_lock.lock(30s)) {
                    init_result = "timeout";
                } else {
                    user_lock.unlock();
                    init_result = "locked";
                }
            } catch (hash<ExceptionInfo> ex) {
                init_result = ex.err;
                rethrow;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue rq();
        background sub () {
            try {
                rq.push({"ok": True, "val": exists ConnectionSchemeCache::getScheme(scheme)});
            } catch (hash<ExceptionInfo> ex) {
                rq.push({"ok": False, "err": ex.err});
            }
        }();
        if (started.waitForZero(30s)) {
            fail("the initialization does not start");
            return;
        }
        string lookup_result;
        {
            user_lock.lock();
            on_exit user_lock.unlock();
            locked.dec();
            try {
                lookup_result = sprintf("%y", exists ConnectionSchemeCache::getScheme(scheme));
            } catch (hash<ExceptionInfo> ex) {
                lookup_result = ex.err;
            }
        }
        *hash<auto> run = getBounded(rq, "the lookup that runs the initialization");
        if (!exists run) {
            return;
        }
        list<string> deadlocks = select (lookup_result, init_result), $1 == "THREAD-DEADLOCK";
        assertEq(1, deadlocks.size(), sprintf("exactly one thread raises THREAD-DEADLOCK: lookup %y, initialization "
            "%y", lookup_result, init_result));
        assertEq(1, init_runs{scheme}, "the initialization ran once");
        if (init_result == "THREAD-DEADLOCK") {
            # the waiting lookup goes on when the failed initialization of trusted code ends
            assertEq({"ok": False, "err": "THREAD-DEADLOCK"}, run, "the lookup that runs the initialization raises "
                "its error");
            assertEq("False", lookup_result, "the waiting lookup does not resolve the scheme");
        } else {
            assertEq("locked", init_result, "the initialization takes the lock after the lookup's error");
            assertEq({"ok": True, "val": True}, run, "the lookup that runs the initialization resolves the scheme");
        }
    }

    #! an initialization that registers its scheme, deregisters it and registers it again: its own changes do not end
    #! its run, and its registrations are made as any thread's, so the scheme stays registered (qore#9062)
    reregisterInInitTest(string who) {
        string label = who + " re-register";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-reregister-" + who;
        list<auto> results = ();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            results += ConnectionSchemeCache::registerScheme(scheme, info);
            results += ConnectionSchemeCache::deregisterScheme(scheme).cls == info.cls;
            results += ConnectionSchemeCache::registerScheme(scheme, info);
        });
        int rev = ConnectionSchemeCache::getRegistryRevision();
        hash<auto> res = lookup(who, "getScheme", scheme);
        assertEq((True, True, True), results, label + ": each change of the initialization is made");
        assertEq(rev + 3, ConnectionSchemeCache::getRegistryRevision(), label + ": each change advances the "
            "revision once, and the end of the run, whose pending initialization the changes removed, does not");
        assertEq({"ok": True, "val": True}, res, label + ": the lookup resolves the scheme");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the scheme is registered");
        checkRegistered(label, scheme);
    }

    #! an initialization registers its scheme, the host deregisters it on another thread, and the initialization
    #! registers it again: the initialization's own registration did not end its run, so the host's later change
    #! does, and the initialization's second registration is ignored (qore#9062)
    hostChangeAfterOwnChangeTest(string who) {
        string label = who + " host change after own change";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-own-then-host-" + who;
        Counter registered(1);
        Counter deregistered(1);
        # the initialization is released also when an assertion fails before the host's change
        on_exit if (deregistered.getCount()) {
            deregistered.dec();
        }
        list<auto> results = ();
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            results += ConnectionSchemeCache::registerScheme(scheme, info);
            registered.dec();
            deregistered.waitForZero(LookupTimeout);
            results += ConnectionSchemeCache::registerScheme(scheme, info);
        });
        int rev = ConnectionSchemeCache::getRegistryRevision();
        Queue lq();
        background sub () {
            lq.push(lookup(who, "getScheme", scheme));
        }();
        if (registered.waitForZero(30s)) {
            fail(label + ": the initialization does not register its scheme");
            return;
        }
        if (!changeBounded(label + ": the host's deregistration",
                sub () { ConnectionSchemeCache::deregisterScheme(scheme); })) {
            return;
        }
        deregistered.dec();
        *hash<auto> res = getBounded(lq, label + ": the lookup");
        if (!exists res) {
            return;
        }
        assertEq((True, False), results, label + ": the initialization's second registration is ignored");
        assertEq(rev + 2, ConnectionSchemeCache::getRegistryRevision(), label + ": the initialization's registration "
            "and the host's deregistration advance the revision once each, and the end of the run does not");
        assertEq({"ok": True, "val": False}, res, label + ": the lookup does not resolve the scheme");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the scheme is not registered");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            label + ": the scheme is not pending");
        # the registry has no trace of the run: the scheme can be registered again
        assertTrue(ConnectionSchemeCache::registerScheme(scheme, info),
            label + ": the host registers the scheme again");
        checkRegistered(label, scheme);
    }

    #! a thread holds a lock and looks up a scheme whose initialization it runs; a publisher of
    #! publishStableRegistrySnapshot(), which holds the lock of the registry, waits for that lock, and the lookup takes
    #! the lock of the registry again after the initialization: the cycle of two threads raises THREAD-DEADLOCK in one
    #! of them (qore#9062)
    /** When the lookup raises it (its taking of the lock of the registry closes the cycle), the end of its run changes
        nothing in the registry, which it does not lock, and its caller does not release the lock that it does not
        hold: no LOCK-ERROR follows, the scheme stays pending, and the next lookup ends the abandoned run and runs the
        initialization again.  When the publisher raises it (its lock call closes the cycle, as the lookup was waiting
        for the lock of the registry first), the lookup ends as any other: the initialization of trusted code that
        returned without registering its scheme is consumed.  Which thread blocks first is not controlled; either way,
        exactly one of them raises the error

        @param what the lookup: \c getScheme (the caller is getSchemeImpl()) or \c getLoadAll (the caller is
        initPendingScheme()); each releases the lock of the registry only if it holds it
    */
    relockDeadlockTest(string what) {
        string label = "relock " + what;
        string scheme = prefix + (++seq) + "-relock-" + what.lwr();
        Mutex user_lock();
        Counter started(1);
        Counter gate(1);
        # the initialization is released also when an assertion fails before the publisher opens the gate
        on_exit if (gate.getCount()) {
            gate.dec();
        }
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            if (++init_runs{scheme} == 1) {
                started.dec();
                gate.waitForZero(LookupTimeout);
                # returns without registering the scheme
                return;
            }
            ConnectionSchemeCache::registerScheme(scheme, HttpConnection::ConnectionScheme);
        });
        Queue lq();
        Counter ldone(1);
        int ltid = background sub () {
            on_exit ldone.dec();
            user_lock.lock();
            on_exit user_lock.unlock();
            try {
                lq.push({"ok": True, "val": what == "getLoadAll"
                    ? ConnectionSchemeCache::getLoadAll().hasKey(scheme)
                    : exists ConnectionSchemeCache::getScheme(scheme)});
            } catch (hash<ExceptionInfo> ex) {
                list<string> errs = (ex.err,);
                while (ex.next) {
                    ex = ex.next;
                    errs += ex.err;
                }
                lq.push({"ok": False, "errs": errs});
            }
        }();
        # a thread that has not ended when the row ends is ended, so that a broken registry fails the row instead of
        # keeping the test process from ending
        on_exit endUnread(label + ": the lookup", ltid, ldone);
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        Queue pq();
        Counter pdone(1);
        int ptid;
        on_exit endUnread(label + ": the publisher", ptid, pdone);
        ptid = background sub () {
            on_exit pdone.dec();
            try {
                pq.push(ConnectionSchemeCache::publishStableRegistrySnapshot(
                    ConnectionSchemeCache::getRegistryRevision(), string sub () {
                        gate.dec();
                        user_lock.lock();
                        user_lock.unlock();
                        return "locked";
                    }));
            } catch (hash<ExceptionInfo> ex) {
                pq.push(ex.err);
            }
        }();
        *hash<auto> lres = getBounded(lq, label + ": the lookup");
        *string pres = getBounded(pq, label + ": the publisher");
        if (!exists lres || !exists pres) {
            return;
        }
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        if (!lres.ok) {
            assertEq(("THREAD-DEADLOCK",), lres.errs, label + ": the lookup raises THREAD-DEADLOCK only, with no "
                "LOCK-ERROR from its caller");
            assertEq("locked", pres, label + ": the publisher takes the lock after the lookup's error");
            checkPending(label, scheme);
            # the next lookup ends the abandoned run and runs the initialization again; it is bounded, so that a
            # registry that does not end the abandoned run fails the row instead of spinning
            if (resolveBounded(label, scheme)) {
                checkRegistered(label, scheme);
            }
            assertEq(2, init_runs{scheme}, label + ": the next lookup runs the initialization again");
        } else {
            assertEq("THREAD-DEADLOCK", pres, label + ": the publisher raises THREAD-DEADLOCK");
            assertEq({"ok": True, "val": False}, lres, label + ": the lookup does not resolve the scheme");
            assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
                label + ": the initialization that returned without registering its scheme is consumed");
        }
        # the registry is usable
        string other = prefix + (++seq) + "-relock-other-" + what.lwr();
        ConnectionSchemeCache::registerPendingScheme(other, sub () {
            ConnectionSchemeCache::registerScheme(other, HttpConnection::ConnectionScheme);
        });
        checkRegistered(label + " other", other);
    }

    #! the initialization registers its scheme in a savepoint of ImplicitModuleTransaction that the lookup's thread
    #! opened, as a module that a module load initializes does, and the thread rolls the savepoint back after the
    #! lookup has returned, as the load of a module that fails after its lookup does: the rollback removes the
    #! initialization's registration only while it is the scheme's registration (qore#9062)
    /** @param host_change if @ref True, the host deregisters and registers the scheme on this thread while the
        initialization waits on a gate, so the order is the same in every run
    */
    lateRollbackTest(bool host_change) {
        string label = "late rollback" + (host_change ? " after the host's change" : "");
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-late-rollback" + (host_change ? "-changed" : "");
        Counter started(1);
        Counter gate(1);
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            ConnectionSchemeCache::registerScheme(scheme, info);
            started.dec();
            gate.waitForZero(LookupTimeout);
        });
        Queue lq();
        Counter ldone(1);
        int ltid = background sub () {
            on_exit ldone.dec();
            hash<auto> r = {};
            try {
                int sp = ImplicitModuleTransaction::savepoint();
                r.lookup = exists ConnectionSchemeCache::getScheme(scheme);
                ImplicitModuleTransaction::rollback(sp);
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            lq.push(r);
        }();
        # the initialization is released, and a lookup that has not ended is ended, also when an assertion fails
        on_exit {
            if (gate.getCount()) {
                gate.dec();
            }
            endUnread(label + ": the lookup", ltid, ldone);
        }
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
        }
        if (host_change) {
            assertEq(info.cls, ConnectionSchemeCache::deregisterScheme(scheme).cls,
                label + ": the host deregisters the initialization's registration while the initialization runs");
            assertTrue(ConnectionSchemeCache::registerScheme(scheme, info),
                label + ": the host registers the scheme while the initialization runs");
        }
        gate.dec();
        *hash<auto> r = getBounded(lq, label + ": the lookup");
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the lookup and the rollback raise no error");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertEq(True, r.lookup, label + ": the lookup resolves the scheme");
        if (host_change) {
            assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()),
                label + ": the host's registration stands after the rollback");
            checkRegistered(label, scheme);
        } else {
            assertFalse(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
                label + ": the rollback removes the initialization's registration");
        }
    }

    #! the host deregisters the scheme and registers it on a thread of its own while its initialization runs, and the
    #! initialization then deregisters the scheme, or rolls back the registration that it made before the host's
    #! change (as the rollback of a failed module initialization does): the host's registration stands; after the run,
    #! the host's thread deregisters and registers the scheme as any thread (qore#9062)
    /** The initialization waits on a gate after it starts; the host's change is made while it waits, and the gate is
        opened only then, so the order is the same in every run

        @param who the caller of the lookup that runs the initialization: \c trusted or a kind of sandbox
        @param how \c deregisterScheme or \c rollback
    */
    endedDeregisterTest(string who, string how) {
        string label = who + " " + how + " after the host's change";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-ended-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        Counter started(1);
        Counter gate(1);
        # the initialization is released also when an assertion fails before the gate is opened
        on_exit if (gate.getCount()) {
            gate.dec();
        }
        # the commands to the host's thread, and its results
        Queue hq();
        Queue hr();
        # what the initialization's deregistration returns
        auto init_result = "not called";
        *string init_err;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            try {
                int sp;
                if (how == "rollback") {
                    sp = ImplicitModuleTransaction::savepoint();
                    ConnectionSchemeCache::registerScheme(scheme, info);
                }
                started.dec();
                gate.waitForZero(LookupTimeout);
                if (how == "rollback") {
                    ImplicitModuleTransaction::rollback(sp);
                } else {
                    init_result = ConnectionSchemeCache::deregisterScheme(scheme);
                }
            } catch (hash<ExceptionInfo> ex) {
                init_err = sprintf("%s: %s", ex.err, ex.desc);
                if (started.getCount()) {
                    started.dec();
                }
            }
        });
        Queue lq();
        Counter ldone(1);
        int ltid = background sub () {
            on_exit ldone.dec();
            lq.push(lookup(who, "getScheme", scheme));
        }();
        # a lookup that has not ended when the row ends is ended, so that a broken registry fails the row instead of
        # keeping the test process from ending; the initialization is released first, so that a lookup that waits for
        # it ends by itself
        on_exit {
            if (gate.getCount()) {
                gate.dec();
            }
            endUnread(label + ": the lookup", ltid, ldone);
        }
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        Counter hdone(1);
        int htid;
        # the host's thread gets its last command and is given time to end; one that does not end is ended
        on_exit {
            hq.push("stop");
            endUnread(label + ": the host's thread", htid, hdone, ChangeTimeout);
        }
        htid = background sub () {
            on_exit hdone.dec();
            try {
                ConnectionSchemeCache::deregisterScheme(scheme);
                hr.push(ConnectionSchemeCache::registerScheme(scheme, info) ? "done" : "not registered");
            } catch (hash<ExceptionInfo> ex) {
                hr.push(sprintf("%s: %s", ex.err, ex.desc));
                return;
            }
            *string cmd;
            try {
                cmd = hq.get(LookupTimeout + ChangeTimeout);
            } catch (hash<ExceptionInfo> ex) {
                return;
            }
            if (cmd != "again") {
                return;
            }
            try {
                hash<auto> h = {"dereg": exists ConnectionSchemeCache::deregisterScheme(scheme)};
                h.reg = ConnectionSchemeCache::registerScheme(scheme, info);
                hr.push(h);
            } catch (hash<ExceptionInfo> ex) {
                hr.push({"err": ex.err, "desc": ex.desc});
            }
        }();
        *string changed = getBounded(hr, label + ": the host's change", ChangeTimeout);
        assertEq("done", changed, label + ": the host deregisters and registers the scheme while the initialization "
            "runs");
        gate.dec();
        *hash<auto> res = getBounded(lq, label + ": the lookup");
        if (changed != "done" || !exists res) {
            return;
        }
        assertEq(NOTHING, init_err, label + ": the initialization raises no error");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        if (how == "deregisterScheme") {
            assertEq(NOTHING, init_result, label + ": the initialization's deregistration removes nothing");
        }
        assertEq({"ok": True, "val": True}, res, label + ": the lookup gets the host's registration");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the host's registration stands");
        # the thread that made the host's change has no trace of the run: it changes the scheme as any thread
        hq.push("again");
        *hash<auto> again = getBounded(hr, label + ": the host thread's change after the run", ChangeTimeout);
        assertEq({"dereg": True, "reg": True}, again, label + ": the host's thread deregisters and registers the "
            "scheme again after the run");
        checkRegistered(label, scheme);
    }

    #! every kind of sandbox: sandboxed code looks up the host's pending schemes on a thread of its own, whose
    #! lookups run their initializations, and the thread ends with an exception: the schemes stay registered, with
    #! their initializations run once (qore#9062)
    /** The initializations, which register the schemes for the host, ran on the sandbox's thread; a rollback of their
        registrations left on that thread would run when the thread ends with an exception, and remove the schemes
        for the whole process, after the registrations consumed the pending initializations

        @param kind the kind of sandbox
        @param what \c getScheme (one scheme) or \c getLoadAll (three schemes)
    */
    threadDeathTest(string kind, string what) {
        string label = kind + " " + what + " thread death";
        list<string> schemes = map registerPending(label + "-" + $1), xrange(what == "getLoadAll" ? 3 : 1);
        Program sp = makeProgram(kind);
        try {
            # the thread's data, with its rollback closures, is released before the join returns
            assertTrue(thread_join(sp.callFunction("die_bg", what, schemes), JoinTimeout),
                label + ": the caller's thread ends");
        } catch (hash<ExceptionInfo> ex) {
            fail(sprintf("%s: %s: %s", label, ex.err, ex.desc));
        }
        hash<string, bool> registered = map {$1: True}, ConnectionSchemeCache::listSchemes();
        foreach string scheme in (schemes) {
            assertEq(1, init_runs{scheme}, label + ": the sandbox's lookup ran the initialization");
            assertTrue(registered{scheme} ?? False, label + ": the scheme stays registered after the thread ended");
            checkRegistered(label, scheme);
            assertEq(1, init_runs{scheme}, label + ": the host does not run the initialization again");
        }
    }

    #! every kind of sandbox that can parse the calls: the host registers a scheme and a data provider type on a thread
    #! in a savepoint, and sandboxed code called on the thread calls the savepoints of ImplicitModuleTransaction: the
    #! calls that reach the host's closures are refused, so the registrations stay, and a rollback of the host's
    #! savepoint still removes them (qore#9062)
    /** @param kind the kind of sandbox
        @param what the call (see @ref TxCalls)
    */
    sandboxTransactionTest(string kind, string what) {
        string label = kind + " " + what;
        string scheme = prefix + (++seq) + "-tx-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        string type_path = "/" + scheme;
        Program sp = makeProgram(kind, NOTHING, TxSource);
        Queue q();
        background sub () {
            hash<auto> r = {};
            try {
                int host_sp = ImplicitModuleTransaction::savepoint();
                ConnectionSchemeCache::registerScheme(scheme, HttpConnection::ConnectionScheme);
                DataProvider::registerType(type_path, new HashDataType());
                try {
                    r.res = sprintf("%y", sp.callFunction("tx", what));
                } catch (hash<ExceptionInfo> ex) {
                    r.res = ex.err;
                }
                r.scheme = inlist(scheme, ConnectionSchemeCache::listSchemes());
                r.type = exists DataProvider::getType(type_path);
                # the host's rollback, as of a failed module load
                ImplicitModuleTransaction::rollback(host_sp);
                r.scheme_after = inlist(scheme, ConnectionSchemeCache::listSchemes());
                r.type_after = exists DataProvider::getType(type_path);
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            q.push(r);
        }();
        *hash<auto> r = getBounded(q, label, ChangeTimeout);
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the host's calls raise no error");
        assertEq("DATA-PROVIDER-REGISTRATION-DENIED", r.res, label + ": the result of the sandbox's call");
        assertTrue(r.scheme, label + ": the host's scheme stays registered");
        assertTrue(r.type, label + ": the host's type stays registered");
        assertFalse(r.scheme_after, label + ": the host's rollback removes its scheme");
        assertFalse(r.type_after, label + ": the host's rollback removes its type");
    }

    #! every kind of restricted code: the code called on the host's thread, in a savepoint of the host, adds a
    #! rollback closure of its own: it is not recorded, so the host's rollback does not run it and removes the host's
    #! registration (qore#9062)
    /** With \a how \c through, the sandboxed code gives its closure to a function of the host, which adds it: the
        immediate caller of the addition is the host's code, and the closure is refused by its code, which a sandbox
        that does not trust its code governs (a closure of a sandbox that trusts its code that the host adds itself is
        the host's choice, and is recorded)

        @param kind the kind of sandbox
        @param how \c through if a function of the host adds the closure, else \c direct
    */
    sandboxAddTest(string kind, string how) {
        bool through = how == "through";
        string label = kind + " sandbox add" + (through ? " through the host" : "");
        string scheme = prefix + (++seq) + "-add-" + (through ? "host-" : "") + (kind =~ s/[^a-z0-9]+/-/gi).lwr();
        Program sp = makeProgram(kind, NOTHING, AddSource);
        Queue ran();
        Queue q();
        background sub () {
            hash<auto> r = {};
            try {
                int host_sp = ImplicitModuleTransaction::savepoint();
                ConnectionSchemeCache::registerScheme(scheme, HttpConnection::ConnectionScheme);
                int before = ImplicitModuleTransaction::savepoint();
                ImplicitModuleTransaction::commit(before);
                try {
                    if (through) {
                        sp.callFunction("add_through", sub (code c) { ImplicitModuleTransaction::add(c); }, ran);
                    } else {
                        sp.callFunction("add_closure", ran);
                    }
                    r.add = "returned";
                } catch (hash<ExceptionInfo> ex) {
                    r.add = ex.err;
                }
                int after = ImplicitModuleTransaction::savepoint();
                ImplicitModuleTransaction::commit(after);
                r.added = after - before;
                ImplicitModuleTransaction::rollback(host_sp);
                r.scheme_after = inlist(scheme, ConnectionSchemeCache::listSchemes());
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            q.push(r);
        }();
        *hash<auto> r = getBounded(q, label, ChangeTimeout);
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the host's rollback raises no error");
        assertEq("returned", r.add, label + ": the sandbox's call returns");
        assertEq(0, r.added, label + ": the sandbox's closure is not recorded");
        assertEq(0, ran.size(), label + ": the sandbox's closure does not run");
        assertFalse(r.scheme_after, label + ": the host's rollback removes its scheme");
    }

    #! every kind of sandbox that can parse the calls: sandboxed code called on a host thread cannot open a scope of
    #! ImplicitModuleTransaction that stays open after the call (qore#9062)
    /** With \a mode \c "later registrations", the host then registers a scheme, a data provider type and a factory on
        the thread outside any savepoint, and the sandbox, called again, rolls back the thread's closures: they stay
        registered.  With \a mode \c "host rollback", the host opens a savepoint and registers them before the
        sandbox's call, and rolls its savepoint back after it: the rollback is not refused, and removes them

        @param kind the kind of sandbox
        @param mode \c "later registrations" or \c "host rollback"
    */
    staleScopeTest(string kind, string mode) {
        string label = kind + " stale scope " + mode;
        string scheme = prefix + (++seq) + "-scope-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        string type_path = "/" + scheme;
        Program sp = makeProgram(kind, NOTHING, TxSource);
        Queue q();
        background sub () {
            hash<auto> r = {};
            try {
                *int host_sp;
                if (mode == "host rollback") {
                    host_sp = ImplicitModuleTransaction::savepoint();
                    ConnectionSchemeCache::registerScheme(scheme, HttpConnection::ConnectionScheme);
                    DataProvider::registerType(type_path, new HashDataType());
                    DataProvider::registerFactory(new PendingSandboxTestFactory(scheme));
                }
                r.open = sp.callFunction("try_tx", "keepRegistrations");
                if (mode == "host rollback") {
                    try {
                        ImplicitModuleTransaction::rollback(host_sp);
                        r.host_rollback = "rolled back";
                    } catch (hash<ExceptionInfo> ex) {
                        r.host_rollback = sprintf("%s: %s", ex.err, ex.desc);
                    }
                } else {
                    ConnectionSchemeCache::registerScheme(scheme, HttpConnection::ConnectionScheme);
                    DataProvider::registerType(type_path, new HashDataType());
                    DataProvider::registerFactory(new PendingSandboxTestFactory(scheme));
                    r.rollback = sp.callFunction("try_tx", "rollback");
                }
                r.scheme = inlist(scheme, ConnectionSchemeCache::listSchemes());
                r.type = exists DataProvider::getType(type_path);
                r.factory = exists DataProvider::getFactory(scheme);
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            q.push(r);
        }();
        *hash<auto> r = getBounded(q, label, ChangeTimeout);
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the host's calls raise no error");
        assertEq("DATA-PROVIDER-REGISTRATION-DENIED", r.open, label + ": the sandbox cannot open a scope");
        if (mode == "host rollback") {
            assertEq("rolled back", r.host_rollback, label + ": the host's rollback of its savepoint is not refused");
            assertFalse(r.scheme, label + ": the host's rollback removes its scheme");
            assertFalse(r.type, label + ": the host's rollback removes its type");
            assertFalse(r.factory, label + ": the host's rollback removes its factory");
        } else {
            assertEq("DATA-PROVIDER-REGISTRATION-DENIED", r.rollback, label + ": the sandbox's rollback is refused");
            assertTrue(r.scheme, label + ": the host's scheme stays registered");
            assertTrue(r.type, label + ": the host's type stays registered");
            assertTrue(r.factory, label + ": the host's factory stays registered");
        }
    }

    #! every kind of sandbox that can parse the calls: the host's thread opens a savepoint and registers a scheme, and
    #! sandboxed code called on the thread looks up a pending scheme of the host; the initialization opens a savepoint
    #! of its own and rolls it back, which is allowed, cannot roll back the host's savepoint opened before the lookup,
    #! and the sandboxed code that it calls cannot roll back the closures of its run (qore#9062)
    /** @param kind the kind of sandbox
    */
    initScopeTest(string kind) {
        string label = kind + " init scope";
        string host_scheme = prefix + (++seq) + "-init-scope-host-" + (kind =~ s/[^a-z0-9]+/-/gi).lwr();
        string inner_scheme = prefix + (++seq) + "-init-scope-inner-" + (kind =~ s/[^a-z0-9]+/-/gi).lwr();
        string scheme = prefix + (++seq) + "-init-scope-" + (kind =~ s/[^a-z0-9]+/-/gi).lwr();
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        Program sp = makeProgram(kind, NOTHING, TxSource);
        # what the initialization's calls give (with the authority of the host, see trustedInitReachesRestrictedTest())
        hash<auto> init_res = {};
        *int host_sp;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            int own = ImplicitModuleTransaction::savepoint();
            ConnectionSchemeCache::registerScheme(inner_scheme, info);
            # the savepoint of the run's own scope, which the clamp to the scope does not refuse
            init_res.sandbox_rollback = sp.callFunction("try_rollback", own);
            init_res.inner_after_sandbox = inlist(inner_scheme, ConnectionSchemeCache::listSchemes());
            try {
                ImplicitModuleTransaction::rollback(host_sp);
                init_res.host_sp_rollback = "rolled back";
            } catch (hash<ExceptionInfo> ex) {
                init_res.host_sp_rollback = ex.err;
            }
            try {
                ImplicitModuleTransaction::rollback(own);
                init_res.own_rollback = "rolled back";
            } catch (hash<ExceptionInfo> ex) {
                init_res.own_rollback = sprintf("%s: %s", ex.err, ex.desc);
            }
            init_res.inner_after_own = inlist(inner_scheme, ConnectionSchemeCache::listSchemes());
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue q();
        background sub () {
            hash<auto> r = {};
            try {
                host_sp = ImplicitModuleTransaction::savepoint();
                ConnectionSchemeCache::registerScheme(host_scheme, info);
                r.lookup = sp.callFunction("call", "getScheme", scheme);
                r.host_scheme = inlist(host_scheme, ConnectionSchemeCache::listSchemes());
                ImplicitModuleTransaction::rollback(host_sp);
                r.host_scheme_after = inlist(host_scheme, ConnectionSchemeCache::listSchemes());
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            q.push(r);
        }();
        *hash<auto> r = getBounded(q, label, ChangeTimeout);
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the host's calls raise no error");
        assertTrue(r.lookup, label + ": the sandbox's lookup resolves the scheme");
        assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
        assertEq("DATA-PROVIDER-REGISTRATION-DENIED", init_res.sandbox_rollback,
            label + ": the sandboxed code that the initialization calls cannot roll back");
        assertTrue(init_res.inner_after_sandbox, label + ": the initialization's registration stays after it");
        assertEq("DATA-PROVIDER-REGISTRATION-DENIED", init_res.host_sp_rollback,
            label + ": the initialization cannot roll back the savepoint opened before the lookup");
        assertEq("rolled back", init_res.own_rollback, label + ": the initialization rolls back its own savepoint");
        assertFalse(init_res.inner_after_own, label + ": the rollback of its own savepoint removes its registration");
        assertTrue(r.host_scheme, label + ": the host's registration made before the lookup stays");
        assertFalse(r.host_scheme_after, label + ": the host's rollback of its savepoint removes it");
        checkRegistered(label, scheme);
    }

    #! every kind of caller: the caller looks up the host's pending scheme on a thread that its code started, and the
    #! initialization opens a savepoint of its own (qore#9062)
    /** On a thread that sandboxed code started, the host's code is restricted (see
        Qore::SandboxManager::getImmediateCaller()), so the initialization's savepoint() is refused there, as for the
        sandboxed code itself (a documented limit: initializations rarely open savepoints, and the module loads that
        they make use their own); it is not refused for a caller that no sandbox governs, nor on the host's thread
        (see initScopeTest()).  The initialization registers its scheme in either case

        @param kind the kind of caller
    */
    initSavepointOwnThreadTest(string kind) {
        string label = kind + " init savepoint on the caller's thread";
        string scheme = prefix + (++seq) + "-init-sp-" + (kind =~ s/[^a-z0-9]+/-/gi).lwr();
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        Program sp = makeProgram(kind);
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            try {
                int own = ImplicitModuleTransaction::savepoint();
                ImplicitModuleTransaction::commit(own);
                own_thread_sp_res{scheme} = "opened";
            } catch (hash<ExceptionInfo> ex) {
                own_thread_sp_res{scheme} = ex.err;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        try {
            assertTrue(sp.callFunction("run_bg", "getScheme", scheme), label + ": the lookup resolves the scheme");
        } catch (hash<ExceptionInfo> ex) {
            fail(sprintf("%s: %s: %s", label, ex.err, ex.desc));
            return;
        }
        assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
        assertEq(kind == "po-no-proc-only" ? "opened" : "DATA-PROVIDER-REGISTRATION-DENIED",
            own_thread_sp_res{scheme},
            label + ": the initialization's own savepoint");
        checkRegistered(label, scheme);
    }

    #! code restricted from process control, or sandboxed, calls a function of the host that looks up the host's
    #! pending scheme on a thread that the restricted code started, and the thread ends with an exception: the scheme
    #! stays registered (qore#9062)
    /** For the function's lookup the nearest %Program that is not a module's is the host's, which is not restricted:
        the scope of the run is opened as no savepoint is open on the thread

        @param kind \c po-no-proc-only or \c default
    */
    hostFunctionThreadDeathTest(string kind) {
        string label = kind + " host function thread death";
        string scheme = registerPending(label);
        int po = PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS;
        if (kind == "po-no-proc-only") {
            po |= PO_NO_PROCESS_CONTROL;
        }
        Program sp(po);
        if (kind != "po-no-proc-only") {
            sp.setSandboxManager(new SandboxManager());
        }
        sp.importFunction("pending_sandbox_host_lookup");
        sp.parse("%modern
int sub die_host(string scheme) {
    return background sub () {
        pending_sandbox_host_lookup(scheme);
        throw \"TEST-THREAD-DEATH\", \"the thread ends with an exception\";
    }();
}", "host-fn-" + kind);
        int tid;
        try {
            tid = sp.callFunction("die_host", scheme);
        } catch (hash<ExceptionInfo> ex) {
            fail(sprintf("%s: %s: %s", label, ex.err, ex.desc));
            return;
        }
        assertTrue(thread_join(tid, JoinTimeout), label + ": the caller's thread ends");
        assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()),
            label + ": the scheme stays registered after the thread ended");
        checkRegistered(label, scheme);
        assertEq(1, init_runs{scheme}, label + ": the host does not run the initialization again");
    }

    #! a thread that opened and ended a savepoint, as a module load does, looks up the host's pending scheme outside a
    #! module load and ends with an exception: the scheme stays registered (qore#9062)
    /** The scope of the run is opened only because no savepoint is open on the thread: an ended savepoint must not
        count as open (see ImplicitModuleTransaction::hasOpenSavepoint()), or the registration leaves a closure on the
        thread, and the thread's death removes the scheme.  With \c trusted, the host's own thread makes the lookup;
        with \c po-no-proc-only, code restricted from process control calls a function of the host that makes it on a
        thread that the restricted code started, for which the nearest %Program that is not a module's is the host's

        @param kind \c trusted or \c po-no-proc-only
        @param how \c commit or \c rollback: how the savepoint is ended
    */
    endedSavepointThreadDeathTest(string kind, string how) {
        string label = sprintf("%s ended savepoint (%s) thread death", kind, how);
        string scheme = registerPending(label);
        int tid;
        if (kind == "trusted") {
            tid = background sub () {
                pending_sandbox_host_ended_savepoint_lookup(scheme, how);
                throw "TEST-THREAD-DEATH", "the thread ends with an exception";
            }();
        } else {
            Program sp(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS
                | PO_NO_PROCESS_CONTROL);
            sp.importFunction("pending_sandbox_host_ended_savepoint_lookup");
            sp.parse("%modern
int sub die_host(string scheme, string how) {
    return background sub () {
        pending_sandbox_host_ended_savepoint_lookup(scheme, how);
        throw \"TEST-THREAD-DEATH\", \"the thread ends with an exception\";
    }();
}", "host-ended-sp-" + how);
            try {
                tid = sp.callFunction("die_host", scheme, how);
            } catch (hash<ExceptionInfo> ex) {
                fail(sprintf("%s: %s: %s", label, ex.err, ex.desc));
                return;
            }
        }
        assertTrue(thread_join(tid, JoinTimeout), label + ": the caller's thread ends");
        assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()),
            label + ": the scheme stays registered after the thread ended");
        checkRegistered(label, scheme);
        assertEq(1, init_runs{scheme}, label + ": the host does not run the initialization again");
    }

    #! every kind of caller: a cancellation or an interrupt of the thread of a lookup arrives after the host's pending
    #! initialization registered its scheme; the scope of the run ends all the same, so the registration leaves no
    #! closure on the thread (qore#9062)
    /** With \a thread \c "own thread", the lookup is made on a thread that the caller's code started, which ends with
        the exception: the scheme stays registered.  With \a thread \c "host thread", the host's thread opened a
        savepoint and registered a scheme of its own before the call: after it, the host's rollback of its savepoint
        is not refused, removes its scheme only, and leaves no closure on the thread.

        The request is made by the initialization, after its registration: a cancellation by a thread of the host,
        which the initialization waits for with cancellation deferred, or an interrupt of the caller's sandbox

        @param kind the kind of caller
        @param how \c cancel or \c interrupt
        @param thread \c "own thread" or \c "host thread"
    */
    signalAfterRegistrationTest(string kind, string how, string thread) {
        string label = sprintf("%s %s after the registration (%s)", kind, how, thread);
        string scheme = prefix + (++seq) + "-" + (label =~ s/[^a-z0-9]+/-/gi).lwr();
        string host_scheme = scheme + "-host";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        *SandboxManager sm = kind == "po-no-proc-only" ? NOTHING : new SandboxManager();
        Program sp = makeProgram(kind, sm);
        on_exit if (sm) {
            sm.clearInterrupt();
        }
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            ConnectionSchemeCache::registerScheme(scheme, info);
            if (how == "cancel") {
                # a request of another thread that arrives after the registration; the wait for it is no check point
                int tid = gettid();
                Counter requested(1);
                background sub () {
                    on_exit requested.dec();
                    cancel_thread(tid, "a cancellation after the registration");
                }();
                defer_thread_cancel(sub () { requested.waitForZero(); });
            } else {
                sm.requestInterrupt();
            }
        });
        if (thread == "own thread") {
            int tid;
            try {
                tid = sp.callFunction("lookup_tid", scheme);
            } catch (hash<ExceptionInfo> ex) {
                fail(sprintf("%s: %s: %s", label, ex.err, ex.desc));
                return;
            }
            # the thread's data, with its rollback closures, is released before the join returns
            assertTrue(thread_join(tid, JoinTimeout), label + ": the caller's thread ends");
            assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
            assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()),
                label + ": the scheme stays registered after the thread ended");
            checkRegistered(label, scheme);
            assertEq(1, init_runs{scheme}, label + ": the host does not run the initialization again");
            return;
        }
        Queue q();
        background sub () {
            hash<auto> r = {};
            try {
                int host_sp = ImplicitModuleTransaction::savepoint();
                ConnectionSchemeCache::registerScheme(host_scheme, info);
                try {
                    sp.callFunction("call", "getScheme", scheme);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "THREAD-CANCELLED" && ex.err != "PROGRAM-INTERRUPTED") {
                        r.err = sprintf("%s: %s", ex.err, ex.desc);
                    }
                }
                clear_thread_cancel();
                r.registered = inlist(scheme, ConnectionSchemeCache::listSchemes());
                try {
                    ImplicitModuleTransaction::rollback(host_sp);
                    r.rollback = "rolled back";
                } catch (hash<ExceptionInfo> ex) {
                    r.rollback = sprintf("%s: %s", ex.err, ex.desc);
                }
                r.host_scheme = inlist(host_scheme, ConnectionSchemeCache::listSchemes());
                r.registered_after = inlist(scheme, ConnectionSchemeCache::listSchemes());
                r.left = ImplicitModuleTransaction::savepoint() - host_sp;
            } catch (hash<ExceptionInfo> ex) {
                r.err = sprintf("%s: %s", ex.err, ex.desc);
            }
            q.push(r);
        }();
        *hash<auto> r = getBounded(q, label, ChangeTimeout);
        if (!exists r) {
            return;
        }
        assertEq(NOTHING, r.err, label + ": the host's calls raise no other error");
        assertEq(1, init_runs{scheme}, label + ": the lookup ran the initialization");
        assertTrue(r.registered, label + ": the scheme is registered after the call");
        assertEq("rolled back", r.rollback, label + ": the host's rollback of its savepoint is not refused");
        assertFalse(r.host_scheme, label + ": the host's rollback removes its own scheme");
        assertTrue(r.registered_after, label + ": the host's rollback does not remove the initialization's scheme");
        assertEq(0, r.left, label + ": no closure is left on the thread after the rollback");
        checkRegistered(label, scheme);
    }

    #! a thread registers a scheme in a savepoint; the host deregisters the scheme and registers it as pending, and a
    #! lookup on another thread runs the new initialization, which waits on a gate; the first thread rolls back its
    #! savepoint while the initialization waits: the rollback of the deregistered registration changes nothing, so
    #! the run goes on, registers the scheme, and the initialization runs once (qore#9062)
    staleRollbackTest() {
        string label = "stale rollback";
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string scheme = prefix + (++seq) + "-stale-rollback";
        # the commands to the first thread, and its results
        Queue tq();
        Queue tr();
        Counter tdone(1);
        int ttid = background sub () {
            on_exit tdone.dec();
            try {
                int sp = ImplicitModuleTransaction::savepoint();
                tr.push(ConnectionSchemeCache::registerScheme(scheme, info) ? "registered" : "not registered");
                tq.get(ChangeTimeout);
                ImplicitModuleTransaction::rollback(sp);
                tr.push("rolled back");
            } catch (hash<ExceptionInfo> ex) {
                tr.push(sprintf("%s: %s", ex.err, ex.desc));
            }
        }();
        on_exit endUnread(label + ": the first thread", ttid, tdone);
        if (getBounded(tr, label + ": the first thread's registration", ChangeTimeout) != "registered") {
            fail(label + ": the first thread does not register the scheme");
            return;
        }
        assertEq(info.cls, ConnectionSchemeCache::deregisterScheme(scheme).cls,
            label + ": the host deregisters the first thread's registration");
        Counter started(1);
        Counter gate(1);
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            if (started.getCount()) {
                started.dec();
            }
            gate.waitForZero(LookupTimeout);
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        Queue lq();
        Counter ldone(1);
        int ltid = background sub () {
            on_exit ldone.dec();
            lq.push(lookup("trusted", "getScheme", scheme));
        }();
        # the initialization is released, and a lookup that has not ended is ended, also when an assertion fails
        on_exit {
            if (gate.getCount()) {
                gate.dec();
            }
            endUnread(label + ": the lookup", ltid, ldone);
        }
        if (started.waitForZero(30s)) {
            fail(label + ": the initialization does not start");
            return;
        }
        # the stale rollback runs while the initialization waits
        tq.push(True);
        assertEq("rolled back", getBounded(tr, label + ": the first thread's rollback", ChangeTimeout),
            label + ": the first thread rolls back its savepoint");
        gate.dec();
        *hash<auto> r = getBounded(lq, label + ": the lookup");
        if (!exists r) {
            return;
        }
        assertEq({"ok": True, "val": True}, r, label + ": the lookup resolves the scheme");
        assertEq(1, init_runs{scheme}, label + ": the initialization ran once");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the scheme is registered");
        checkRegistered(label, scheme);
        assertEq(1, init_runs{scheme}, label + ": the initialization is not run again");
    }

    #! ends a background thread of a row that has not ended, and waits a bounded time for it to end
    /** The thread decrements \a done when it ends (in an \c on_exit block); one that has ended is not cancelled, so
        that a thread ID that another thread was given since is never cancelled.  A thread that was not started
        (\a tid is 0) is not cancelled either; with a \a grace period, the thread is given that time to end first
    */
    private endUnread(string label, int tid, Counter done, timeout grace = 0) {
        if (!tid || !done.getCount()) {
            return;
        }
        # a thread that is told to end is given time to do so (a timeout of 0 would wait without a limit)
        if (grace > 0 && !done.waitForZero(grace)) {
            return;
        }
        cancel_thread(tid, "test");
        timeout wait = ChangeTimeout;
        if (done.waitForZero(wait)) {
            fail(sprintf("%s: not ended within %d ms after its cancellation", label, wait));
        }
    }

    #! returns the next result of \a q, or @ref nothing if none arrives within \a timeout; unlike getBounded(), it
    #! does not fail the row, so that the caller can end its threads first
    private auto tryGet(Queue q, timeout timeout) {
        try {
            return q.get(timeout);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "QUEUE-TIMEOUT") {
                rethrow;
            }
        }
    }

    #! looks up the scheme on another thread and returns @ref True if it resolves; the lookup is bounded, and cancelled
    #! when it does not end in time, so that a broken registry fails the row instead of spinning
    private bool resolveBounded(string label, string scheme) {
        Queue q();
        Counter done(1);
        int tid = background sub () {
            on_exit done.dec();
            try {
                q.push({"ok": True, "val": exists ConnectionSchemeCache::getScheme(scheme)});
            } catch (hash<ExceptionInfo> ex) {
                q.push({"ok": False, "err": ex.err, "desc": ex.desc});
            }
        }();
        timeout wait = ChangeTimeout;
        *hash<auto> r = tryGet(q, wait);
        if (!exists r) {
            # the thread is ended before the row fails: fail() throws
            endUnread(label + ": the next lookup", tid, done);
            fail(sprintf("%s: the next lookup: no result within %d ms", label, wait));
        }
        assertEq({"ok": True, "val": True}, r, label + ": the next lookup resolves the scheme");
        return r.val ?? False;
    }

    #! a lookup made with the lock of the registry held (in a publisher of publishStableRegistrySnapshot()) runs an
    #! initialization that loads a module in a savepoint of ImplicitModuleTransaction; the module registers a scheme
    #! and fails, and the rollback, which runs on the thread that holds the lock of the registry, removes the scheme
    #! (qore#9062)
    rollbackUnderLockTest() {
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        string mod = "SchemeInitFailReg";
        string mod_scheme = "scheme-init-fail-reg";
        string scheme = prefix + (++seq) + "-rollback-under-lock";
        *string load_err;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            int sp = ImplicitModuleTransaction::savepoint();
            try {
                load_module(mod);
                ImplicitModuleTransaction::commit(sp);
            } catch (hash<ExceptionInfo> ex) {
                load_err = ex.err;
                ImplicitModuleTransaction::rollback(sp);
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        string res;
        try {
            res = sprintf("%y", ConnectionSchemeCache::publishStableRegistrySnapshot(
                ConnectionSchemeCache::getRegistryRevision(),
                bool sub () { return exists ConnectionSchemeCache::getScheme(scheme); }));
        } catch (hash<ExceptionInfo> ex) {
            res = sprintf("%s: %s", ex.err, ex.desc);
        }
        assertEq("True", res, "the lookup with the lock of the registry held resolves the scheme");
        assertEq(1, init_runs{scheme}, "the initialization ran once");
        assertTrue(exists load_err, "the module fails to load");
        assertFalse(ConnectionSchemeCache::get().hasKey(mod_scheme), "the rollback removes the module's scheme");
        assertFalse(inlist(mod_scheme, ConnectionSchemeCache::listAllSchemeNames()),
            "the module's scheme is not known");
        checkRegistered("rollback under lock", scheme);
    }

    #! makes a change of the registry on a thread of its own, as the host does while an initialization runs, so that a
    #! registry that makes the change wait for the initialization fails the row instead of blocking it; returns True
    #! if the change was made within @ref ChangeTimeout
    private bool changeBounded(string what, code change) {
        Queue cq();
        background sub () {
            try {
                change();
                cq.push("done");
            } catch (hash<ExceptionInfo> ex) {
                cq.push(sprintf("%s: %s", ex.err, ex.desc));
            }
        }();
        *string changed = getBounded(cq, what, ChangeTimeout);
        if (!exists changed) {
            return False;
        }
        assertEq("done", changed, what + ": the change is made while the initialization runs");
        return changed == "done";
    }

    #! returns the next value of the queue, or fails the row and returns @ref NOTHING if none comes in time
    /** Every wait of a row for another thread is bounded, so that a broken registry fails the row instead of hanging
        the test

        @param q the queue
        @param what for the failure
        @param timeout the bound: @ref LookupTimeout for a lookup, which can be a trusted getLoadAll() that tries to
        load the modules of all schemes of SchemeMap again, and @ref ChangeTimeout for a change of the registry, which
        does not wait for anything when the registry works
    */
    private auto getBounded(Queue q, string what, timeout timeout = LookupTimeout) {
        try {
            return q.get(timeout);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "QUEUE-TIMEOUT") {
                rethrow;
            }
        }
        fail(sprintf("%s: no result within %d ms", what, timeout));
    }

    #! returns a test case that calls the given method with the given arguments; the arguments of a closure created in
    #! a loop would be the loop's variables, which have their last values when the case runs
    private code bindCase(code method, string kind, *string what, *string change) {
        return sub () {
            if (exists change) {
                method(kind, what, change);
            } else if (exists what) {
                method(kind, what);
            } else {
                method(kind);
            }
        };
    }

    #! registers a pending scheme in the host
    /** @param label for the scheme name
        @param fail_sandboxed the initialization fails when a sandbox governs the caller
        @param fail_always the initialization always fails
        @param change called by the initialization with the scheme before it fails; an exception that it raises is
        recorded in @ref init_errors

        @return the scheme
    */
    private string registerPending(string label, *bool fail_sandboxed, *bool fail_always, *code change) {
        string scheme = prefix + (++seq) + "-" + (label =~ s/[^a-z0-9]+/-/g);
        hash<ConnectionSchemeInfo> info = HttpConnection::ConnectionScheme;
        ConnectionSchemeCache::registerPendingScheme(scheme, sub () {
            ++init_runs{scheme};
            if (change) {
                try {
                    change(scheme);
                } catch (hash<ExceptionInfo> ex) {
                    init_errors{scheme} = sprintf("%s: %s", ex.err, ex.desc);
                }
            }
            if (fail_always) {
                throw "TEST-HOST-INIT", scheme;
            }
            if (fail_sandboxed && SandboxManager::isSandboxed()) {
                throw "TEST-SANDBOX-INIT", scheme;
            }
            ConnectionSchemeCache::registerScheme(scheme, info);
        });
        assertTrue(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()), scheme + ": pending");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listSchemes()), scheme + ": not registered yet");
        return scheme;
    }

    #! resolves the pending schemes of this test that are still pending, as the host
    private resolveLeftovers() {
        hash<string, bool> registered = map {$1: True}, ConnectionSchemeCache::listSchemes();
        foreach string scheme in (ConnectionSchemeCache::listAllSchemeNames()) {
            if (scheme.equalPartial(prefix) && !registered{scheme}) {
                try {
                    ConnectionSchemeCache::getScheme(scheme);
                } catch (hash<ExceptionInfo> ex) {
                    # an initialization of trusted code that fails is not kept
                }
            }
        }
    }

    #! checks that the scheme is still pending for the host: known, and not registered
    private checkPending(string label, string scheme) {
        assertTrue(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            label + ": the host's listAllSchemeNames() has the pending scheme");
        assertFalse(inlist(scheme, ConnectionSchemeCache::listSchemes()),
            label + ": the pending scheme is not registered");
        assertFalse(ConnectionSchemeCache::get().hasKey(scheme), label + ": the pending scheme is not in the cache");
    }

    #! checks that the host has the scheme: it resolves it (running its initialization if it is still pending), and the
    #! scheme is registered and in the cache, in listAllSchemeNames(), and usable
    private checkRegistered(string label, string scheme) {
        hash<ConnectionSchemeInfo> info = ConnectionSchemeCache::getSchemeEx(scheme);
        assertEq(HttpConnection::ConnectionScheme.cls, info.cls, label + ": the host resolves the scheme");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listSchemes()), label + ": the scheme is registered");
        assertTrue(ConnectionSchemeCache::get().hasKey(scheme), label + ": the scheme is in the cache");
        assertTrue(inlist(scheme, ConnectionSchemeCache::listAllSchemeNames()),
            label + ": the host's listAllSchemeNames() has the scheme");
        # the host can use it
        object conn = info.cls.newObject({
            "name": scheme,
            "desc": "test",
            "url": "http://127.0.0.1:1",
        }, {"monitor": False});
        assertEq(HttpConnection::ConnectionScheme.cls.getName(), conn.className(),
            label + ": the host creates a connection of the scheme");
    }

    #! runs a call of the given sandboxed code of a kind
    private hash<auto> invoke(string kind, string what, string scheme) {
        Program sp = makeProgram(kind);
        try {
            auto v;
            switch (kind) {
                case "sandbox-provenance": {
                    code cb = sp.callFunction("make_cb", what, scheme);
                    v = cb();
                    break;
                }
                case "background-thread":
                    v = sp.callFunction("run_bg", what, scheme);
                    break;
                default:
                    v = sp.callFunction("call", what, scheme);
                    break;
            }
            return {"ok": True, "val": v};
        } catch (hash<ExceptionInfo> ex) {
            return {"ok": False, "err": ex.err, "desc": ex.desc};
        }
    }

    #! returns a Program with the sandboxed code of a kind, governed by the given sandbox manager, if any, and the given
    #! code
    private Program makeProgram(string kind, *SandboxManager given, *string extra) {
        int po = PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS;
        if (kind == "sandbox+po-no-proc" || kind == "po-no-proc-only") {
            po |= PO_NO_PROCESS_CONTROL;
        }
        Program sp(po);
        string hdr = "%modern\n";
        if (kind == "sandbox+po-no-modules") {
            sp.loadModule("ConnectionProvider");
        } else {
            hdr += "%requires ConnectionProvider\n";
        }
        if (kind != "po-no-proc-only") {
            SandboxManager sm = given ?? new SandboxManager();
            switch (kind) {
                case "isolation-domain":
                    sm.setIsolationDomain("pend9062-tenant");
                    break;
                case "uncontrolled-isolation":
                    sm.setUncontrolledApiPolicy(True);
                    sm.setIsolationDomain("pend9062-uncontrolled-tenant");
                    break;
                case "uncontrolled":
                    sm.setUncontrolledApiPolicy(True);
                    break;
                case "code-safety":
                    sm.setEnforcementLevel(QSEL_CODE_SAFETY);
                    sm.setUncontrolledApiPolicy(True);
                    break;
            }
            sp.setSandboxManager(sm);
        }
        if (kind == "sandbox+po-no-modules") {
            sp.setParseOptions(PO_NO_MODULES);
        }
        sp.parse(hdr + SandboxSource + extra, "sbx-" + kind);
        return sp;
    }
}

#! a null data provider factory with a name of its own, which the rows of the rollback closures register
class PendingSandboxTestFactory inherits DataProvider::NullDataProviderFactory {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    private hash<DataProviderFactoryInfo> getInfoImpl() {
        hash<DataProviderFactoryInfo> info = NullDataProviderFactory::getInfoImpl();
        info.name = name;
        return info;
    }
}

#! an object of the host that looks up a pending scheme, which a tenant's call creates
#! (see ConnectionSchemePendingSandboxBase::mixedTenantInitTest())
class PendingSchemeLookup {
    #! looks up the scheme
    bool lookup(string scheme) {
        return exists ConnectionSchemeCache::getScheme(scheme);
    }

    #! returns the isolation domain of the calling code, or the error of its resolution
    string domain() {
        try {
            return SandboxManager::getCallerIsolationDomain() ?? "none";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
}

#! keeps what restricted code created for ConnectionSchemePendingSandboxBase::trustedInitReachesRestrictedTest(), out
#! of reach of the host's closures, which capture the test object
class RestrictedHolder {
    public {
        #! the restricted Program
        static *Program program;
        #! an object that it created
        static *object obj;
    }
}
